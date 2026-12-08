// Reviewer-added tests that try to break the model module: algorithmic-complexity DoS, JSON fuzz,
// embedded NULs, unaligned input.
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <random>

#include "json_codec.hpp"
#include "test_helpers.hpp"

using namespace netlab::model;

namespace {
double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}
Model tiny_base() {
    Model m = nlmtest::make_sample_model();
    return m;
}
}  // namespace

TEST_CASE("deep subnet chain validates in linear-ish time", "[model][adversarial][dos]") {
    Model m = tiny_base();
    constexpr int N = 60000;
    for (int i = 0; i < N; ++i) {
        Subnet s;
        s.name = "chain" + std::to_string(i);
        if (i > 0) s.parent = "chain" + std::to_string(i - 1);
        m.subnets.push_back(std::move(s));
    }
    const auto t = std::chrono::steady_clock::now();
    auto r = validate(m);
    const double ms = ms_since(t);
    REQUIRE(r.has_value());
    CHECK(ms < 2000.0);
}

TEST_CASE("wide compound value against wide schema validates quickly", "[model][adversarial][dos]") {
    Model m = tiny_base();
    constexpr int N = 20000;
    AttrDef d;
    d.name = "wide";
    d.kind = ValueKind::Compound;
    Value v = Value::compound({});
    for (int i = 0; i < N; ++i) {
        AttrDef f = AttrDef::make("f" + std::to_string(i), ValueKind::Int, Value::integer(0));
        d.fields.push_back(f);
        v.fields.push_back({"f" + std::to_string(i), Value::integer(i)});
    }
    d.has_default = true;
    d.default_value = v;
    d.promoted = true;
    m.node_models[0].attributes.push_back(d);
    const auto t = std::chrono::steady_clock::now();
    auto r = validate(m);
    const double ms = ms_since(t);
    REQUIRE(r.has_value());
    CHECK(ms < 2000.0);
}

TEST_CASE("embedded NUL in strings survives binary and JSON round trips", "[model][adversarial]") {
    Model m = tiny_base();
    m.description = std::string("a\0b", 3);
    m.extensions.push_back({"nul", Value::string(std::string("x\0y\0", 4))});
    auto bytes = write(m);
    REQUIRE(bytes.has_value());
    auto back = load(*bytes);
    REQUIRE(back.has_value());
    CHECK(back->description.size() == 3);
    auto j = json::from_json(json::to_json(*back));
    REQUIRE(j.has_value());
    CHECK(*write(*j) == *bytes);
}

TEST_CASE("json fuzz never throws or crashes", "[model][adversarial][fuzz]") {
    const std::string base = json::to_json(nlmtest::make_sample_model());
    std::mt19937 rng(7);
    for (int it = 0; it < 4000; ++it) {
        std::string s = base;
        const int edits = 1 + static_cast<int>(rng() % 6);
        for (int e = 0; e < edits; ++e) {
            const auto pos = rng() % s.size();
            switch (rng() % 4) {
                case 0: s[pos] = static_cast<char>(rng()); break;
                case 1: s.erase(pos, 1 + rng() % 5); break;
                case 2: s.insert(pos, "{\"t\":"); break;
                default: s.insert(pos, std::to_string(rng()) + "e999"); break;
            }
            if (s.empty()) s = "{}";
        }
        auto r = json::from_json(s);  // must not throw
        if (r) { auto w = write(*r); (void)w; }
    }
    // Truncations.
    for (std::size_t n = 0; n < base.size(); n += 7) (void)json::from_json(std::string_view(base).substr(0, n));
}

TEST_CASE("json deep nesting is refused, not a stack overflow", "[model][adversarial][fuzz]") {
    std::string s = R"({"name":"x","extensions":[{"name":"e","value":)";
    for (int i = 0; i < 200000; ++i) s += R"({"t":"list","v":[)";
    auto r = json::from_json(s);
    CHECK_FALSE(r.has_value());
    std::string deep(300000, '[');
    CHECK_FALSE(json::from_json(deep).has_value());
}

TEST_CASE("trailing garbage after a valid file is either rejected or harmless", "[model][adversarial]") {
    auto bytes = *write(nlmtest::make_sample_model());
    bytes.insert(bytes.end(), 64, 0xAB);
    auto r = load(bytes);
    if (r) CHECK(*write(*r) == *write(nlmtest::make_sample_model()));
}

TEST_CASE("int range check is exact at int64 extremes", "[model][adversarial]") {
    Model m = tiny_base();
    AttrDef d = AttrDef::make("big", ValueKind::Int, Value::integer(0));
    d.has_range = true;
    d.min = 0;
    d.max = 9007199254740992.0;  // 2^53
    d.promoted = true;
    m.node_models[0].attributes.push_back(d);
    m.nodes[0].attrs.push_back({"big", Value::integer(9007199254740993LL)});  // 2^53 + 1 is out of range
    CHECK_FALSE(validate(m).has_value());
}
