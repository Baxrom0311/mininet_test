// Semantic validation of a Model. Reports the first problem with a precise path.
#include <cmath>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "netlab/model/io.hpp"
#include "netlab/model/model.hpp"

namespace netlab::model {
namespace {

using Res = std::optional<Error>;

// Lazily rendered path: a stack-allocated chain, only turned into text when an error is reported.
struct Path {
    const Path* parent = nullptr;
    const char* field = nullptr;  // null => root marker
    long idx = -1;
    std::string str() const {
        std::vector<const Path*> chain;
        for (const Path* p = this; p; p = p->parent)
            if (p->field) chain.push_back(p);
        std::string s;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            if (!s.empty()) s += '.';
            s += (*it)->field;
            if ((*it)->idx >= 0) s += "[" + std::to_string((*it)->idx) + "]";
        }
        return s;
    }
};
const Path kRoot{};
Path top(const char* f) { return Path{nullptr, f, -1}; }
Path at(const Path& base, const char* field, std::size_t i) { return Path{&base, field, static_cast<long>(i)}; }
Path dot(const Path& base, const char* field) { return Path{&base, field, -1}; }

Res fail(const Path& path, std::string msg, ErrorCode code = ErrorCode::Invalid) {
    return Error{code, path.str(), std::move(msg)};
}

const char* kind_name(ValueKind k) {
    switch (k) {
        case ValueKind::Bool: return "bool";
        case ValueKind::Int: return "int";
        case ValueKind::Double: return "double";
        case ValueKind::String: return "string";
        case ValueKind::Enum: return "enum";
        case ValueKind::List: return "list";
        case ValueKind::Compound: return "compound";
    }
    return "?";
}

bool utf8_ok(std::string_view s) {
    std::size_t i = 0;
    const auto n = s.size();
    auto cont = [&](std::size_t k) { return k < n && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80; };
    while (i < n) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (!cont(i + 1)) return false;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (!cont(i + 1) || !cont(i + 2)) return false;
            const auto c1 = static_cast<unsigned char>(s[i + 1]);
            if (c == 0xE0 && c1 < 0xA0) return false;   // overlong
            if (c == 0xED && c1 >= 0xA0) return false;  // surrogates
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (!cont(i + 1) || !cont(i + 2) || !cont(i + 3)) return false;
            const auto c1 = static_cast<unsigned char>(s[i + 1]);
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c == 0xF4 && c1 >= 0x90) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

Res check_text(const Path& path, std::string_view s) {
    if (!utf8_ok(s)) return fail(path, "string is not valid UTF-8");
    return std::nullopt;
}

Res check_name(const Path& path, std::string_view s) {
    if (s.empty()) return fail(path, "name must not be empty");
    if (s.size() > kMaxNameLength) return fail(path, "name longer than 256 bytes");
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7f) return fail(path, "name contains a control character");
    }
    return check_text(path, s);
}

// Optional reference: empty is allowed; otherwise it must resolve.
using Index = std::unordered_map<std::string_view, std::size_t>;

template <class T>
Index build_index(const std::vector<T>& v) {
    Index idx;
    idx.reserve(v.size() * 2);
    for (std::size_t i = 0; i < v.size(); ++i) idx.emplace(std::string_view(v[i].name), i);
    return idx;
}

template <class T>
Res check_unique_names(const Path& base, const char* field, const std::vector<T>& v) {
    std::unordered_set<std::string_view> seen;
    seen.reserve(v.size() * 2);
    for (std::size_t i = 0; i < v.size(); ++i) {
        const auto ip = at(base, field, i);
        const auto p = dot(ip, "name");
        if (auto e = check_name(p, v[i].name)) return e;
        if (!seen.insert(std::string_view(v[i].name)).second)
            return fail(p, "duplicate name '" + v[i].name + "'");
    }
    return std::nullopt;
}

bool finite(double d) { return std::isfinite(d); }

// ---- values ---------------------------------------------------------------------------------

