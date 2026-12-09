// Argument parsing, value parsers, globs - including hostile input.
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/cli/args.hpp"

using namespace netlab;
using netlab::cli::ArgType;
using netlab::cli::OptionSpec;

namespace {

constexpr std::array<OptionSpec, 4> kSpecs{{
    {"seed", ArgType::Value, "N", "the seed"},
    {"out", ArgType::Value, "DIR", "output"},
    {"trace", ArgType::Flag, "", "trace"},
    {"help", ArgType::Flag, "", "help"},
}};

cli::ParsedArgs must_parse(std::vector<std::string_view> argv) {
    auto r = cli::parse_args(argv, kSpecs);
    REQUIRE(r.has_value());
    return *r;
}

std::string error_of(std::vector<std::string_view> argv) {
    auto r = cli::parse_args(argv, kSpecs);
    REQUIRE_FALSE(r.has_value());
    return r.error().message;
}

}  // namespace

TEST_CASE("options accept both the separate and the inline form") {
    const auto a = must_parse({"--seed", "42", "--out", "d"});
    CHECK(a.value("seed") == "42");
    CHECK(a.value("out") == "d");
    const auto b = must_parse({"--seed=42", "--out=d"});
    CHECK(b.value("seed") == "42");
    CHECK(b.value("out") == "d");
    CHECK_FALSE(b.has("trace"));
}

TEST_CASE("flags take no value and repeat harmlessly") {
    const auto a = must_parse({"--trace", "--trace"});
    CHECK(a.has("trace"));
    CHECK(error_of({"--trace=yes"}) == "option '--trace' takes no value");
}

TEST_CASE("positionals, -- and -h") {
    const auto a = must_parse({"model.nlm", "--seed", "1", "second"});
    REQUIRE(a.positionals().size() == 2);
    CHECK(a.positionals()[0] == "model.nlm");
    CHECK(a.positionals()[1] == "second");
    const auto b = must_parse({"--", "--seed", "--trace"});
    CHECK(b.positionals() == std::vector<std::string>{"--seed", "--trace"});
    CHECK_FALSE(b.has("seed"));
    CHECK(must_parse({"-h"}).has("help"));
}

TEST_CASE("the last occurrence of a value option wins and all are kept") {
    const auto a = must_parse({"--seed", "1", "--seed", "2"});
    CHECK(a.value("seed") == "2");
    CHECK(a.values("seed") == std::vector<std::string>{"1", "2"});
    CHECK(a.values("out").empty());
}

TEST_CASE("unknown and malformed options are refused, never ignored") {
    CHECK(error_of({"--nope"}) == "unknown option '--nope'");
    CHECK(error_of({"--seed"}) == "option '--seed' needs a value");
    CHECK(error_of({"--="}) == "empty option name in '--='");
    CHECK(error_of({"-x"}).starts_with("short options are not supported"));
    // Control characters and over-long values stay printable and bounded in diagnostics.
    const std::string nasty = std::string("-") + std::string(300, 'x') + "\x01";
    const auto msg = error_of({nasty});
    CHECK(msg.find('\x01') == std::string::npos);
    CHECK(msg.size() < 200);
}

TEST_CASE("unsigned integer parsing is strict") {
    CHECK(cli::parse_u64("0").value() == 0);
    CHECK(cli::parse_u64("18446744073709551615").value() == std::numeric_limits<std::uint64_t>::max());
    CHECK_FALSE(cli::parse_u64("18446744073709551616").has_value());
    CHECK_FALSE(cli::parse_u64("-1").has_value());
    CHECK_FALSE(cli::parse_u64("+1").has_value());
    CHECK_FALSE(cli::parse_u64("1 ").has_value());
    CHECK_FALSE(cli::parse_u64(" 1").has_value());
    CHECK_FALSE(cli::parse_u64("1e3").has_value());
    CHECK_FALSE(cli::parse_u64("0x10").has_value());
    CHECK_FALSE(cli::parse_u64("").has_value());
    CHECK(cli::parse_u32("4294967295").value() == 4294967295u);
    CHECK_FALSE(cli::parse_u32("4294967296").has_value());
}

