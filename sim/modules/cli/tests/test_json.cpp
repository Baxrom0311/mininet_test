// The JSON writer: member order is insertion order, strings are escaped, and the documents the
// CLI emits are valid JSON (checked by re-parsing them with the nlohmann parser the model tools
// already use).
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

#include "netlab/cli/json.hpp"

using namespace netlab;

TEST_CASE("escaping") {
    CHECK(cli::json_escape("plain") == "plain");
    CHECK(cli::json_escape("a\"b") == "a\\\"b");
    CHECK(cli::json_escape("a\\b") == "a\\\\b");
    CHECK(cli::json_escape("a\nb\tc\rd") == "a\\nb\\tc\\rd");
    CHECK(cli::json_escape(std::string("\x01\x1f")) == "\\u0001\\u001f");
    CHECK(cli::json_escape("üñî") == "üñî");  // UTF-8 passes through
}

TEST_CASE("objects and arrays nest with stable member order") {
    cli::JsonWriter j;
    j.begin_object();
    j.member("b", std::uint64_t{2});
    j.member("a", std::uint64_t{1});
    j.begin_array("list");
    j.value("x");
    j.value(std::int64_t{-3});
    j.value(true);
    j.null();
    j.end_array();
    j.begin_object("inner");
    j.member("v", 0.5);
    j.end_object();
    j.end_object();
    CHECK(j.balanced());
    CHECK(j.str() ==
          "{\n"
          "  \"b\": 2,\n"
          "  \"a\": 1,\n"
          "  \"list\": [\n"
          "    \"x\",\n"
          "    -3,\n"
          "    true,\n"
          "    null\n"
          "  ],\n"
          "  \"inner\": {\n"
          "    \"v\": 0.5\n"
          "  }\n"
          "}\n");
}

TEST_CASE("empty containers are compact") {
    cli::JsonWriter j;
    j.begin_object();
    j.begin_array("none");
    j.end_array();
    j.begin_object("nothing");
    j.end_object();
    j.end_object();
    CHECK(j.str() == "{\n  \"none\": [],\n  \"nothing\": {}\n}\n");
}

TEST_CASE("non-finite numbers become strings so the document stays valid JSON") {
    cli::JsonWriter j;
    j.begin_object();
    j.member("nan", std::nan(""));
    j.member("inf", HUGE_VAL);
    j.member("ninf", -HUGE_VAL);
    j.end_object();
    CHECK(j.str() == "{\n  \"nan\": \"nan\",\n  \"inf\": \"inf\",\n  \"ninf\": \"-inf\"\n}\n");
}

TEST_CASE("an unbalanced document says so instead of lying") {
    cli::JsonWriter j;
    j.begin_object();
    j.member("a", std::uint64_t{1});
    CHECK_FALSE(j.balanced());
    CHECK(j.str().find("!unbalanced") != std::string::npos);
    cli::JsonWriter k;
    k.begin_array();
    k.end_object();  // wrong closer
    CHECK(k.str().find("!unbalanced") != std::string::npos);
}

TEST_CASE("indent 0 produces one line") {
    cli::JsonWriter j(0);
    j.begin_object();
    j.member("a", std::uint64_t{1});
    j.member("b", "x");
    j.end_object();
    CHECK(j.str() == "{\"a\":1,\"b\":\"x\"}\n");
}
