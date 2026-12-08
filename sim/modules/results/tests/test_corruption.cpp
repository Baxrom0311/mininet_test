#include <catch2/catch_test_macros.hpp>
#include <fstream>

#include "netlab/results/reader.hpp"
#include "netlab/results/writer.hpp"
#include "testutil.hpp"

using namespace netlab;
using namespace netlab::results;
namespace fs = std::filesystem;

namespace {
void flip_byte(const fs::path& p, std::uintmax_t off) {
    std::fstream f(p, std::ios::in | std::ios::out | std::ios::binary);
    f.seekg(static_cast<std::streamoff>(off));
    char c;
    f.read(&c, 1);
    c = static_cast<char>(c ^ 0x5A);
    f.seekp(static_cast<std::streamoff>(off));
    f.write(&c, 1);
}

struct Fixture {
    TempDir td;
    fs::path dir = td / "run";
    fs::path vec = dir / "vectors" / (escape_file_name("o", "v") + ".bin");
    Fixture() {
        auto w = RunWriter::create(dir, RunMeta{.run_id = 1, .seed = 2, .config_hash = 3});
        for (int i = 0; i < 5; ++i) (void)w->write_scalar("o", "s" + std::to_string(i), i);
        auto v = w->open_vector("o", "v", 10);
        for (int i = 0; i < 35; ++i) (*v)->record(SimTime::from_us(i), i);  // chunks 10,10,10,5
        (void)w->close();
    }
};
constexpr std::uintmax_t kChunk10 = fmt::kChunkHeaderSize + 160;
}  // namespace

TEST_CASE("truncated vector: complete chunks survive, tail dropped") {
    Fixture fx;
    auto full = fs::file_size(fx.vec);
    REQUIRE(full == fmt::kVectorHeaderSize + 3 * kChunk10 + fmt::kChunkHeaderSize + 80);

    SECTION("cut in the middle of the last chunk") {
        fs::resize_file(fx.vec, full - 20);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(v.has_value());
        REQUIRE(!v->complete());
        REQUIRE(v->size() == 30);
        REQUIRE(v->at(29).second == 29.0);
        REQUIRE(!v->problem().empty());
        REQUIRE(!v->verify().has_value());
    }
    SECTION("cut inside a chunk header") {
        fs::resize_file(fx.vec, fmt::kVectorHeaderSize + 2 * kChunk10 + 5);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(v.has_value());
        REQUIRE(!v->complete());
        REQUIRE(v->size() == 20);
    }
    SECTION("cut exactly on a chunk boundary is a valid (shorter) file") {
        fs::resize_file(fx.vec, fmt::kVectorHeaderSize + 2 * kChunk10);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(v.has_value());
        REQUIRE(v->complete());
        REQUIRE(v->size() == 20);
    }
    SECTION("cut inside the file header is an error") {
        fs::resize_file(fx.vec, 100);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(!v.has_value());
        REQUIRE(v.error().code == Errc::truncated);
    }
    SECTION("zero-length file is an error, not a crash") {
        fs::resize_file(fx.vec, 0);
        REQUIRE(!VectorReader::open(fx.vec).has_value());
    }
}

TEST_CASE("bit flips are detected") {
    Fixture fx;
    SECTION("vector magic") {
        flip_byte(fx.vec, 0);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(!v.has_value());
        REQUIRE(v.error().code == Errc::bad_magic);
    }
    SECTION("vector header CRC") {
        flip_byte(fx.vec, 20);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(!v.has_value());
        REQUIRE(v.error().code == Errc::corrupt);
    }
    SECTION("vector data: open without verify succeeds, verify() fails") {
        flip_byte(fx.vec, fmt::kVectorHeaderSize + kChunk10 + fmt::kChunkHeaderSize + 3);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(v.has_value());
        REQUIRE(v->size() == 35);
        auto r = v->verify();
        REQUIRE(!r.has_value());
        REQUIRE(r.error().code == Errc::corrupt);
    }
    SECTION("vector data: verify_crc on open keeps the good prefix") {
        flip_byte(fx.vec, fmt::kVectorHeaderSize + kChunk10 + fmt::kChunkHeaderSize + 3);
        auto v = VectorReader::open(fx.vec, OpenOptions{true});
        REQUIRE(v.has_value());
        REQUIRE(!v->complete());
        REQUIRE(v->size() == 10);
    }
    SECTION("chunk magic damage") {
        flip_byte(fx.vec, fmt::kVectorHeaderSize + 2 * kChunk10);
        auto v = VectorReader::open(fx.vec);
        REQUIRE(v.has_value());
        REQUIRE(!v->complete());
        REQUIRE(v->size() == 20);
    }
    SECTION("meta CRC") {
        flip_byte(fx.dir / "meta.bin", 17);
        auto m = read_meta(fx.dir / "meta.bin");
        REQUIRE(!m.has_value());
        REQUIRE(m.error().code == Errc::corrupt);
    }
    SECTION("meta truncated") {
        fs::resize_file(fx.dir / "meta.bin", 10);
        REQUIRE(read_meta(fx.dir / "meta.bin").error().code == Errc::truncated);
    }
    SECTION("meta schema version") {
        // re-write with an unsupported version (valid CRC)
        auto w = RunWriter::create(fx.td / "v2", RunMeta{.schema_version = 99});
        REQUIRE(w.has_value());
        REQUIRE(read_meta(fx.td / "v2/meta.bin").error().code == Errc::bad_version);
    }
}

TEST_CASE("scalars: damaged tail keeps good prefix") {
    Fixture fx;
    auto sp = fx.dir / "scalars.bin";
    auto full = fs::file_size(sp);

    SECTION("truncated mid-record") {
        fs::resize_file(sp, full - 3);
        auto s = ScalarReader::open(sp);
        REQUIRE(s.has_value());
        REQUIRE(!s->complete());
        REQUIRE(s->records().size() == 4);
        REQUIRE(s->find("o", "s3") != nullptr);
        REQUIRE(s->find("o", "s4") == nullptr);
    }
    SECTION("flipped byte in a middle record") {
        auto rec_size = (full - fmt::kScalarHeaderSize) / 5;
        flip_byte(sp, fmt::kScalarHeaderSize + 2 * rec_size + fmt::kScalarRecordHeader + 12);
        auto s = ScalarReader::open(sp);
        REQUIRE(s.has_value());
        REQUIRE(!s->complete());
        REQUIRE(s->records().size() == 2);
    }
    SECTION("bad magic / header truncation") {
        flip_byte(sp, 1);
        REQUIRE(ScalarReader::open(sp).error().code == Errc::bad_magic);
        fs::resize_file(sp, 4);
        REQUIRE(ScalarReader::open(sp).error().code == Errc::truncated);
    }
}

TEST_CASE("crash simulation: writer never closed still leaves readable flushed chunks") {
    TempDir td;
    auto dir = td / "crash";
    auto w = RunWriter::create(dir, RunMeta{});
    auto v = w->open_vector("o", "v", 100);
    for (int i = 0; i < 250; ++i) (*v)->record(SimTime::from_ns(i), i);
    // Copy the files as they are right now (50 samples are still only in memory).
    fs::copy(dir, td / "snapshot", fs::copy_options::recursive);
    (void)w->close();
    auto r = RunReader::open(td / "snapshot");
    REQUIRE(r.has_value());
    auto vr = r->open_vector("o", "v", OpenOptions{true});
    REQUIRE(vr.has_value());
    REQUIRE(vr->complete());
    REQUIRE(vr->size() == 200);
}
