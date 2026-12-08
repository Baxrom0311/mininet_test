#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "netlab/results/reader.hpp"
#include "netlab/results/writer.hpp"
#include "testutil.hpp"

using namespace netlab;
using namespace netlab::results;
using Catch::Approx;

TEST_CASE("crc32 known vectors and incremental use") {
    auto bytes = [](const char* s) {
        return std::as_bytes(std::span<const char>(s, std::char_traits<char>::length(s)));
    };
    REQUIRE(crc32(bytes("123456789")) == 0xCBF43926U);
    REQUIRE(crc32(bytes("")) == 0U);
    REQUIRE(crc32(bytes("6789"), crc32(bytes("12345"))) == 0xCBF43926U);
}

TEST_CASE("file name escaping is injective and safe") {
    REQUIRE(escape_file_name("node/0", "q len") == "node%2F0@q%20len");
    REQUIRE(escape_file_name("a@b", "c") != escape_file_name("a", "b@c"));
    REQUIRE(escape_file_name("", "x") == "@x");
}

TEST_CASE("run directory round trip: meta, scalars, vectors") {
    TempDir td;
    auto dir = td / "run0";
    RunMeta meta{.run_id = 42, .seed = 0xDEADBEEFCAFEULL, .config_hash = 0x1234567890ABCDEFULL};
    {
        auto w = RunWriter::create(dir, meta);
        REQUIRE(w.has_value());
        REQUIRE(w->write_scalar("net.node0", "throughput_bps", 1.5e6).has_value());
        REQUIRE(w->write_int("net.node0", "drops", -7).has_value());
        SampleStat st;
        for (int i = 1; i <= 10; ++i) st.add(i);
        REQUIRE(w->write_stat("net.node1", "delay", st).has_value());
        auto h = Histogram::uniform(0, 4, 4);
        h.add(0.5); h.add(1.5); h.add(1.6); h.add(9);
        REQUIRE(w->write_histogram("net.node1", "delay_hist", h).has_value());
        REQUIRE(w->write_scalar("ünï/cødé \"x\"", "weird name", 3.25).has_value());

        auto v = w->open_vector("net.node0", "queue", 7);  // tiny chunks to exercise chunking
        REQUIRE(v.has_value());
        for (int i = 0; i < 100; ++i) (*v)->record(SimTime::from_us(i * 10), i * 0.5);
        REQUIRE((*v)->flush().has_value());  // short chunk mid-stream
        for (int i = 100; i < 103; ++i) (*v)->record(SimTime::from_us(i * 10), i * 0.5);
        auto again = w->open_vector("net.node0", "queue");
        REQUIRE(*again == *v);  // same writer returned
        REQUIRE(w->close().has_value());
        REQUIRE(w->close().has_value());  // idempotent
    }

    auto r = RunReader::open(dir);
    REQUIRE(r.has_value());
    REQUIRE(r->meta().run_id == 42);
    REQUIRE(r->meta().seed == 0xDEADBEEFCAFEULL);
    REQUIRE(r->meta().config_hash == 0x1234567890ABCDEFULL);
    REQUIRE(r->meta().schema_version == kSchemaVersion);

    const auto& sc = r->scalars();
    REQUIRE(sc.complete());
    REQUIRE(sc.records().size() == 5);
    auto* tp = sc.find("net.node0", "throughput_bps");
    REQUIRE(tp);
    REQUIRE(tp->value == 1.5e6);
    REQUIRE(sc.find("net.node0", "drops")->int_value == -7);
    auto* d = sc.find("net.node1", "delay");
    REQUIRE(d->stat->count() == 10);
    REQUIRE(d->stat->mean() == Approx(5.5));
    REQUIRE(d->stat->variance() == Approx(55.0 / 6.0));
    auto* hh = sc.find("net.node1", "delay_hist");
    REQUIRE(hh->histogram->total() == 4);
    REQUIRE(hh->histogram->count(1) == 2);
    REQUIRE(hh->histogram->overflow() == 1);
    REQUIRE(sc.find("ünï/cødé \"x\"", "weird name")->value == 3.25);
    REQUIRE(sc.find("nope", "nope") == nullptr);

    REQUIRE(r->vectors().size() == 1);
    REQUIRE(r->vectors()[0].count == 103);
    auto v = r->open_vector("net.node0", "queue", OpenOptions{true});
    REQUIRE(v.has_value());
    REQUIRE(v->complete());
    REQUIRE(v->owner() == "net.node0");
    REQUIRE(v->name() == "queue");
    REQUIRE(v->size() == 103);
    REQUIRE(v->verify().has_value());
    for (std::uint64_t i = 0; i < 103; ++i) {
        auto [t, x] = v->at(i);
        REQUIRE(t == SimTime::from_us(static_cast<std::int64_t>(i) * 10).ps());
        REQUIRE(x == static_cast<double>(i) * 0.5);
    }
    std::uint64_t n = 0;
    v->for_each([&](std::int64_t t, double x) {
        REQUIRE(t == SimTime::from_us(static_cast<std::int64_t>(n) * 10).ps());
        REQUIRE(x == static_cast<double>(n) * 0.5);
        ++n;
    });
    REQUIRE(n == 103);
    auto sum = v->summary();
    REQUIRE(sum.count == 103);
    REQUIRE(sum.v_min == 0.0);
    REQUIRE(sum.v_max == 51.0);
    REQUIRE(sum.mean == Approx(25.5));
    REQUIRE(sum.t_max_ps == SimTime::from_us(1020).ps());
}

TEST_CASE("zero-copy spans point into the mapping and are aligned") {
    TempDir td;
    auto w = RunWriter::create(td / "r", RunMeta{});
    auto v = w->open_vector("o", "n", 16);
    for (int i = 0; i < 40; ++i) (*v)->record(SimTime::from_ns(i), i);
    REQUIRE(w->close().has_value());
    auto vr = VectorReader::open(td / "r/vectors" / (escape_file_name("o", "n") + ".bin"));
    REQUIRE(vr.has_value());
    REQUIRE(vr->chunk_count() == 3);
    REQUIRE(vr->chunk_times_ps(0).size() == 16);
    REQUIRE(vr->chunk_times_ps(2).size() == 8);
    REQUIRE(reinterpret_cast<std::uintptr_t>(vr->chunk_values(1).data()) % alignof(double) == 0);
    REQUIRE(vr->chunk_values(2)[7] == 39.0);
    REQUIRE_THROWS(vr->chunk_values(3));
}

TEST_CASE("empty vector and empty run") {
    TempDir td;
    {
        auto w = RunWriter::create(td / "r", RunMeta{});
        REQUIRE(w->open_vector("o", "empty").has_value());
    }
    auto r = RunReader::open(td / "r");
    REQUIRE(r.has_value());
    REQUIRE(r->scalars().records().empty());
    auto v = r->open_vector("o", "empty");
    REQUIRE(v.has_value());
    REQUIRE(v->size() == 0);
    REQUIRE(v->complete());
    REQUIRE(v->summary().count == 0);
}

TEST_CASE("writer argument validation") {
    TempDir td;
    auto w = RunWriter::create(td / "r", RunMeta{});
    REQUIRE(!w->open_vector("o", std::string(500, 'x')).has_value());
    REQUIRE(!w->open_vector("o", "n", 0).has_value());
    REQUIRE(w->close().has_value());
    REQUIRE(!w->write_scalar("a", "b", 1.0).has_value());
}

TEST_CASE("missing files report not_found") {
    TempDir td;
    auto r = RunReader::open(td / "absent");
    REQUIRE(!r.has_value());
    REQUIRE(r.error().code == Errc::not_found);
}
