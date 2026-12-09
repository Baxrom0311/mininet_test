#include "netlab/cli/args.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <set>
#include <string>
#include <system_error>

namespace netlab::cli {
namespace {

std::unexpected<ArgError> arg_fail(std::string m) { return std::unexpected<ArgError>(ArgError{std::move(m)}); }

const OptionSpec* find_spec(std::span<const OptionSpec> specs, std::string_view name) {
    for (const auto& s : specs)
        if (s.name == name) return &s;
    return nullptr;
}

std::string quoted(std::string_view s) {
    // Keep diagnostics printable and bounded: control bytes become '?', long values are cut.
    constexpr std::size_t kMax = 64;
    std::string out = "'";
    std::size_t n = 0;
    for (char c : s) {
        if (n++ == kMax) {
            out += "...";
            break;
        }
        const auto u = static_cast<unsigned char>(c);
        out += (u < 0x20 || u == 0x7F) ? '?' : c;
    }
    out += "'";
    return out;
}

}  // namespace

bool ParsedArgs::has(std::string_view name) const { return opts_.find(name) != opts_.end(); }

std::optional<std::string> ParsedArgs::value(std::string_view name) const {
    const auto it = opts_.find(name);
    if (it == opts_.end() || it->second.empty()) return std::nullopt;
    return it->second.back();
}

std::vector<std::string> ParsedArgs::values(std::string_view name) const {
    const auto it = opts_.find(name);
    if (it == opts_.end()) return {};
    return it->second;
}

std::expected<ParsedArgs, ArgError> parse_args(std::span<const std::string_view> argv,
                                               std::span<const OptionSpec> specs) {
    ParsedArgs out;
    bool only_positional = false;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        const std::string_view a = argv[i];
        if (only_positional) {
            out.positionals_.emplace_back(a);
            continue;
        }
        if (a == "--") {
            only_positional = true;
            continue;
        }
        if (a == "-h") {
            out.opts_["help"].emplace_back();
            continue;
        }
        if (a.size() >= 2 && a[0] == '-' && a[1] != '-') {
            return arg_fail("short options are not supported: " + quoted(a) +
                            " (only -h is accepted; use the long form)");
        }
        if (a.size() <= 2 || a[0] != '-' || a[1] != '-') {
            out.positionals_.emplace_back(a);
            continue;
        }
        std::string_view body = a.substr(2);
        std::string_view inline_value;
        bool has_inline = false;
        if (const auto eq = body.find('='); eq != std::string_view::npos) {
            inline_value = body.substr(eq + 1);
            body = body.substr(0, eq);
            has_inline = true;
        }
        if (body.empty()) return arg_fail("empty option name in " + quoted(a));
        const OptionSpec* spec = find_spec(specs, body);
        if (!spec) return arg_fail("unknown option '--" + std::string(body) + "'");
        if (spec->type == ArgType::Flag) {
            if (has_inline) return arg_fail("option '--" + std::string(body) + "' takes no value");
            out.opts_[std::string(body)].emplace_back();
            continue;
        }
        if (has_inline) {
            out.opts_[std::string(body)].emplace_back(inline_value);
            continue;
        }
        if (i + 1 >= argv.size()) return arg_fail("option '--" + std::string(body) + "' needs a value");
        out.opts_[std::string(body)].emplace_back(argv[++i]);
    }
    return out;
}

// --- scalar parsers ---------------------------------------------------------------------------

std::expected<std::uint64_t, ArgError> parse_u64(std::string_view text) {
    if (text.empty()) return arg_fail("expected an unsigned integer, got an empty value");
    if (text[0] == '+' || text[0] == '-') return arg_fail("expected an unsigned integer, got " + quoted(text));
    std::uint64_t v = 0;
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto r = std::from_chars(begin, end, v, 10);
    if (r.ec == std::errc::result_out_of_range) return arg_fail("value out of range: " + quoted(text));
    if (r.ec != std::errc{} || r.ptr != end) return arg_fail("expected an unsigned integer, got " + quoted(text));
    return v;
}

std::expected<std::uint32_t, ArgError> parse_u32(std::string_view text) {
    auto v = parse_u64(text);
    if (!v) return std::unexpected(v.error());
    if (*v > 0xFFFFFFFFull) return arg_fail("value out of range: " + quoted(text));
    return static_cast<std::uint32_t>(*v);
}

std::expected<double, ArgError> parse_double(std::string_view text) {
    if (text.empty()) return arg_fail("expected a number, got an empty value");
    double v = 0;
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto r = std::from_chars(begin, end, v);
    if (r.ec == std::errc::result_out_of_range) return arg_fail("value out of range: " + quoted(text));
    if (r.ec != std::errc{} || r.ptr != end) return arg_fail("expected a number, got " + quoted(text));
    if (!std::isfinite(v)) return arg_fail("expected a finite number, got " + quoted(text));
    return v;
}

