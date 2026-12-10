#include "netlab/mpls/codec.hpp"

#include <charconv>
#include <format>

namespace netlab::mpls::codec {

namespace {

void escape_into(std::string& out, std::string_view s) {
    for (char c : s) {
        if (c == '\\' || c == '\n' || c == '=') out.push_back('\\');
        if (c == '\n') {
            out.push_back('n');
            continue;
        }
        out.push_back(c);
    }
}

std::string unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out.push_back(s[i]);
            continue;
        }
        ++i;
        out.push_back(s[i] == 'n' ? '\n' : s[i]);
    }
    return out;
}

}  // namespace

void Writer::put(std::string_view key, std::string_view value) {
    escape_into(out_, prefix_);
    escape_into(out_, key);
    out_.push_back('=');
    escape_into(out_, value);
    out_.push_back('\n');
}

void Writer::put_int(std::string_view key, std::int64_t value) { put(key, std::format("{}", value)); }

// The shortest form that round-trips: a 12-significant-digit rendering loses up to a few
// picoseconds of a refresh interval or a bucket rate, and the receiver then arms a timer that is
// not the one the sender advertised. `get_dbl` parses either with std::from_chars.
void Writer::put_dbl(std::string_view key, double value) { put(key, std::format("{}", value)); }

void Writer::open(std::string_view key, std::size_t index) { prefix_ = std::format("{}.{}.", key, index); }

void Writer::close() { prefix_.clear(); }

Reader::Reader(std::string_view encoded) {
    std::size_t pos = 0;
    while (pos < encoded.size()) {
        std::size_t end = pos;
        bool escaped = false;
        for (; end < encoded.size(); ++end) {
            if (escaped) {
                escaped = false;
                continue;
            }
            if (encoded[end] == '\\') {
                escaped = true;
                continue;
            }
            if (encoded[end] == '\n') break;
        }
        std::string_view line = encoded.substr(pos, end - pos);
        pos = end + 1;
        // Find the first unescaped '='.
        std::size_t eq = std::string_view::npos;
        escaped = false;
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (escaped) {
                escaped = false;
                continue;
            }
            if (line[i] == '\\') {
                escaped = true;
                continue;
            }
            if (line[i] == '=') {
                eq = i;
                break;
            }
        }
        if (eq == std::string_view::npos) continue;
        items_.emplace_back(unescape(line.substr(0, eq)), unescape(line.substr(eq + 1)));
    }
}

std::optional<std::string> Reader::get(std::string_view key) const {
    for (const auto& [k, v] : items_) {
        if (k == key) return v;
    }
    return std::nullopt;
}

std::int64_t Reader::get_int(std::string_view key, std::int64_t fallback) const {
    auto v = get(key);
    if (!v) return fallback;
    std::int64_t out = fallback;
    const char* first = v->data();
    const char* last = v->data() + v->size();
    if (std::from_chars(first, last, out).ec != std::errc{}) return fallback;
    return out;
}

double Reader::get_dbl(std::string_view key, double fallback) const {
    auto v = get(key);
    if (!v) return fallback;
    double out = fallback;
    const char* first = v->data();
    const char* last = v->data() + v->size();
    if (std::from_chars(first, last, out).ec != std::errc{}) return fallback;
    return out;
}

std::vector<std::string> Reader::get_all(std::string_view key) const {
    std::vector<std::string> out;
    for (const auto& [k, v] : items_) {
        if (k == key) out.push_back(v);
    }
    return out;
}

std::string Reader::element(std::string_view key, std::size_t index, std::string_view member) {
    return std::format("{}.{}.{}", key, index, member);
}

std::size_t Reader::count(std::string_view key) const {
    const std::string prefix = std::string(key) + ".";
    std::size_t highest = 0;
    bool any = false;
    for (const auto& [k, v] : items_) {
        (void)v;
        if (k.size() <= prefix.size() || k.compare(0, prefix.size(), prefix) != 0) continue;
        const std::size_t dot = k.find('.', prefix.size());
        if (dot == std::string::npos) continue;
        std::size_t index = 0;
        const char* first = k.data() + prefix.size();
        const char* last = k.data() + dot;
        if (std::from_chars(first, last, index).ec != std::errc{}) continue;
        any = true;
        if (index + 1 > highest) highest = index + 1;
    }
    return any ? highest : 0;
}

}  // namespace netlab::mpls::codec
