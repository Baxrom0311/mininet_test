#include "netlab/process/attributes.hpp"

#include <charconv>
#include <cmath>

namespace netlab::process {

std::optional<AttrValue> MapAttributeStore::get(Objid obj, std::string_view name) const {
    std::lock_guard lk(mu_);
    auto it = values_.find(std::pair<Objid, std::string>{obj, std::string(name)});
    if (it == values_.end()) return std::nullopt;
    return it->second;
}

bool MapAttributeStore::set(Objid obj, std::string_view name, AttrValue v) {
    std::lock_guard lk(mu_);
    values_[std::pair<Objid, std::string>{obj, std::string(name)}] = std::move(v);
    return true;
}

std::vector<std::string> MapAttributeStore::names(Objid obj) const {
    std::lock_guard lk(mu_);
    std::vector<std::string> out;
    for (auto it = values_.lower_bound(std::pair<Objid, std::string>{obj, std::string()});
         it != values_.end() && it->first.first == obj; ++it)
        out.push_back(it->first.second);
    return out;  // map order == sorted
}

std::optional<double> attr_as_double(const AttrValue& v) {
    if (auto* d = std::get_if<double>(&v)) return *d;
    if (auto* i = std::get_if<std::int64_t>(&v)) return static_cast<double>(*i);
    if (auto* t = std::get_if<Toggle>(&v)) return t->on ? 1.0 : 0.0;
    if (auto* s = std::get_if<std::string>(&v)) {
        if (*s == "infinity" || *s == "inf") return std::numeric_limits<double>::infinity();
        double d = 0;
        auto r = std::from_chars(s->data(), s->data() + s->size(), d);
        if (r.ec == std::errc{} && r.ptr == s->data() + s->size()) return d;
    }
    return std::nullopt;
}

std::optional<std::int64_t> attr_as_int(const AttrValue& v) {
    if (auto* i = std::get_if<std::int64_t>(&v)) return *i;
    if (auto* d = std::get_if<double>(&v)) {
        if (!std::isfinite(*d)) return std::nullopt;
        return static_cast<std::int64_t>(std::llround(*d));
    }
    if (auto* t = std::get_if<Toggle>(&v)) return t->on ? 1 : 0;
    if (auto* o = std::get_if<ObjidRef>(&v)) return o->id;
    if (auto* s = std::get_if<std::string>(&v)) {
        std::int64_t i = 0;
        auto r = std::from_chars(s->data(), s->data() + s->size(), i);
        if (r.ec == std::errc{} && r.ptr == s->data() + s->size()) return i;
    }
    return std::nullopt;
}

std::optional<std::string> attr_as_string(const AttrValue& v) {
    if (auto* s = std::get_if<std::string>(&v)) return *s;
    if (auto* i = std::get_if<std::int64_t>(&v)) return std::to_string(*i);
    if (auto* d = std::get_if<double>(&v)) {
        char buf[64];
        auto r = std::to_chars(buf, buf + sizeof buf, *d);
        return std::string(buf, r.ptr);
    }
    if (auto* t = std::get_if<Toggle>(&v)) return std::string(t->on ? "enabled" : "disabled");
    if (auto* o = std::get_if<ObjidRef>(&v)) return std::to_string(o->id);
    return std::nullopt;
}

std::optional<bool> attr_as_toggle(const AttrValue& v) {
    if (auto* t = std::get_if<Toggle>(&v)) return t->on;
    if (auto* i = std::get_if<std::int64_t>(&v)) return *i != 0;
    if (auto* s = std::get_if<std::string>(&v)) {
        if (*s == "enabled" || *s == "true" || *s == "1") return true;
        if (*s == "disabled" || *s == "false" || *s == "0") return false;
    }
    return std::nullopt;
}

std::optional<Objid> attr_as_objid(const AttrValue& v) {
    if (auto* o = std::get_if<ObjidRef>(&v)) return o->id;
    if (auto* i = std::get_if<std::int64_t>(&v)) return static_cast<Objid>(*i);
    return std::nullopt;
}

}  // namespace netlab::process