Res check_value(const Path& path, const Value& v, int depth) {
    if (depth > kMaxValueDepth) return fail(path, "value nesting deeper than 32", ErrorCode::LimitExceeded);
    const bool is_list = v.kind == ValueKind::List;
    const bool is_comp = v.kind == ValueKind::Compound;
    // Canonical form: members not used by `kind` must be at their defaults.
    if (v.kind != ValueKind::Bool && v.b) return fail(path, "stray bool member");
    if (v.kind != ValueKind::Int && v.i != 0) return fail(path, "stray int member");
    if (v.kind != ValueKind::Double && !(v.d == 0.0 && !std::signbit(v.d))) return fail(path, "stray double member");
    if (v.kind != ValueKind::String && v.kind != ValueKind::Enum && !v.s.empty()) return fail(path, "stray string member");
    if (!is_list && !v.items.empty()) return fail(path, "stray list items");
    if (!is_comp && !v.fields.empty()) return fail(path, "stray compound fields");
    switch (v.kind) {
        case ValueKind::Bool:
        case ValueKind::Int: return std::nullopt;
        case ValueKind::Double:
            if (!finite(v.d)) return fail(path, "double must be finite");
            return std::nullopt;
        case ValueKind::String: return check_text(path, v.s);
        case ValueKind::Enum: return check_name(path, v.s);
        case ValueKind::List:
            for (std::size_t i = 0; i < v.items.size(); ++i)
                if (auto e = check_value(at(path, "items", i), v.items[i], depth + 1)) return e;
            return std::nullopt;
        case ValueKind::Compound: {
            std::unordered_set<std::string_view> seen;
            for (std::size_t i = 0; i < v.fields.size(); ++i) {
                const auto p = at(path, "fields", i);
                if (auto e = check_name(dot(p, "name"), v.fields[i].name)) return e;
                if (!seen.insert(std::string_view(v.fields[i].name)).second)
                    return fail(dot(p, "name"), "duplicate field '" + v.fields[i].name + "'");
                if (auto e = check_value(dot(p, "value"), v.fields[i].value, depth + 1)) return e;
            }
            return std::nullopt;
        }
    }
    return fail(path, "unknown value kind");
}

Res check_named_values(const Path& base, const char* field, const std::vector<NamedValue>& v) {
    std::unordered_set<std::string_view> seen;
    const bool small = v.size() <= 16;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const auto p = at(base, field, i);
        if (auto e = check_name(dot(p, "name"), v[i].name)) return e;
        bool dup = false;
        if (small) {
            for (std::size_t k = 0; k < i; ++k)
                if (v[k].name == v[i].name) { dup = true; break; }
        } else {
            dup = !seen.insert(std::string_view(v[i].name)).second;
        }
        if (dup) return fail(dot(p, "name"), "duplicate name '" + v[i].name + "'");
        if (auto e = check_value(dot(p, "value"), v[i].value, 0)) return e;
    }
    return std::nullopt;
}

// ---- attribute definitions --------------------------------------------------------------------

bool kind_ok(ValueKind k) { return static_cast<std::uint8_t>(k) <= static_cast<std::uint8_t>(ValueKind::Compound); }

// Exact comparison of an int64 against a double bound (no int64 -> double rounding).
constexpr double kTwo63 = 9223372036854775808.0;
bool int_below(std::int64_t v, double lo) {
    if (lo >= kTwo63) return true;
    if (lo < -kTwo63) return false;
    return v < static_cast<std::int64_t>(std::ceil(lo));
}
bool int_above(std::int64_t v, double hi) {
    if (hi >= kTwo63) return false;
    if (hi < -kTwo63) return true;
    return v > static_cast<std::int64_t>(std::floor(hi));
}

// Conformance of `v` to a (kind, def) pair; def supplies enum values / fields / range.
Res conform(const Path& path, const Value& v, ValueKind kind, const AttrDef& def, int depth) {
    if (depth > kMaxValueDepth) return fail(path, "value nesting deeper than 32", ErrorCode::LimitExceeded);
    if (v.kind != kind)
        return fail(path, std::string("expected ") + kind_name(kind) + ", got " + kind_name(v.kind));
    switch (kind) {
        case ValueKind::Bool:
        case ValueKind::String: return std::nullopt;
        case ValueKind::Int:
            if (def.has_range && (int_below(v.i, def.min) || int_above(v.i, def.max)))
                return fail(path, "value " + std::to_string(v.i) + " outside range");
            return std::nullopt;
        case ValueKind::Double:
            if (def.has_range && (v.d < def.min || v.d > def.max)) return fail(path, "value outside range");
            return std::nullopt;
        case ValueKind::Enum:
            for (const auto& e : def.enum_values)
                if (e == v.s) return std::nullopt;
            return fail(path, "'" + v.s + "' is not a member of enum '" + def.name + "'");
        case ValueKind::List:
            for (std::size_t i = 0; i < v.items.size(); ++i)
                if (auto e = conform(at(path, "items", i), v.items[i], def.element_kind, def, depth + 1)) return e;
            return std::nullopt;
        case ValueKind::Compound: {
            std::unordered_set<std::string_view> present;
            // Hostile schemas can be very wide: index lookups (never iterated, so order-free).
            std::unordered_map<std::string_view, const AttrDef*> by_name;
            const bool wide = def.fields.size() > 16;
            if (wide) {
                by_name.reserve(def.fields.size() * 2);
                for (const auto& d : def.fields) by_name.emplace(std::string_view(d.name), &d);
            }
            for (std::size_t i = 0; i < v.fields.size(); ++i) {
                const auto p = at(path, "fields", i);
                const AttrDef* fd = nullptr;
                if (wide) {
                    if (auto f = by_name.find(std::string_view(v.fields[i].name)); f != by_name.end()) fd = f->second;
                } else {
                    for (const auto& d : def.fields)
                        if (d.name == v.fields[i].name) { fd = &d; break; }
                }
                if (!fd) return fail(dot(p, "name"), "unknown compound field '" + v.fields[i].name + "'");
                present.insert(std::string_view(v.fields[i].name));
                if (auto e = conform(dot(p, "value"), v.fields[i].value, fd->kind, *fd, depth + 1)) return e;
            }
            for (const auto& d : def.fields)
                if (!d.has_default && !present.count(std::string_view(d.name)))
                    return fail(path, "missing compound field '" + d.name + "' (no default)");
            return std::nullopt;
        }
    }
    return fail(path, "unknown kind");
}

