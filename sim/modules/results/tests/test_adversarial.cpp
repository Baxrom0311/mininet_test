// Review-added tests that try to break the module.
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <fstream>
#include <limits>

#include "netlab/results/aggregate.hpp"
#include "netlab/results/reader.hpp"
#include "netlab/results/writer.hpp"
#include "testutil.hpp"

using namespace netlab::results;
namespace fs = std::filesystem;

TEST_CASE("vector names differing only by case map to distinct files (case-insensitive FS safe)") {
    TempDir d;
    auto w = RunWriter::create(d.path(), RunMeta{});
    REQUIRE(w);
    auto a = w->open_vector("Node", "x");
    auto b = w->open_vector("node", "x");
    REQUIRE(a);
    REQUIRE(b);
    (*a)->record(netlab::SimTime::from_ps(1), 1.0);
    (*b)->record(netlab::SimTime::from_ps(2), 2.0);
    REQUIRE(w->close());
    std::string fa = escape_file_name("Node", "x"), fb = escape_file_name("node", "x");
    auto lower = [](std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; };
    CHECK(lower(fa) != lower(fb));
    auto r = RunReader::open(d.path());
    REQUIRE(r);
    CHECK(r->vectors().size() == 2);
}

TEST_CASE("very long owner/name still produces a creatable file name") {
    TempDir d;
    auto w = RunWriter::create(d.path(), RunMeta{});
    REQUIRE(w);
    std::string owner(200, '/'), name(200, '\\');  // escapes to 3 bytes each
    auto v = w->open_vector(owner, name);
    REQUIRE(v);
    (*v)->record(netlab::SimTime::from_ps(5), 5.0);
    REQUIRE(w->close());
    auto r = RunReader::open(d.path());
    REQUIRE(r);
    auto vr = r->open_vector(owner, name);
    REQUIRE(vr);
    CHECK(vr->size() == 1);
}

TEST_CASE("one corrupt vector header does not make the whole run unreadable") {
    TempDir d;
    {
        auto w = RunWriter::create(d.path(), RunMeta{});
        REQUIRE(w);
        REQUIRE(w->write_scalar("o", "s", 1.0));
        auto v = w->open_vector("o", "good");
        (*v)->record(netlab::SimTime::from_ps(1), 1.0);
        auto v2 = w->open_vector("o", "bad");
        (*v2)->record(netlab::SimTime::from_ps(1), 1.0);
        REQUIRE(w->close());
    }
    {
        std::fstream f(d.path() / "vectors" / escape_file_name("o", "bad").append(".bin"),
                       std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(30);
        f.put('\x7f');
    }
    auto r = RunReader::open(d.path());
    REQUIRE(r);
    REQUIRE(r->vectors().size() == 2);
    bool saw_bad = false;
    for (auto& v : r->vectors())
        if (v.name == "bad" || !v.complete) saw_bad = true;
    CHECK(saw_bad);
}

TEST_CASE("aggregate ignores empty summaries (NaN) instead of poisoning stats") {
    TempDir a, b;
    for (auto* d : {&a, &b}) {
        auto w = RunWriter::create(d->path(), RunMeta{});
        REQUIRE(w);
        SampleStat empty;
        REQUIRE(w->write_stat("o", "s", empty));
        REQUIRE(w->write_scalar("o", "x", 2.0));
        REQUIRE(w->close());
    }
    std::vector<fs::path> dirs{a.path(), b.path()};
    auto rows = aggregate_scalars(dirs);
    REQUIRE(rows);
    for (auto& r : *rows)
        if (r.name == "x") CHECK(r.ci.mean == 2.0);
        else FAIL("NaN-only scalar must not produce a row");
}

TEST_CASE("aggregate rejects a run dir with missing meta.bin") {
    TempDir a;
    {
        auto w = RunWriter::create(a.path(), RunMeta{});
        REQUIRE(w);
        REQUIRE(w->write_scalar("o", "x", 2.0));
        REQUIRE(w->close());
    }
    fs::remove(a.path() / "meta.bin");
    std::vector<fs::path> dirs{a.path()};
    CHECK_FALSE(aggregate_scalars(dirs));
}

TEST_CASE("VectorReader::at is bounds checked") {
    TempDir d;
    auto w = VectorWriter::create(d / "v.bin", "o", "n", 4);
    REQUIRE(w);
    for (int i = 0; i < 6; ++i) (*w)->record(netlab::SimTime::from_ps(i), i);
    REQUIRE((*w)->close());
    auto r = VectorReader::open(d / "v.bin");
    REQUIRE(r);
    CHECK(r->at(5).second == 5.0);
    CHECK_THROWS(r->at(6));
    CHECK_THROWS(r->at(1000));
}

TEST_CASE("empty vector and zero-length files") {
    TempDir d;
    {
        auto w = VectorWriter::create(d / "v.bin", "o", "n", 4);
        REQUIRE(w);
        REQUIRE((*w)->close());
    }
    auto r = VectorReader::open(d / "v.bin");
    REQUIRE(r);
    CHECK(r->size() == 0);
    CHECK(r->summary().count == 0);
    CHECK(r->verify());
    std::ofstream(d / "z.bin").close();
    CHECK_FALSE(VectorReader::open(d / "z.bin"));
    CHECK_FALSE(ScalarReader::open(d / "z.bin"));
    CHECK_FALSE(read_meta(d / "z.bin"));
}

TEST_CASE("NaN / inf samples round-trip bit exactly") {
    TempDir d;
    auto w = VectorWriter::create(d / "v.bin", "o", "n", 3);
    REQUIRE(w);
    double vals[] = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -0.0, 5e-324};
    for (int i = 0; i < 4; ++i) (*w)->record(netlab::SimTime::from_ps(-i), vals[i]);
    REQUIRE((*w)->close());
    auto r = VectorReader::open(d / "v.bin", {.verify_crc = true});
    REQUIRE(r);
    REQUIRE(r->size() == 4);
    for (int i = 0; i < 4; ++i) {
        auto [t, v] = r->at(static_cast<std::uint64_t>(i));
        CHECK(t == -i);
        CHECK(std::memcmp(&v, &vals[i], 8) == 0);
    }
}