std::expected<SimTime, ArgError> parse_duration(std::string_view text) {
    static constexpr struct {
        std::string_view suffix;
        double ps;
    } kUnits[] = {
        {"ps", 1.0},          {"ns", 1e3},        {"us", 1e6},      {"ms", 1e9},
        {"secs", 1e12},       {"sec", 1e12},      {"min", 60e12},   {"h", 3600e12},
        {"s", 1e12},
    };
    std::string_view number = text;
    double unit = 1e12;  // seconds
    for (const auto& u : kUnits) {
        if (text.size() > u.suffix.size() && text.ends_with(u.suffix)) {
            number = text.substr(0, text.size() - u.suffix.size());
            unit = u.ps;
            break;
        }
    }
    auto v = parse_double(number);
    if (!v) return arg_fail("expected a duration such as '10', '250ms' or '1h', got " + quoted(text));
    if (*v < 0) return arg_fail("duration must not be negative: " + quoted(text));
    const double ps = *v * unit;
    if (!(ps <= 9.2e18)) return arg_fail("duration does not fit the picosecond clock: " + quoted(text));
    return SimTime::from_ps(static_cast<std::int64_t>(std::llround(ps)));
}

std::expected<std::vector<std::uint64_t>, ArgError> parse_seed_list(std::string_view text) {
    std::vector<std::uint64_t> seeds;
    // Membership in a tree, not a linear scan of everything accepted so far: the scan made the
    // parse quadratic (a 20 000-seed list spent ~5 s in argument parsing alone). The set is only
    // ever asked whether it contains a seed, never iterated, so the order of the result - which
    // fixes the sweep's layout and its run ids - still comes from the vector alone.
    std::set<std::uint64_t> seen;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const auto comma = text.find(',', pos);
        const auto item = text.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos);
        auto v = parse_u64(item);
        if (!v) return arg_fail("bad seed list " + quoted(text) + ": " + v.error().message);
        if (!seen.insert(*v).second)
            return arg_fail("duplicate seed " + std::to_string(*v) + " in " + quoted(text));
        seeds.push_back(*v);
        // The same bound as --seed-count: a sweep layout is one directory per seed, so the list
        // must not be able to drive it unbounded.
        if (seeds.size() > kMaxSweepSeeds)
            return arg_fail("too many seeds in " + quoted(text) + ": at most " +
                            std::to_string(kMaxSweepSeeds));
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    if (seeds.empty()) return arg_fail("empty seed list");
    return seeds;
}

bool glob_match(std::string_view pattern, std::string_view text) {
    // Classic two-pointer wildcard match: O(len(pattern) * len(text)) worst case, no recursion.
    std::size_t p = 0, t = 0;
    std::size_t star = std::string_view::npos, star_t = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            star_t = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++star_t;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

StatPattern StatPattern::parse(std::string_view text) {
    StatPattern out;
    const auto colon = text.find(':');
    if (colon == std::string_view::npos) {
        out.owner = "*";
        out.name = text.empty() ? "*" : std::string(text);
        return out;
    }
    const auto owner = text.substr(0, colon);
    const auto name = text.substr(colon + 1);
    out.owner = owner.empty() ? "*" : std::string(owner);
    out.name = name.empty() ? "*" : std::string(name);
    return out;
}

bool StatPattern::matches(std::string_view owner_text, std::string_view name_text) const {
    return glob_match(owner, owner_text) && glob_match(name, name_text);
}

std::string StatPattern::to_string() const { return owner + ":" + name; }

bool stat_matches(const StatPattern& p, std::string_view owner, std::string_view name) {
    if (!glob_match(p.name, name)) return false;
    if (glob_match(p.owner, owner)) return true;
    const bool plain = p.owner.find_first_of("*?") == std::string::npos;
    return plain && owner.size() > p.owner.size() && owner.starts_with(p.owner) &&
           owner[p.owner.size()] == '.';
}

std::string format_options(std::span<const OptionSpec> specs) {
    std::vector<std::string> left;
    left.reserve(specs.size());
    std::size_t width = 0;
    for (const auto& s : specs) {
        std::string l = "  --";
        l += s.name;
        if (s.type == ArgType::Value) {
            l += ' ';
            l += s.metavar.empty() ? std::string_view("VALUE") : s.metavar;
        }
        width = std::max(width, l.size());
        left.push_back(std::move(l));
    }
    std::string out;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        out += left[i];
        if (!specs[i].help.empty()) {
            out.append(width - left[i].size() + 2, ' ');
            out += specs[i].help;
        }
        out += '\n';
    }
    return out;
}

}  // namespace netlab::cli
