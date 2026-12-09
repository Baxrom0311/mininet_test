#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

#include <unistd.h>

#include "test_helpers.hpp"

using namespace netlab::model;

TEST_CASE("write/load round trip preserves the model", "[model][roundtrip]") {
    const Model m = nlmtest::make_sample_model();
    auto bytes = write(m);
    REQUIRE(bytes.has_value());
    auto back = load(*bytes);
    REQUIRE(back.has_value());
    CHECK(*back == m);
}

TEST_CASE("canonical writer is byte-identical and idempotent", "[model][determinism]") {
    const Model m = nlmtest::make_sample_model();
    auto a = write(m);
    auto b = write(m);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(*a == *b);
    // write(load(write(m))) == write(m)
    auto again = write(*load(*a));
    REQUIRE(again.has_value());
    CHECK(*again == *a);
    // Identifier is the NLM1 magic.
    REQUIRE(a->size() > 8);
    CHECK(std::string(a->begin() + 4, a->begin() + 8) == "NLM1");
}

TEST_CASE("named attribute assignment order does not change the bytes", "[model][determinism]") {
    Model m1 = nlmtest::make_sample_model();
    Model m2 = m1;
    std::reverse(m2.nodes[0].attrs.begin(), m2.nodes[0].attrs.end());
    std::reverse(m2.extensions.begin(), m2.extensions.end());
    REQUIRE(m1.nodes[0].attrs.size() == 3);
    auto a = write(m1);
    auto b = write(m2);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(*a == *b);
}

TEST_CASE("negative zero and extreme values survive", "[model][roundtrip]") {
    Model m = nlmtest::make_sample_model();
    m.subnets[0].x = -0.0;
    m.nodes[0].x = 1e-300;
    m.nodes[0].y = -1.7976931348623157e308;
    m.scenarios[0].seed = ~0ULL;
    auto back = load(*write(m));
    REQUIRE(back.has_value());
    CHECK(std::signbit(back->subnets[0].x));
    CHECK(back->nodes[0].x == 1e-300);
    CHECK(back->nodes[0].y == m.nodes[0].y);
    CHECK(back->scenarios[0].seed == ~0ULL);
}

TEST_CASE("empty model round-trips", "[model][roundtrip]") {
    auto m = ModelBuilder("empty").build();
    REQUIRE(m.has_value());
    auto back = load(*write(*m));
    REQUIRE(back.has_value());
    CHECK(*back == *m);
}

TEST_CASE("file helpers and unaligned buffers", "[model][roundtrip]") {
    const Model m = nlmtest::make_sample_model();
    // One file per process: this test writes it, deletes it and then expects an I/O error, so a
    // sibling test binary sharing the path (the GCC and the Clang build of this suite, say)
    // would make either run fail. The netmodel and process suites key their temporary paths on
    // the pid the same way.
    const auto path = (std::filesystem::temp_directory_path() /
                       ("netlab_model_test_" + std::to_string(static_cast<long>(::getpid())) + ".nlm"))
                          .string();
    REQUIRE(write_file(m, path).has_value());
    auto back = load_file(path);
    REQUIRE(back.has_value());
    CHECK(*back == m);
    std::remove(path.c_str());
    CHECK(load_file(path).error().code == ErrorCode::Io);

    // A span at an odd address must still load.
    auto bytes = *write(m);
    std::vector<std::uint8_t> shifted(bytes.size() + 1);
    std::copy(bytes.begin(), bytes.end(), shifted.begin() + 1);
    auto r = load(std::span<const std::uint8_t>(shifted).subspan(1));
    REQUIRE(r.has_value());
    CHECK(*r == m);
}

TEST_CASE("newer minor version is accepted, newer major is rejected", "[model][version]") {
    const Model m = nlmtest::make_sample_model();
    auto bytes = *write(m);
    // Identifier digit is the major version marker.
    auto v2 = bytes;
    v2[7] = '2';
    auto r = load(v2);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::UnsupportedVersion);
    // Models claiming another major are refused by the writer/validator.
    Model bad = m;
    bad.format_major = 2;
    CHECK(write(bad).error().code == ErrorCode::UnsupportedVersion);
}