Res check_attr_def(const Path& path, const AttrDef& d, int depth) {
    if (depth > kMaxAttrDefDepth) return fail(path, "attribute schema nesting deeper than 16", ErrorCode::LimitExceeded);
    if (auto e = check_name(dot(path, "name"), d.name)) return e;
    if (!kind_ok(d.kind)) return fail(dot(path, "kind"), "unknown kind");
    if (!kind_ok(d.element_kind)) return fail(dot(path, "element_kind"), "unknown kind");
    const bool is_list = d.kind == ValueKind::List;
    if (is_list && d.element_kind == ValueKind::List)
        return fail(dot(path, "element_kind"), "list of list is not supported");
    if (!is_list && d.element_kind != ValueKind::Bool)
        return fail(dot(path, "element_kind"), "element_kind must be bool (unused) unless kind is list");
    const ValueKind eff = is_list ? d.element_kind : d.kind;

    if (eff == ValueKind::Enum) {
        if (d.enum_values.empty()) return fail(dot(path, "enum_values"), "enum needs at least one value");
        std::unordered_set<std::string_view> seen;
        for (std::size_t i = 0; i < d.enum_values.size(); ++i) {
            const auto p = at(path, "enum_values", i);
            if (auto e = check_name(p, d.enum_values[i])) return e;
            if (!seen.insert(std::string_view(d.enum_values[i])).second)
                return fail(p, "duplicate enum value '" + d.enum_values[i] + "'");
        }
    } else if (!d.enum_values.empty()) {
        return fail(dot(path, "enum_values"), "enum_values only allowed for enum attributes");
    }

    if (eff == ValueKind::Compound) {
        if (d.fields.empty()) return fail(dot(path, "fields"), "compound needs at least one field");
        if (auto e = check_unique_names(path, "fields", d.fields)) return e;
        for (std::size_t i = 0; i < d.fields.size(); ++i)
            if (auto e = check_attr_def(at(path, "fields", i), d.fields[i], depth + 1)) return e;
    } else if (!d.fields.empty()) {
        return fail(dot(path, "fields"), "fields only allowed for compound attributes");
    }

    const bool numeric = eff == ValueKind::Int || eff == ValueKind::Double;
    if (d.has_range) {
        if (!numeric) return fail(dot(path, "has_range"), "range only allowed for numeric attributes");
        if (!finite(d.min) || !finite(d.max) || d.min > d.max) return fail(dot(path, "min"), "invalid range");
    } else if (d.min != 0.0 || d.max != 0.0) {
        return fail(dot(path, "min"), "min/max set without has_range");
    }

    if (!d.derived.empty() && d.promoted) return fail(dot(path, "derived"), "attribute cannot be both promoted and derived");
    if (auto e = check_text(dot(path, "derived"), d.derived)) return e;
    if (auto e = check_text(dot(path, "units"), d.units)) return e;
    if (auto e = check_text(dot(path, "group"), d.group)) return e;
    if (auto e = check_text(dot(path, "description"), d.description)) return e;

    const auto dp = dot(path, "default_value");
    if (d.has_default) {
        if (auto e = check_value(dp, d.default_value, 0)) return e;
        if (auto e = conform(dp, d.default_value, d.kind, d, 0)) return e;
    } else if (!(d.default_value == Value{})) {
        return fail(dp, "default_value set without has_default");
    }
    return std::nullopt;
}

Res check_attr_defs(const Path& base, const std::vector<AttrDef>& defs) {
    if (auto e = check_unique_names(base, "attributes", defs)) return e;
    for (std::size_t i = 0; i < defs.size(); ++i)
        if (auto e = check_attr_def(at(base, "attributes", i), defs[i], 0)) return e;
    return std::nullopt;
}