TEST_CASE("double parsing rejects junk and non-finite values") {
    CHECK(cli::parse_double("1.5").value() == 1.5);
    CHECK(cli::parse_double("-2e-3").value() == -2e-3);
    CHECK_FALSE(cli::parse_double("1.5x").has_value());
    CHECK_FALSE(cli::parse_double("inf").has_value());
    CHECK_FALSE(cli::parse_double("nan").has_value());
    CHECK_FALSE(cli::parse_double("1e400").has_value());
}

TEST_CASE("durations: units and exactness") {
    CHECK(cli::parse_duration("10").value().ps() == 10'000'000'000'000LL);
    CHECK(cli::parse_duration("10s").value().ps() == 10'000'000'000'000LL);
    CHECK(cli::parse_duration("10sec").value().ps() == 10'000'000'000'000LL);
    CHECK(cli::parse_duration("10secs").value().ps() == 10'000'000'000'000LL);
    CHECK(cli::parse_duration("250ms").value().ps() == 250'000'000'000LL);
    CHECK(cli::parse_duration("1.5ms").value().ps() == 1'500'000'000LL);
    CHECK(cli::parse_duration("7us").value().ps() == 7'000'000LL);
    CHECK(cli::parse_duration("7ns").value().ps() == 7'000LL);
    CHECK(cli::parse_duration("7ps").value().ps() == 7LL);
    CHECK(cli::parse_duration("2min").value().ps() == 120'000'000'000'000LL);
    CHECK(cli::parse_duration("1h").value().ps() == 3'600'000'000'000'000LL);
    CHECK(cli::parse_duration("0").value().ps() == 0);
    CHECK_FALSE(cli::parse_duration("-1").has_value());
    CHECK_FALSE(cli::parse_duration("1y").has_value());
    CHECK_FALSE(cli::parse_duration("ms").has_value());
    CHECK_FALSE(cli::parse_duration("1e30").has_value());  // beyond the picosecond clock
}

TEST_CASE("seed lists keep their order and reject duplicates") {
    CHECK(cli::parse_seed_list("1,2,3").value() == std::vector<std::uint64_t>{1, 2, 3});
    CHECK(cli::parse_seed_list("3,1,2").value() == std::vector<std::uint64_t>{3, 1, 2});
    CHECK(cli::parse_seed_list("7").value() == std::vector<std::uint64_t>{7});
    CHECK_FALSE(cli::parse_seed_list("1,1").has_value());
    CHECK_FALSE(cli::parse_seed_list("1,,2").has_value());
    CHECK_FALSE(cli::parse_seed_list(",").has_value());
    CHECK_FALSE(cli::parse_seed_list("").has_value());
    CHECK_FALSE(cli::parse_seed_list("1,x").has_value());
}

TEST_CASE("glob matching") {
    CHECK(cli::glob_match("*", ""));
    CHECK(cli::glob_match("*", "anything"));
    CHECK(cli::glob_match("a*", "abc"));
    CHECK(cli::glob_match("*c", "abc"));
    CHECK(cli::glob_match("a*c", "abc"));
    CHECK(cli::glob_match("a*c", "ac"));
    CHECK(cli::glob_match("a?c", "abc"));
    CHECK_FALSE(cli::glob_match("a?c", "ac"));
    CHECK_FALSE(cli::glob_match("abc", "abcd"));
    CHECK(cli::glob_match("n0.*", "n0.proc"));
    CHECK_FALSE(cli::glob_match("n0.*", "n1.proc"));
    // Pathological pattern: must still terminate quickly.
    CHECK_FALSE(cli::glob_match(std::string(40, '*') + "b", std::string(2000, 'a')));
}

TEST_CASE("statistic patterns") {
    const auto p = cli::StatPattern::parse("n0.proc:Traffic*");
    CHECK(p.owner == "n0.proc");
    CHECK(p.name == "Traffic*");
    CHECK(p.matches("n0.proc", "Traffic Sent (packets/sec)"));
    CHECK_FALSE(p.matches("n1.proc", "Traffic Sent (packets/sec)"));
    const auto q = cli::StatPattern::parse("delay");
    CHECK(q.owner == "*");
    CHECK(q.name == "delay");
    const auto r = cli::StatPattern::parse(":");
    CHECK(r.owner == "*");
    CHECK(r.name == "*");
    CHECK(cli::StatPattern::parse("a:b").to_string() == "a:b");
}

// The owner-prefix shorthand needs the colon: a selection without one is a *name* pattern, so
// `n1` means `*:n1` and selects nothing on a normal model, while `n1:` selects every statistic
// of node n1. cli.md used to give `n1` as the example for the shorthand.
TEST_CASE("the owner-prefix shorthand only applies to an owner pattern") {
    const auto no_colon = cli::StatPattern::parse("n1");
    CHECK(no_colon.to_string() == "*:n1");
    CHECK_FALSE(cli::stat_matches(no_colon, "n1.proc", "Traffic Sink.Traffic Received (packets/sec)"));
    CHECK(cli::stat_matches(no_colon, "anything", "n1"));

    const auto with_colon = cli::StatPattern::parse("n1:");
    CHECK(with_colon.to_string() == "n1:*");
    CHECK(cli::stat_matches(with_colon, "n1.proc", "Traffic Sink.Traffic Received (packets/sec)"));
    CHECK(cli::stat_matches(with_colon, "n1.rx.channel [0]", "whatever"));
    CHECK(cli::stat_matches(with_colon, "n1", "the owner itself still matches its own prefix"));
    CHECK_FALSE(cli::stat_matches(with_colon, "n10.proc", "not a dot-extension of n1"));
}

TEST_CASE("the option table renders aligned help") {
    const std::string help = cli::format_options(kSpecs);
    CHECK(help.find("--seed N") != std::string::npos);
    CHECK(help.find("--trace ") != std::string::npos);
    // No trailing spaces and one line per option.
    CHECK(help.find(" \n") == std::string::npos);
    CHECK(std::count(help.begin(), help.end(), '\n') == 4);
}

// The duplicate check used to be a linear scan of the seeds accepted so far, so parsing was
// quadratic: a 20 000-seed --seeds list spent seconds in argument parsing alone. It is a tree
// lookup now, and the list has the same upper bound as --seed-count.
TEST_CASE("a large seed list parses in linear time and is bounded") {
    const auto list_of = [](std::size_t n) {
        std::string text;
        for (std::size_t i = 1; i <= n; ++i) {
            if (i > 1) text += ',';
            text += std::to_string(i);
        }
        return text;
    };
    const auto t0 = std::chrono::steady_clock::now();
    auto many = cli::parse_seed_list(list_of(20000));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(many.has_value());
    CHECK(many->size() == 20000);
    CHECK(many->front() == 1);
    CHECK(many->back() == 20000);  // the order of the list is kept
    // Generous even for an instrumented build; the quadratic version needed seconds.
    CHECK(ms < 2000.0);
    // A duplicate anywhere in a long list is still found.
    auto dup = cli::parse_seed_list(list_of(5000) + ",17");
    REQUIRE_FALSE(dup.has_value());
    CHECK(dup.error().message.find("duplicate seed 17") != std::string::npos);
    CHECK(dup.error().message.size() < 200);  // the whole list is never echoed back
    // And the list cannot drive the sweep layout without a bound.
    CHECK_FALSE(cli::parse_seed_list(list_of(cli::kMaxSweepSeeds + 1)).has_value());
}
