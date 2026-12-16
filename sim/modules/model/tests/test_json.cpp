#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <iterator>

#include "json_codec.hpp"
#include "test_helpers.hpp"

using namespace netlab::model;

namespace {
std::string read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
}  // namespace

TEST_CASE("model -> json -> model is lossless and byte-identical", "[model][json]") {
    const Model m = nlmtest::make_sample_model();
    const auto text = json::to_json(m);
    auto back = json::from_json(text);
    REQUIRE(back.has_value());
    CHECK(*back == m);
    CHECK(*write(*back) == *write(m));
    CHECK(json::to_json(*back) == text);
}

TEST_CASE("json parser is strict with paths", "[model][json]") {
    auto r = json::from_json(R"({"name":"x","nodes":[{"name":"a","bogus":1}]})");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().path == "nodes[0].bogus");
    auto r2 = json::from_json(R"({"name":"x","nodes":[{"name":5}]})");
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().path == "nodes[0].name");
    auto r3 = json::from_json("{not json");
    REQUIRE_FALSE(r3.has_value());
    CHECK(r3.error().code == ErrorCode::Malformed);
    auto r4 = json::from_json(R"({"name":"x","extensions":[{"name":"e","value":{"t":"wat"}}]})");
    REQUIRE_FALSE(r4.has_value());
    CHECK(r4.error().path == "extensions[0].value.t");
}

TEST_CASE("checked-in sample.json matches the in-code sample model", "[model][json]") {
    const auto text = read_file(std::string(NLM_TEST_DATA_DIR) + "/sample.json");
    REQUIRE_FALSE(text.empty());
    auto m = json::from_json(text);
    REQUIRE(m.has_value());
    CHECK(*m == nlmtest::make_sample_model());
}

// Regenerates tests/data/sample.json: netlab_model_tests "[regen]"
TEST_CASE("regenerate sample.json", "[.][regen]") {
    std::ofstream f(std::string(NLM_TEST_DATA_DIR) + "/sample.json", std::ios::binary | std::ios::trunc);
    f << json::to_json(nlmtest::make_sample_model()) << "\n";
    REQUIRE(f.good());
}

TEST_CASE("json carries a module's position, and refuses one the version cannot hold",
          "[model][json]") {
    Model m = nlmtest::make_sample_model();
    m.node_models[0].modules[0].x = 12.5;
    m.node_models[0].modules[0].y = -7.0;
    m.node_models[0].modules[0].has_position = true;
    const auto text = json::to_json(m);
    const auto back = json::from_json(text);
    REQUIRE(back.has_value());
    CHECK(*back == m);

    // The loader's version rule, in the other door. A hand-written JSON is exactly where the
    // declared minor and the fields can disagree.
    m.format_minor = 0;
    const auto refused = json::from_json(json::to_json(m));
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().path == "node_models[0].modules[0].has_position");
    CHECK(refused.error().message.find("predates module positions") != std::string::npos);
}