// Instance assignments against a model's attribute interface.
Res check_assignment(const Path& path, const std::string& attr, const Value& v,
                     const std::vector<AttrDef>& defs, const char* what, const std::string& oname) {
    const AttrDef* d = nullptr;
    for (const auto& x : defs)
        if (x.name == attr) { d = &x; break; }
    if (!d) return fail(dot(path, "name"), "'" + attr + "' is not an attribute of " + std::string(what) + " '" + oname + "'");
    if (!d->derived.empty()) return fail(dot(path, "name"), "attribute '" + attr + "' is derived and read-only");
    if (!d->promoted) return fail(dot(path, "name"), "attribute '" + attr + "' is not promoted and cannot be overridden");
    return conform(dot(path, "value"), v, d->kind, *d, 0);
}

Res check_instance_attrs(const Path& base, const std::vector<NamedValue>& attrs,
                         const std::vector<AttrDef>& defs, const char* what, const std::string& oname) {
    if (auto e = check_named_values(base, "attrs", attrs)) return e;
    for (std::size_t i = 0; i < attrs.size(); ++i)
        if (auto e = check_assignment(at(base, "attrs", i), attrs[i].name, attrs[i].value, defs, what, oname)) return e;
    return std::nullopt;
}

// ---- entities ---------------------------------------------------------------------------------

bool is_source(ModuleKind k) {
    return k == ModuleKind::Receiver || k == ModuleKind::Processor || k == ModuleKind::Queue || k == ModuleKind::Generator;
}
bool is_sink(ModuleKind k) {
    return k == ModuleKind::Transmitter || k == ModuleKind::Processor || k == ModuleKind::Queue || k == ModuleKind::Sink;
}

Res check_node_model(const Path& p, const NodeModel& nm, const Index& proc_idx) {
    if (auto e = check_text(dot(p, "description"), nm.description)) return e;
    if (auto e = check_attr_defs(p, nm.attributes)) return e;
    if (auto e = check_unique_names(p, "modules", nm.modules)) return e;
    const Index mod_idx = build_index(nm.modules);
    for (std::size_t i = 0; i < nm.modules.size(); ++i) {
        const auto& m = nm.modules[i];
        const auto mp = at(p, "modules", i);
        if (static_cast<std::uint8_t>(m.kind) > static_cast<std::uint8_t>(ModuleKind::Other))
            return fail(dot(mp, "kind"), "unknown module kind");
        const bool needs = m.kind == ModuleKind::Processor;
        const bool allows = needs || m.kind == ModuleKind::Queue || m.kind == ModuleKind::Generator;
        if (needs && m.process_model.empty()) return fail(dot(mp, "process_model"), "processor module requires a process model");
        if (!allows && !m.process_model.empty()) return fail(dot(mp, "process_model"), "this module kind cannot have a process model");
        if (!m.process_model.empty() && !proc_idx.count(std::string_view(m.process_model)))
            return fail(dot(mp, "process_model"), "unknown process model '" + m.process_model + "'");
        if (auto e = check_named_values(mp, "attrs", m.attrs)) return e;
        // The same rule a node's and a subnet's coordinates are held to, and no more: finite.
        // Checked whether or not the module is placed, because the writer writes both
        // coordinates either way and a NaN in a file is a NaN whatever it is supposed to mean.
        if (!finite(m.x) || !finite(m.y)) return fail(mp, "coordinates must be finite");
    }
    if (auto e = check_unique_names(p, "connections", nm.connections)) return e;
    for (std::size_t i = 0; i < nm.connections.size(); ++i) {
        const auto& c = nm.connections[i];
        const auto cp = at(p, "connections", i);
        if (static_cast<std::uint8_t>(c.kind) > static_cast<std::uint8_t>(ConnKind::StatWire))
            return fail(dot(cp, "kind"), "unknown connection kind");
        auto s = mod_idx.find(std::string_view(c.src_module));
        auto d = mod_idx.find(std::string_view(c.dst_module));
        if (s == mod_idx.end()) return fail(dot(cp, "src_module"), "unknown module '" + c.src_module + "'");
        if (d == mod_idx.end()) return fail(dot(cp, "dst_module"), "unknown module '" + c.dst_module + "'");
        if (c.kind == ConnKind::Stream) {
            if (!c.src_stat.empty() || !c.dst_stat.empty()) return fail(cp, "stream must not name statistics");
            if (c.src_index < 0 || c.src_index > 65535) return fail(dot(cp, "src_index"), "index out of range 0..65535");
            if (c.dst_index < 0 || c.dst_index > 65535) return fail(dot(cp, "dst_index"), "index out of range 0..65535");
            if (!is_source(nm.modules[s->second].kind))
                return fail(dot(cp, "src_module"), "module '" + c.src_module + "' cannot be a stream source");
            if (!is_sink(nm.modules[d->second].kind))
                return fail(dot(cp, "dst_module"), "module '" + c.dst_module + "' cannot be a stream destination");
        } else {
            if (c.src_stat.empty()) return fail(dot(cp, "src_stat"), "statwire needs a source statistic");
            if (c.dst_stat.empty()) return fail(dot(cp, "dst_stat"), "statwire needs a destination statistic");
            if (auto e = check_name(dot(cp, "src_stat"), c.src_stat)) return e;
            if (auto e = check_name(dot(cp, "dst_stat"), c.dst_stat)) return e;
            if (c.src_index != 0 || c.dst_index != 0) return fail(cp, "statwire indices must be 0");
        }
    }
    return std::nullopt;
}

