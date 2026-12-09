#include "netlab/process/attributes.hpp"

#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace netlab::process {

std::optional<AttrValue> MapAttrStore::get(ObjId obj, std::string_view name) const {
    std::lock_guard lk(mu_);
    auto it = m_.find(std::pair<ObjId, std::string>{obj, std::string(name)});
    if (it == m_.end()) return std::nullopt;
    return it->second;
}

bool MapAttrStore::exists(ObjId obj, std::string_view name) const {
    std::lock_guard lk(mu_);
    return m_.contains(std::pair<ObjId, std::string>{obj, std::string(name)});
}

void MapAttrStore::set(ObjId obj, std::string_view name, AttrValue v) {
    std::lock_guard lk(mu_);
    m_[std::pair<ObjId, std::string>{obj, std::string(name)}] = std::move(v);
}

namespace {
std::optional<double> parse_double(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    if (s.empty()) return std::nullopt;
    // Symbolic values such as "Infinity" are per-attribute symbols whose number comes from the
    // model's AttrDef (Network::attr_symbol), not from a global convention: the real
    // simple_source pairs "Infinity" with -1.0. They do not parse here.
    // OPNET writes thousands separators ("9,600"); strip them.
    std::string clean;
    clean.reserve(s.size());
    for (char c : s)
        if (c != ',') clean.push_back(c);
    // std::from_chars accepts "inf"/"nan"; an attribute string is a plain decimal number here
    for (char c : clean)
        if (!(c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E' || (c >= '0' && c <= '9')))
            return std::nullopt;
    double d = 0;
    const char* b = clean.data();
    const char* e = b + clean.size();
    auto r = std::from_chars(b, e, d);
    if (r.ec != std::errc{} || r.ptr != e) return std::nullopt;
    return d;
}
}  // namespace

namespace {
// A double -> int64 cast is undefined outside the int64 range.
std::optional<std::int64_t> to_int(double d) {
    if (!std::isfinite(d) || d < -9.2233720368547758e18 || d >= 9.2233720368547758e18) return std::nullopt;
    return static_cast<std::int64_t>(d);
}
}  // namespace

std::optional<std::int64_t> attr_as_int(const AttrValue& v) {
    switch (v.index()) {
        case 0: return std::get<0>(v);
        case 1: return to_int(std::get<1>(v));
        case 2: {
            auto d = parse_double(std::get<2>(v));
            if (!d) return std::nullopt;
            return to_int(*d);
        }
        case 3: return static_cast<std::int64_t>(std::get<3>(v));
    }
    return std::nullopt;
}

std::optional<double> attr_as_double(const AttrValue& v) {
    switch (v.index()) {
        case 0: return static_cast<double>(std::get<0>(v));
        case 1: return std::get<1>(v);
        case 2: return parse_double(std::get<2>(v));
        case 3: return static_cast<double>(std::get<3>(v));
    }
    return std::nullopt;
}

std::optional<bool> attr_as_toggle(const AttrValue& v) {
    if (v.index() == 2) {
        std::string s = std::get<2>(v);
        std::size_t b = s.find_first_not_of(" \t");
        std::size_t e = s.find_last_not_of(" \t");
        s = b == std::string::npos ? std::string{} : s.substr(b, e - b + 1);
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (s == "enabled" || s == "true" || s == "yes" || s == "on" || s == "1") return true;
        if (s == "disabled" || s == "false" || s == "no" || s == "off" || s == "0") return false;
        return std::nullopt;
    }
    auto i = attr_as_int(v);
    if (!i) return std::nullopt;
    return *i != 0;
}

std::optional<std::string> attr_as_string(const AttrValue& v) { return attr_to_string(v); }

std::optional<ObjId> attr_as_objid(const AttrValue& v) {
    if (v.index() == 3) return std::get<3>(v);
    if (v.index() == 0) {
        const auto i = std::get<0>(v);
        if (i < 0 || i >= static_cast<std::int64_t>(kInvalidObjId)) return std::nullopt;
        return static_cast<ObjId>(i);
    }
    return std::nullopt;
}

std::string attr_to_string(const AttrValue& v) {
    switch (v.index()) {
        case 0: return std::to_string(std::get<0>(v));
        case 1: {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.17g", std::get<1>(v));
            return buf;
        }
        case 2: return std::get<2>(v);
        case 3: return "objid:" + std::to_string(std::get<3>(v));
    }
    return {};
}

}  // namespace netlab::process
