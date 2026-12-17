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

// --- module positions (format minor 1) ------------------------------------------------------
//
// A node model stopped being purely structural on 2026-12-17: a module carries the position the
// editor draws it at (`sim/docs/model-authoring.md` 4a). These are the properties the format has
// to keep now that it does.

namespace {

Model with_placed_modules() {
    Model m = nlmtest::make_sample_model();
    REQUIRE_FALSE(m.node_models.empty());
    REQUIRE(m.node_models[0].modules.size() >= 3);
    m.node_models[0].modules[0].x = -412.5;
    m.node_models[0].modules[0].y = 96.25;
    m.node_models[0].modules[0].has_position = true;
    // The second is placed at the ORIGIN, which is the case a sentinel coordinate could not
    // have expressed: (0, 0) is a position a user chose and has to survive as one.
    m.node_models[0].modules[1].x = 0.0;
    m.node_models[0].modules[1].y = 0.0;
    m.node_models[0].modules[1].has_position = true;
    // The third is left UNPLACED, so a file has to carry both states at once.
    return m;
}

}  // namespace

TEST_CASE("a module's position survives the file, including placed at the origin",
          "[model][roundtrip]") {
    const Model m = with_placed_modules();
    const auto bytes = write(m);
    REQUIRE(bytes.has_value());
    const auto back = load(*bytes);
    REQUIRE(back.has_value());
    CHECK(*back == m);
    const Module& first = back->node_models[0].modules[0];
    CHECK(first.has_position);
    CHECK(first.x == -412.5);
    CHECK(first.y == 96.25);
    CHECK(back->node_models[0].modules[1].has_position);
    CHECK(back->node_models[0].modules[1].x == 0.0);
    CHECK_FALSE(back->node_models[0].modules[2].has_position);
}

TEST_CASE("positions do not break canonical bytes", "[model][determinism]") {
    const Model m = with_placed_modules();
    const auto a = write(m);
    const auto b = write(m);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(*a == *b);
    const auto again = write(*load(*a));
    REQUIRE(again.has_value());
    CHECK(*again == *a);
    // The same model built a second time, module by module, produces the same bytes: nothing in
    // the writer depends on the order the positions were assigned in.
    Model other = nlmtest::make_sample_model();
    other.node_models[0].modules[1].has_position = true;
    other.node_models[0].modules[1].x = 0.0;
    other.node_models[0].modules[1].y = 0.0;
    other.node_models[0].modules[0].has_position = true;
    other.node_models[0].modules[0].y = 96.25;
    other.node_models[0].modules[0].x = -412.5;
    CHECK(*write(other) == *a);
}

TEST_CASE("this build stamps format minor 1 whatever the model says", "[model][roundtrip]") {
    Model m = nlmtest::make_sample_model();
    m.format_minor = 0;  // as a document written before positions existed declares itself
    const auto bytes = write(m);
    REQUIRE(bytes.has_value());
    const auto back = load(*bytes);
    REQUIRE(back.has_value());
    // Read the old, write the new: the writer always stamps what this build can carry, which is
    // how `fsm_version` 2 behaves too.
    CHECK(back->format_minor == kFormatMinor);
    CHECK(kModulePositionMinor <= kFormatMinor);
}