// One packet format's own rules, with `idx` resolving the formats its Packet fields carry.
// Factored out of `check_packet_formats` so that `validate_packet_format` runs this very code on
// a single definition: a second copy of the width rules in an editor would drift from these.
Res check_one_packet_format(const Path& p, const PacketFormat& pf, const Index& idx) {
    if (auto e = check_text(dot(p, "description"), pf.description)) return e;
    if (auto e = check_unique_names(p, "fields", pf.fields)) return e;
    for (std::size_t j = 0; j < pf.fields.size(); ++j) {
        const auto& f = pf.fields[j];
        const auto fp = at(p, "fields", j);
        if (static_cast<std::uint8_t>(f.type) > static_cast<std::uint8_t>(FieldType::Packet))
            return fail(dot(fp, "type"), "unknown field type");
        switch (f.type) {
            case FieldType::Integer:
                if (f.bits < 1 || f.bits > 64) return fail(dot(fp, "bits"), "integer field needs 1..64 bits");
                break;
            case FieldType::Float:
                if (f.bits != 32 && f.bits != 64) return fail(dot(fp, "bits"), "float field needs 32 or 64 bits");
                break;
            case FieldType::Bytes:
                if (f.bits % 8 != 0 || f.bits > (1u << 24)) return fail(dot(fp, "bits"), "bytes field needs a multiple of 8 bits (0 = variable)");
                break;
            case FieldType::Packet:
                if (f.bits != 0) return fail(dot(fp, "bits"), "packet field must have bits = 0");
                break;
        }
        if (f.type == FieldType::Packet) {
            if (!idx.count(std::string_view(f.format_ref))) return fail(dot(fp, "format_ref"), "unknown packet format '" + f.format_ref + "'");
            if (f.has_default) return fail(dot(fp, "default_value"), "packet field cannot have a default");
        } else if (!f.format_ref.empty()) {
            return fail(dot(fp, "format_ref"), "format_ref only allowed for packet fields");
        }
        const auto dp = dot(fp, "default_value");
        if (f.has_default) {
            if (auto e = check_value(dp, f.default_value, 0)) return e;
            const ValueKind want = f.type == FieldType::Integer ? ValueKind::Int
                                 : f.type == FieldType::Float   ? ValueKind::Double
                                                                : ValueKind::String;
            if (f.default_value.kind != want) return fail(dp, std::string("default must be ") + kind_name(want));
        } else if (!(f.default_value == Value{})) {
            return fail(dp, "default_value set without has_default");
        }
    }
    return std::nullopt;
}

// The index of a format that contains itself, directly or through the formats it carries, or
// nothing. Containment cycles (A contains A) would have infinite size. `root` limits the walk to
// one format and everything it reaches, which is what validating a single definition needs;
// `nullopt` walks every format, which is what validating a document needs.
//
// A `format_ref` that resolves to no format at all is SKIPPED rather than followed: the
// whole-model caller has already refused those, and the single-definition caller is walking a
// document that may hold a dangling reference of its own, which is a complaint about that
// format and not about the one being validated.
std::optional<std::size_t> find_format_cycle(const std::vector<PacketFormat>& formats,
                                             const Index& idx, std::optional<std::size_t> root) {
    std::vector<std::uint8_t> color(formats.size(), 0);  // 0 white 1 grey 2 black
    struct Frame { std::size_t node, next; };
    const std::size_t first = root.value_or(0);
    const std::size_t last = root.has_value() ? *root + 1 : formats.size();
    for (std::size_t start = first; start < last; ++start) {
        if (color[start]) continue;
        std::vector<Frame> st{{start, 0}};
        color[start] = 1;
        while (!st.empty()) {
            auto& fr = st.back();
            const auto& flds = formats[fr.node].fields;
            if (fr.next >= flds.size()) { color[fr.node] = 2; st.pop_back(); continue; }
            const auto& f = flds[fr.next++];
            if (f.type != FieldType::Packet) continue;
            const auto it = idx.find(std::string_view(f.format_ref));
            if (it == idx.end()) continue;
            const auto child = it->second;
            if (color[child] == 1) return child;
            if (color[child] == 0) { color[child] = 1; st.push_back({child, 0}); }
        }
    }
    return std::nullopt;
}

