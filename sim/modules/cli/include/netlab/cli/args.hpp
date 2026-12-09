#pragma once
// Command-line parsing. Deliberately small and strict: everything the parser accepts is listed
// in an OptionSpec table, so an unknown or misspelt option is an error instead of being ignored.
//
// Grammar:
//   arg      := "--" | long | positional
//   long     := "--" name [ "=" value ]        value may also be the following argument
//   "-h"     is the only short option (alias of "--help"); any other "-x" is an error
//   after a bare "--" every remaining argument is positional
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"

namespace netlab::cli {

enum class ArgType : std::uint8_t {
    Flag,   // --name            (no value)
    Value,  // --name VALUE or --name=VALUE
};

struct OptionSpec {
    std::string_view name;      // without the leading dashes
    ArgType type = ArgType::Value;
    std::string_view metavar;   // shown in --help for Value options
    std::string_view help;
};

struct ArgError {
    std::string message;
};

class ParsedArgs {
public:
    bool has(std::string_view name) const;
    // Last occurrence of a Value option, or nullopt.
    std::optional<std::string> value(std::string_view name) const;
    // Every occurrence, in command-line order (empty when absent).
    std::vector<std::string> values(std::string_view name) const;
    const std::vector<std::string>& positionals() const { return positionals_; }

private:
    friend std::expected<ParsedArgs, ArgError> parse_args(std::span<const std::string_view>,
                                                          std::span<const OptionSpec>);
    std::vector<std::string> positionals_;
    std::map<std::string, std::vector<std::string>, std::less<>> opts_;
};

// `argv` must not contain the program name. Never throws.
std::expected<ParsedArgs, ArgError> parse_args(std::span<const std::string_view> argv,
                                               std::span<const OptionSpec> specs);

// --- scalar value parsers (full-string, locale independent, range checked) --------------------
std::expected<std::uint64_t, ArgError> parse_u64(std::string_view text);
std::expected<std::uint32_t, ArgError> parse_u32(std::string_view text);
std::expected<double, ArgError> parse_double(std::string_view text);
// "<number>[ps|ns|us|ms|s|sec|secs|min|h]"; no unit means seconds. Must be finite and >= 0 and
// fit the picosecond clock.
std::expected<SimTime, ArgError> parse_duration(std::string_view text);
// Most seeds a sweep may be given, the same bound for --seeds and for --seed-count: one seed is
// one run directory, so the layout must not be drivable without a limit.
inline constexpr std::size_t kMaxSweepSeeds = 100000;
// Comma-separated list of unsigned 64-bit seeds; duplicates are rejected, order is kept, at most
// kMaxSweepSeeds of them. Linear in the length of the list.
std::expected<std::vector<std::uint64_t>, ArgError> parse_seed_list(std::string_view text);

// Shell-style glob over the whole string, supporting '*' (any run, including empty) and '?'
// (exactly one character). Iterative: no recursion, no backtracking blow-up.
bool glob_match(std::string_view pattern, std::string_view text);

// "owner:name" selection pattern. Without a ':' the whole text is the name pattern and the owner
// pattern is "*". An empty side means "*".
struct StatPattern {
    std::string owner = "*";
    std::string name = "*";
    static StatPattern parse(std::string_view text);
    bool matches(std::string_view owner_text, std::string_view name_text) const;
    std::string to_string() const;
};

// True when `p` selects the statistic (owner, name): the two globs match, or - as a
// convenience taken from netmodel's own selection rule - the owner pattern has no wildcard and
// is a dot-separated prefix of the owner, so "n1" selects every statistic of node n1's modules
// and channels.
bool stat_matches(const StatPattern& p, std::string_view owner, std::string_view name);

// Renders an option table for --help, aligned, in the order of `specs`.
std::string format_options(std::span<const OptionSpec> specs);

}  // namespace netlab::cli