Res check_packet_formats(const Model& m) {
    if (auto e = check_unique_names(kRoot, "packet_formats", m.packet_formats)) return e;
    const Index idx = build_index(m.packet_formats);
    for (std::size_t i = 0; i < m.packet_formats.size(); ++i)
        if (auto e = check_one_packet_format(at(kRoot, "packet_formats", i), m.packet_formats[i], idx)) return e;
    if (auto c = find_format_cycle(m.packet_formats, idx, std::nullopt))
        return fail(dot(at(kRoot, "packet_formats", *c), "name"), "packet format '" + m.packet_formats[*c].name + "' contains itself");
    return std::nullopt;
}

// One process model's own rules, with `pf_idx` resolving the packet formats it names. Factored
// out of `validate` for `validate_process_model`, for the same reason as the packet format
// above: one copy of each rule, wherever it is asked.
Res check_process_model(const Path& p, const ProcessModel& pm, const Index& pf_idx) {
    if (auto e = check_text(dot(p, "description"), pm.description)) return e;
    if (auto e = check_attr_defs(p, pm.attributes)) return e;
    if (auto e = check_value(dot(p, "state_table"), pm.state_table, 0)) return e;
    if (auto e = check_named_values(p, "extensions", pm.extensions)) return e;
    std::unordered_set<std::string_view> seen;
    for (std::size_t j = 0; j < pm.packet_formats.size(); ++j) {
        const auto pp = at(p, "packet_formats", j);
        if (!pf_idx.count(std::string_view(pm.packet_formats[j]))) return fail(pp, "unknown packet format '" + pm.packet_formats[j] + "'");
        if (!seen.insert(std::string_view(pm.packet_formats[j])).second) return fail(pp, "duplicate packet format reference");
    }
    return std::nullopt;
}

}  // namespace

std::expected<void, Error> validate(const Model& m) {
    auto done = [](const Res& r) -> std::expected<void, Error> {
        if (r) return std::unexpected(*r);
        return {};
    };
    auto run = [&]() -> Res {
        if (m.format_major != kFormatMajor)
            return fail(top("format_major"), "unsupported format major version " + std::to_string(m.format_major),
                        ErrorCode::UnsupportedVersion);
        if (auto e = check_name(top("name"), m.name)) return e;
        if (auto e = check_text(top("description"), m.description)) return e;
        if (auto e = check_named_values(kRoot, "extensions", m.extensions)) return e;

        // Process models and packet formats first (referenced by node models).
        if (auto e = check_unique_names(kRoot, "process_models", m.process_models)) return e;
        if (auto e = check_packet_formats(m)) return e;
        const Index pf_idx = build_index(m.packet_formats);
        for (std::size_t i = 0; i < m.process_models.size(); ++i)
            if (auto e = check_process_model(at(kRoot, "process_models", i), m.process_models[i], pf_idx)) return e;
        const Index proc_idx = build_index(m.process_models);

        if (auto e = check_unique_names(kRoot, "node_models", m.node_models)) return e;
        for (std::size_t i = 0; i < m.node_models.size(); ++i)
            if (auto e = check_node_model(at(kRoot, "node_models", i), m.node_models[i], proc_idx)) return e;
        const Index nm_idx = build_index(m.node_models);

        if (auto e = check_unique_names(kRoot, "link_models", m.link_models)) return e;
        for (std::size_t i = 0; i < m.link_models.size(); ++i) {
            const auto& l = m.link_models[i];
            const auto p = at(kRoot, "link_models", i);
            if (static_cast<std::uint8_t>(l.kind) > static_cast<std::uint8_t>(LinkKind::Radio)) return fail(dot(p, "kind"), "unknown link kind");
            if (static_cast<std::uint8_t>(l.error_kind) > static_cast<std::uint8_t>(ErrorKind::PacketErrorRate)) return fail(dot(p, "error_kind"), "unknown error kind");
            if (!finite(l.rate_bps) || l.rate_bps <= 0.0) return fail(dot(p, "rate_bps"), "rate must be finite and > 0");
            if (l.delay.ps() < 0) return fail(dot(p, "delay_ps"), "delay must be >= 0");
            if (!finite(l.error_rate) || l.error_rate < 0.0 || l.error_rate > 1.0) return fail(dot(p, "error_rate"), "error rate must be in [0,1]");
            if (l.error_kind == ErrorKind::None && l.error_rate != 0.0) return fail(dot(p, "error_rate"), "error rate set but error kind is none");
            if (auto e = check_attr_defs(p, l.attributes)) return e;
        }
        const Index lm_idx = build_index(m.link_models);

        // Network.
        if (auto e = check_unique_names(kRoot, "subnets", m.subnets)) return e;
        const Index sn_idx = build_index(m.subnets);
        for (std::size_t i = 0; i < m.subnets.size(); ++i) {
            const auto& s = m.subnets[i];
            const auto p = at(kRoot, "subnets", i);
            if (!finite(s.x) || !finite(s.y)) return fail(p, "coordinates must be finite");
            if (!s.parent.empty()) {
                if (auto e = check_name(dot(p, "parent"), s.parent)) return e;
                if (!sn_idx.count(std::string_view(s.parent))) return fail(dot(p, "parent"), "unknown subnet '" + s.parent + "'");
            }
        }
        {
            // Parent-chain cycles, linear time: 0 unvisited, 1 on the current walk, 2 known acyclic.
            std::vector<std::uint8_t> state(m.subnets.size(), 0);
            std::vector<std::size_t> walk;
            for (std::size_t i = 0; i < m.subnets.size(); ++i) {
                walk.clear();
                std::size_t cur = i;
                while (state[cur] == 0) {
                    state[cur] = 1;
                    walk.push_back(cur);
                    if (m.subnets[cur].parent.empty()) break;
                    cur = sn_idx.at(std::string_view(m.subnets[cur].parent));
                }
                if (state[cur] == 1 && !m.subnets[walk.back()].parent.empty())
                    return fail(dot(at(kRoot, "subnets", i), "parent"), "subnet parent chain is cyclic");
                for (auto w : walk) state[w] = 2;
            }
        }

        if (auto e = check_unique_names(kRoot, "nodes", m.nodes)) return e;
        const Index node_idx = build_index(m.nodes);
        for (std::size_t i = 0; i < m.nodes.size(); ++i) {
            const auto& n = m.nodes[i];
            const auto p = at(kRoot, "nodes", i);
            if (!finite(n.x) || !finite(n.y)) return fail(p, "coordinates must be finite");
            if (!n.subnet.empty() && !sn_idx.count(std::string_view(n.subnet)))
                return fail(dot(p, "subnet"), "unknown subnet '" + n.subnet + "'");
            auto it = nm_idx.find(std::string_view(n.node_model));
            if (it == nm_idx.end()) return fail(dot(p, "node_model"), "unknown node model '" + n.node_model + "'");
            if (auto e = check_instance_attrs(p, n.attrs, m.node_models[it->second].attributes, "node model", n.node_model)) return e;
        }

        if (auto e = check_unique_names(kRoot, "links", m.links)) return e;
        const Index link_idx = build_index(m.links);
        for (std::size_t i = 0; i < m.links.size(); ++i) {
            const auto& l = m.links[i];
            const auto p = at(kRoot, "links", i);
            auto lm = lm_idx.find(std::string_view(l.link_model));
            if (lm == lm_idx.end()) return fail(dot(p, "link_model"), "unknown link model '" + l.link_model + "'");
            auto a = node_idx.find(std::string_view(l.a));
            auto b = node_idx.find(std::string_view(l.b));
            if (a == node_idx.end()) return fail(dot(p, "a"), "unknown node '" + l.a + "'");
            if (b == node_idx.end()) return fail(dot(p, "b"), "unknown node '" + l.b + "'");
            if (a->second == b->second) return fail(p, "link endpoints must differ");
            auto check_port = [&](const char* field, const std::string& module, std::size_t node) -> Res {
                if (module.empty()) return std::nullopt;
                const auto& nm = m.node_models[nm_idx.at(std::string_view(m.nodes[node].node_model))];
                for (const auto& mo : nm.modules)
                    if (mo.name == module) {
                        if (mo.kind != ModuleKind::Transmitter && mo.kind != ModuleKind::Receiver)
                            return fail(dot(p, field), "module '" + module + "' is not a transmitter or receiver");
                        return std::nullopt;
                    }
                return fail(dot(p, field), "node model '" + nm.name + "' has no module '" + module + "'");
            };
            if (auto e = check_port("a_module", l.a_module, a->second)) return e;
            if (auto e = check_port("b_module", l.b_module, b->second)) return e;
            if (auto e = check_instance_attrs(p, l.attrs, m.link_models[lm->second].attributes, "link model", l.link_model)) return e;
        }

        // Scenarios.
        if (auto e = check_unique_names(kRoot, "scenarios", m.scenarios)) return e;
        for (std::size_t i = 0; i < m.scenarios.size(); ++i) {
            const auto& s = m.scenarios[i];
            const auto p = at(kRoot, "scenarios", i);
            if (auto e = check_text(dot(p, "description"), s.description)) return e;
            if (s.duration.ps() <= 0) return fail(dot(p, "duration_ps"), "duration must be > 0");
            std::unordered_set<std::string> seen;
            for (std::size_t j = 0; j < s.overrides.size(); ++j) {
                const auto& o = s.overrides[j];
                const auto op = at(p, "overrides", j);
                if (static_cast<std::uint8_t>(o.target_kind) > static_cast<std::uint8_t>(TargetKind::Global))
                    return fail(dot(op, "target_kind"), "unknown target kind");
                if (auto e = check_name(dot(op, "attr"), o.attr)) return e;
                if (auto e = check_value(dot(op, "value"), o.value, 0)) return e;
                std::string key(1, static_cast<char>('0' + static_cast<int>(o.target_kind)));
                key += o.target; key += '\0'; key += o.attr;
                if (!seen.insert(key).second) return fail(op, "duplicate override of the same target attribute");
                // Adapter so check_assignment reports under overrides[j].attr / .value
                auto fixup = [&](const Res& r) -> Res {
                    if (!r) return r;
                    Error e = *r;
                    const auto from = dot(op, "name").str();
                    if (e.path == from) e.path = dot(op, "attr").str();
                    return e;
                };
                if (o.target_kind == TargetKind::Node) {
                    auto n = node_idx.find(std::string_view(o.target));
                    if (n == node_idx.end()) return fail(dot(op, "target"), "unknown node '" + o.target + "'");
                    const auto& nm = m.node_models[nm_idx.at(std::string_view(m.nodes[n->second].node_model))];
                    if (auto e = fixup(check_assignment(op, o.attr, o.value, nm.attributes, "node model", nm.name))) return e;
                } else if (o.target_kind == TargetKind::Link) {
                    auto l = link_idx.find(std::string_view(o.target));
                    if (l == link_idx.end()) return fail(dot(op, "target"), "unknown link '" + o.target + "'");
                    const auto& lm = m.link_models[lm_idx.at(std::string_view(m.links[l->second].link_model))];
                    if (auto e = fixup(check_assignment(op, o.attr, o.value, lm.attributes, "link model", lm.name))) return e;
                } else if (!o.target.empty()) {
                    return fail(dot(op, "target"), "global override must have an empty target");
                }
            }
            std::unordered_set<std::string> seen_stat;
            for (std::size_t j = 0; j < s.statistics.size(); ++j) {
                const auto& st = s.statistics[j];
                const auto sp = at(p, "statistics", j);
                if (auto e = check_name(dot(sp, "scope"), st.scope)) return e;
                if (auto e = check_name(dot(sp, "name"), st.name)) return e;
                if (static_cast<std::uint8_t>(st.mode) > static_cast<std::uint8_t>(StatMode::Disabled))
                    return fail(dot(sp, "mode"), "unknown statistic mode");
                if (!seen_stat.insert(st.scope + '\0' + st.name).second) return fail(sp, "duplicate statistic selection");
            }
        }
        return std::nullopt;
    };
    return done(run());
}

// ---- one definition at a time ----------------------------------------------------------------
// Each of these runs the SAME functions `validate` runs over a whole document, against a context
// that supplies the definitions a reference may resolve to. Paths are relative to the definition
// ("fields[2].bits", "modules[0].process_model"), because the caller is an editor holding one
// definition and not a document with the definition at a known position in a list.

namespace {
std::expected<void, Error> one(const Res& r) {
    if (r) return std::unexpected(*r);
    return {};
}
}  // namespace

std::expected<void, Error> validate_process_model(const ProcessModel& pm, const Model& context) {
    if (auto e = check_name(top("name"), pm.name)) return one(e);
    return one(check_process_model(kRoot, pm, build_index(context.packet_formats)));
}

std::expected<void, Error> validate_node_model(const NodeModel& nm, const Model& context) {
    if (auto e = check_name(top("name"), nm.name)) return one(e);
    return one(check_node_model(kRoot, nm, build_index(context.process_models)));
}

std::expected<void, Error> validate_packet_format(const PacketFormat& pf, const Model& context) {
    if (auto e = check_name(top("name"), pf.name)) return one(e);
    // The format has to be IN a format list for its carried references to resolve and for the
    // cycle walk to have a root: the one it is about to join, or the one it is already in with
    // this definition in place of the old one. Both are this list.
    std::vector<PacketFormat> formats;
    formats.reserve(context.packet_formats.size() + 1);
    std::size_t root = context.packet_formats.size();
    for (const PacketFormat& other : context.packet_formats) {
        if (other.name == pf.name) root = formats.size();
        formats.push_back(other.name == pf.name ? pf : other);
    }
    if (root == context.packet_formats.size()) formats.push_back(pf);
    const Index idx = build_index(formats);
    if (auto e = check_one_packet_format(kRoot, formats[root], idx)) return one(e);
    if (auto c = find_format_cycle(formats, idx, root))
        return one(fail(top("name"), "packet format '" + formats[*c].name + "' contains itself"));
    return {};
}

}  // namespace netlab::model
