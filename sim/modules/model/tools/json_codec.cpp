#include "json_codec.hpp"

#include <array>
#include <cstdint>
#include <limits>

#include <nlohmann/json.hpp>

namespace netlab::model::json {
namespace {

using J = nlohmann::ordered_json;

// ---- enum tables -------------------------------------------------------------------------------
constexpr std::array<const char*, 7> kValueKinds{"bool", "int", "double", "string", "enum", "list", "compound"};
constexpr std::array<const char*, 7> kModuleKinds{"processor", "queue", "transmitter", "receiver", "generator", "sink", "other"};
constexpr std::array<const char*, 2> kConnKinds{"stream", "statwire"};
constexpr std::array<const char*, 3> kLinkKinds{"point_to_point", "bus", "radio"};
constexpr std::array<const char*, 3> kErrorKinds{"none", "ber", "per"};
constexpr std::array<const char*, 4> kFieldTypes{"integer", "float", "bytes", "packet"};
constexpr std::array<const char*, 3> kTargetKinds{"node", "link", "global"};
constexpr std::array<const char*, 4> kStatModes{"normal", "sampled", "bucketed", "disabled"};

template <class E, std::size_t N>
const char* to_name(E e, const std::array<const char*, N>& t) {
    const auto i = static_cast<std::size_t>(e);
    return i < N ? t[i] : "invalid";
}

// ---- model -> json -----------------------------------------------------------------------------
J value_j(const Value& v);

J named_j(const std::vector<NamedValue>& in) {
    J a = J::array();
    for (const auto& n : in) a.push_back(J{{"name", n.name}, {"value", value_j(n.value)}});
    return a;
}

J value_j(const Value& v) {
    J o;
    o["t"] = to_name(v.kind, kValueKinds);
    switch (v.kind) {
        case ValueKind::Bool: o["v"] = v.b; break;
        case ValueKind::Int: o["v"] = v.i; break;
        case ValueKind::Double: o["v"] = v.d; break;
        case ValueKind::String:
        case ValueKind::Enum: o["v"] = v.s; break;
        case ValueKind::List: {
            J a = J::array();
            for (const auto& i : v.items) a.push_back(value_j(i));
            o["v"] = std::move(a);
            break;
        }
        case ValueKind::Compound: o["v"] = named_j(v.fields); break;
    }
    return o;
}

J attr_def_j(const AttrDef& d) {
    J o;
    o["name"] = d.name;
    o["kind"] = to_name(d.kind, kValueKinds);
    o["element_kind"] = to_name(d.element_kind, kValueKinds);
    o["default"] = d.has_default ? value_j(d.default_value) : J(nullptr);
    o["enum_values"] = d.enum_values;
    J f = J::array();
    for (const auto& x : d.fields) f.push_back(attr_def_j(x));
    o["fields"] = std::move(f);
    o["promoted"] = d.promoted;
    o["derived"] = d.derived;
    o["units"] = d.units;
    o["group"] = d.group;
    o["description"] = d.description;
    o["has_range"] = d.has_range;
    o["min"] = d.min;
    o["max"] = d.max;
    return o;
}

J attr_defs_j(const std::vector<AttrDef>& in) {
    J a = J::array();
    for (const auto& d : in) a.push_back(attr_def_j(d));
    return a;
}

// ---- json -> model -----------------------------------------------------------------------------
struct JErr {
    std::string path;
    std::string msg;
};

std::string sub(const std::string& p, const std::string& k) { return p.empty() ? k : p + "." + k; }
std::string idx(const std::string& p, std::size_t i) { return p + "[" + std::to_string(i) + "]"; }

const J& as_obj(const J& j, const std::string& p, std::initializer_list<const char*> keys) {
    if (!j.is_object()) throw JErr{p, "expected object"};
    for (auto it = j.begin(); it != j.end(); ++it) {
        bool ok = false;
        for (const char* k : keys)
            if (it.key() == k) { ok = true; break; }
        if (!ok) throw JErr{sub(p, it.key()), "unknown key"};
    }
    return j;
}

const J* find(const J& j, const char* k) {
    auto it = j.find(k);
    return it == j.end() ? nullptr : &*it;
}

std::string get_str(const J& j, const char* k, const std::string& p, std::string def = {}) {
    const J* v = find(j, k);
    if (!v) return def;
    if (!v->is_string()) throw JErr{sub(p, k), "expected string"};
    return v->get<std::string>();
}
bool get_bool(const J& j, const char* k, const std::string& p, bool def) {
    const J* v = find(j, k);
    if (!v) return def;
    if (!v->is_boolean()) throw JErr{sub(p, k), "expected boolean"};
    return v->get<bool>();
}
double get_dbl(const J& j, const char* k, const std::string& p, double def = 0.0) {
    const J* v = find(j, k);
    if (!v) return def;
    if (!v->is_number()) throw JErr{sub(p, k), "expected number"};
    return v->get<double>();
}
std::int64_t get_i64(const J& j, const char* k, const std::string& p, std::int64_t def = 0) {
    const J* v = find(j, k);
    if (!v) return def;
    if (v->is_number_unsigned()) {
        if (v->get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            throw JErr{sub(p, k), "integer out of int64 range"};
        return static_cast<std::int64_t>(v->get<std::uint64_t>());
    }
    if (!v->is_number_integer()) throw JErr{sub(p, k), "expected integer"};
    return v->get<std::int64_t>();
}
std::uint64_t get_u64(const J& j, const char* k, const std::string& p) {
    const J* v = find(j, k);
    if (!v) return 0;
    if (!v->is_number_unsigned() && !(v->is_number_integer() && v->get<std::int64_t>() >= 0))
        throw JErr{sub(p, k), "expected non-negative integer"};
    return v->get<std::uint64_t>();
}
std::int32_t get_i32(const J& j, const char* k, const std::string& p) {
    const auto v = get_i64(j, k, p);
    if (v < std::numeric_limits<std::int32_t>::min() || v > std::numeric_limits<std::int32_t>::max())
        throw JErr{sub(p, k), "integer out of int32 range"};
    return static_cast<std::int32_t>(v);
}
std::uint32_t get_u32(const J& j, const char* k, const std::string& p) {
    const auto v = get_i64(j, k, p);
    if (v < 0 || v > std::numeric_limits<std::uint32_t>::max()) throw JErr{sub(p, k), "integer out of uint32 range"};
    return static_cast<std::uint32_t>(v);
}
const J& get_arr(const J& j, const char* k, const std::string& p, const J& empty) {
    const J* v = find(j, k);
    if (!v) return empty;
    if (!v->is_array()) throw JErr{sub(p, k), "expected array"};
    return *v;
}

template <class E, std::size_t N>
E get_enum(const J& j, const char* k, const std::string& p, const std::array<const char*, N>& t, E def) {
    const J* v = find(j, k);
    if (!v) return def;
    if (!v->is_string()) throw JErr{sub(p, k), "expected string"};
    const auto s = v->get<std::string>();
    for (std::size_t i = 0; i < N; ++i)
        if (s == t[i]) return static_cast<E>(i);
    throw JErr{sub(p, k), "unknown value '" + s + "'"};
}

Value parse_value(const J& j, const std::string& p, int depth);

std::vector<NamedValue> parse_named(const J& arr, const std::string& p, int depth) {
    std::vector<NamedValue> out;
    for (std::size_t i = 0; i < arr.size(); ++i) {
        const auto ip = idx(p, i);
        const J& o = as_obj(arr[i], ip, {"name", "value"});
        NamedValue n;
        n.name = get_str(o, "name", ip);
        const J* v = find(o, "value");
        if (!v) throw JErr{sub(ip, "value"), "missing"};
        n.value = parse_value(*v, sub(ip, "value"), depth + 1);
        out.push_back(std::move(n));
    }
    return out;
}

Value parse_value(const J& j, const std::string& p, int depth) {
    if (depth > kMaxValueDepth) throw JErr{p, "value nesting deeper than 32"};
    const J& o = as_obj(j, p, {"t", "v"});
    const J* t = find(o, "t");
    if (!t) throw JErr{sub(p, "t"), "missing"};
    Value r;
    r.kind = get_enum(o, "t", p, kValueKinds, ValueKind::Int);
    const J* v = find(o, "v");
    const J empty = J::array();
    switch (r.kind) {
        case ValueKind::Bool: r.b = get_bool(o, "v", p, false); break;
        case ValueKind::Int: r.i = get_i64(o, "v", p); break;
        case ValueKind::Double: r.d = get_dbl(o, "v", p); break;
        case ValueKind::String:
        case ValueKind::Enum: r.s = get_str(o, "v", p); break;
        case ValueKind::List: {
            const J& a = get_arr(o, "v", p, empty);
            for (std::size_t i = 0; i < a.size(); ++i) r.items.push_back(parse_value(a[i], idx(sub(p, "v"), i), depth + 1));
            break;
        }
        case ValueKind::Compound: r.fields = parse_named(get_arr(o, "v", p, empty), sub(p, "v"), depth); break;
    }
    (void)v;
    return r;
}

AttrDef parse_attr_def(const J& j, const std::string& p, int depth) {
    if (depth > kMaxAttrDefDepth) throw JErr{p, "attribute schema nesting deeper than 16"};
    const J& o = as_obj(j, p, {"name", "kind", "element_kind", "default", "enum_values", "fields", "promoted", "derived",
                               "units", "group", "description", "has_range", "min", "max"});
    const J empty = J::array();
    AttrDef d;
    d.name = get_str(o, "name", p);
    d.kind = get_enum(o, "kind", p, kValueKinds, ValueKind::Int);
    d.element_kind = get_enum(o, "element_kind", p, kValueKinds, ValueKind::Bool);
    if (const J* df = find(o, "default"); df && !df->is_null()) {
        d.has_default = true;
        d.default_value = parse_value(*df, sub(p, "default"), 0);
    }
    const J& ev = get_arr(o, "enum_values", p, empty);
    for (std::size_t i = 0; i < ev.size(); ++i) {
        if (!ev[i].is_string()) throw JErr{idx(sub(p, "enum_values"), i), "expected string"};
        d.enum_values.push_back(ev[i].get<std::string>());
    }
    const J& fl = get_arr(o, "fields", p, empty);
    for (std::size_t i = 0; i < fl.size(); ++i) d.fields.push_back(parse_attr_def(fl[i], idx(sub(p, "fields"), i), depth + 1));
    d.promoted = get_bool(o, "promoted", p, false);
    d.derived = get_str(o, "derived", p);
    d.units = get_str(o, "units", p);
    d.group = get_str(o, "group", p);
    d.description = get_str(o, "description", p);
    d.has_range = get_bool(o, "has_range", p, false);
    d.min = get_dbl(o, "min", p);
    d.max = get_dbl(o, "max", p);
    return d;
}

std::vector<AttrDef> parse_attr_defs(const J& o, const char* key, const std::string& p) {
    const J empty = J::array();
    const J& a = get_arr(o, key, p, empty);
    std::vector<AttrDef> out;
    for (std::size_t i = 0; i < a.size(); ++i) out.push_back(parse_attr_def(a[i], idx(sub(p, key), i), 0));
    return out;
}

}  // namespace

std::string to_json(const Model& m, int indent) {
    J r;
    r["format_major"] = m.format_major;
    r["format_minor"] = m.format_minor;
    r["name"] = m.name;
    r["description"] = m.description;

    J nms = J::array();
    for (const auto& n : m.node_models) {
        J o;
        o["name"] = n.name;
        o["description"] = n.description;
        o["attributes"] = attr_defs_j(n.attributes);
        J mods = J::array();
        for (const auto& x : n.modules)
            mods.push_back(J{{"name", x.name}, {"kind", to_name(x.kind, kModuleKinds)}, {"process_model", x.process_model}, {"attrs", named_j(x.attrs)},
                             {"x", x.x}, {"y", x.y}, {"has_position", x.has_position}});
        o["modules"] = std::move(mods);
        J cons = J::array();
        for (const auto& c : n.connections)
            cons.push_back(J{{"name", c.name}, {"kind", to_name(c.kind, kConnKinds)}, {"src_module", c.src_module}, {"src_index", c.src_index},
                             {"dst_module", c.dst_module}, {"dst_index", c.dst_index}, {"src_stat", c.src_stat}, {"dst_stat", c.dst_stat}});
        o["connections"] = std::move(cons);
        nms.push_back(std::move(o));
    }
    r["node_models"] = std::move(nms);

    J pms = J::array();
    for (const auto& p : m.process_models)
        pms.push_back(J{{"name", p.name}, {"description", p.description}, {"attributes", attr_defs_j(p.attributes)},
                        {"state_table", value_j(p.state_table)}, {"packet_formats", p.packet_formats}, {"extensions", named_j(p.extensions)}});
    r["process_models"] = std::move(pms);

    J lms = J::array();
    for (const auto& l : m.link_models)
        lms.push_back(J{{"name", l.name}, {"kind", to_name(l.kind, kLinkKinds)}, {"rate_bps", l.rate_bps}, {"delay_ps", l.delay.ps()},
                        {"error_kind", to_name(l.error_kind, kErrorKinds)}, {"error_rate", l.error_rate}, {"attributes", attr_defs_j(l.attributes)}});
    r["link_models"] = std::move(lms);

    J pfs = J::array();
    for (const auto& p : m.packet_formats) {
        J fl = J::array();
        for (const auto& f : p.fields)
            fl.push_back(J{{"name", f.name}, {"type", to_name(f.type, kFieldTypes)}, {"bits", f.bits},
                           {"default", f.has_default ? value_j(f.default_value) : J(nullptr)}, {"format_ref", f.format_ref}});
        pfs.push_back(J{{"name", p.name}, {"description", p.description}, {"fields", std::move(fl)}});
    }
    r["packet_formats"] = std::move(pfs);

    J sn = J::array();
    for (const auto& s : m.subnets) sn.push_back(J{{"name", s.name}, {"parent", s.parent}, {"x", s.x}, {"y", s.y}});
    r["subnets"] = std::move(sn);

    J nodes = J::array();
    for (const auto& n : m.nodes)
        nodes.push_back(J{{"name", n.name}, {"subnet", n.subnet}, {"node_model", n.node_model}, {"x", n.x}, {"y", n.y}, {"attrs", named_j(n.attrs)}});
    r["nodes"] = std::move(nodes);

    J links = J::array();
    for (const auto& l : m.links)
        links.push_back(J{{"name", l.name}, {"link_model", l.link_model}, {"a", l.a}, {"b", l.b}, {"a_module", l.a_module},
                          {"b_module", l.b_module}, {"attrs", named_j(l.attrs)}});
    r["links"] = std::move(links);

    J scs = J::array();
    for (const auto& s : m.scenarios) {
        J ov = J::array();
        for (const auto& o : s.overrides)
            ov.push_back(J{{"target_kind", to_name(o.target_kind, kTargetKinds)}, {"target", o.target}, {"attr", o.attr}, {"value", value_j(o.value)}});
        J st = J::array();
        for (const auto& x : s.statistics)
            st.push_back(J{{"scope", x.scope}, {"name", x.name}, {"mode", to_name(x.mode, kStatModes)}, {"enabled", x.enabled}});
        scs.push_back(J{{"name", s.name}, {"description", s.description}, {"seed", s.seed}, {"duration_ps", s.duration.ps()},
                        {"overrides", std::move(ov)}, {"statistics", std::move(st)}});
    }
    r["scenarios"] = std::move(scs);
    r["extensions"] = named_j(m.extensions);
    return r.dump(indent);
}

std::expected<Model, Error> from_json(std::string_view text) {
    J root;
    try {
        root = J::parse(text.begin(), text.end());
    } catch (const std::exception& e) {
        return std::unexpected(Error{ErrorCode::Malformed, "", std::string("JSON parse error: ") + e.what()});
    }
    try {
        const std::string p;
        const J& o = as_obj(root, p, {"format_major", "format_minor", "name", "description", "node_models", "process_models", "link_models",
                                      "packet_formats", "subnets", "nodes", "links", "scenarios", "extensions"});
        const J empty = J::array();
        Model m;
        const auto major = find(o, "format_major") ? get_u32(o, "format_major", p) : std::uint32_t{kFormatMajor};
        const auto minor = get_u32(o, "format_minor", p);
        if (major > 0xFFFFu) throw JErr{"format_major", "out of range"};
        if (minor > 0xFFFFu) throw JErr{"format_minor", "out of range"};
        m.format_major = static_cast<std::uint16_t>(major);
        m.format_minor = static_cast<std::uint16_t>(minor);
        m.name = get_str(o, "name", p);
        m.description = get_str(o, "description", p);

        const J& nms = get_arr(o, "node_models", p, empty);
        for (std::size_t i = 0; i < nms.size(); ++i) {
            const auto ip = idx("node_models", i);
            const J& n = as_obj(nms[i], ip, {"name", "description", "attributes", "modules", "connections"});
            NodeModel nm;
            nm.name = get_str(n, "name", ip);
            nm.description = get_str(n, "description", ip);
            nm.attributes = parse_attr_defs(n, "attributes", ip);
            const J& mods = get_arr(n, "modules", ip, empty);
            for (std::size_t k = 0; k < mods.size(); ++k) {
                const auto mp = idx(sub(ip, "modules"), k);
                const J& x = as_obj(mods[k], mp, {"name", "kind", "process_model", "attrs", "x", "y", "has_position"});
                Module mo;
                mo.name = get_str(x, "name", mp);
                mo.kind = get_enum(x, "kind", mp, kModuleKinds, ModuleKind::Processor);
                mo.process_model = get_str(x, "process_model", mp);
                mo.attrs = parse_named(get_arr(x, "attrs", mp, empty), sub(mp, "attrs"), 0);
                mo.x = get_dbl(x, "x", mp);
                mo.y = get_dbl(x, "y", mp);
                mo.has_position = get_bool(x, "has_position", mp, false);
                // The loader's rule, in the other door: the version and the fields agree, or the
                // document is refused. A hand-written JSON is exactly where they can disagree.
                if (mo.has_position && m.format_minor < kModulePositionMinor)
                    throw JErr{sub(mp, "has_position"),
                               "a module carries a position in a document that declares format "
                               "minor " + std::to_string(m.format_minor) +
                               ", which predates module positions"};
                nm.modules.push_back(std::move(mo));
            }
            const J& cons = get_arr(n, "connections", ip, empty);
            for (std::size_t k = 0; k < cons.size(); ++k) {
                const auto cp = idx(sub(ip, "connections"), k);
                const J& x = as_obj(cons[k], cp, {"name", "kind", "src_module", "src_index", "dst_module", "dst_index", "src_stat", "dst_stat"});
                Connection c;
                c.name = get_str(x, "name", cp);
                c.kind = get_enum(x, "kind", cp, kConnKinds, ConnKind::Stream);
                c.src_module = get_str(x, "src_module", cp);
                c.src_index = get_i32(x, "src_index", cp);
                c.dst_module = get_str(x, "dst_module", cp);
                c.dst_index = get_i32(x, "dst_index", cp);
                c.src_stat = get_str(x, "src_stat", cp);
                c.dst_stat = get_str(x, "dst_stat", cp);
                nm.connections.push_back(std::move(c));
            }
            m.node_models.push_back(std::move(nm));
        }

        const J& pms = get_arr(o, "process_models", p, empty);
        for (std::size_t i = 0; i < pms.size(); ++i) {
            const auto ip = idx("process_models", i);
            const J& n = as_obj(pms[i], ip, {"name", "description", "attributes", "state_table", "packet_formats", "extensions"});
            ProcessModel pm;
            pm.name = get_str(n, "name", ip);
            pm.description = get_str(n, "description", ip);
            pm.attributes = parse_attr_defs(n, "attributes", ip);
            if (const J* st = find(n, "state_table")) pm.state_table = parse_value(*st, sub(ip, "state_table"), 0);
            const J& pf = get_arr(n, "packet_formats", ip, empty);
            for (std::size_t k = 0; k < pf.size(); ++k) {
                if (!pf[k].is_string()) throw JErr{idx(sub(ip, "packet_formats"), k), "expected string"};
                pm.packet_formats.push_back(pf[k].get<std::string>());
            }
            pm.extensions = parse_named(get_arr(n, "extensions", ip, empty), sub(ip, "extensions"), 0);
            m.process_models.push_back(std::move(pm));
        }

        const J& lms = get_arr(o, "link_models", p, empty);
        for (std::size_t i = 0; i < lms.size(); ++i) {
            const auto ip = idx("link_models", i);
            const J& n = as_obj(lms[i], ip, {"name", "kind", "rate_bps", "delay_ps", "error_kind", "error_rate", "attributes"});
            LinkModel l;
            l.name = get_str(n, "name", ip);
            l.kind = get_enum(n, "kind", ip, kLinkKinds, LinkKind::PointToPoint);
            l.rate_bps = get_dbl(n, "rate_bps", ip);
            l.delay = SimTime::from_ps(get_i64(n, "delay_ps", ip));
            l.error_kind = get_enum(n, "error_kind", ip, kErrorKinds, ErrorKind::None);
            l.error_rate = get_dbl(n, "error_rate", ip);
            l.attributes = parse_attr_defs(n, "attributes", ip);
            m.link_models.push_back(std::move(l));
        }

        const J& pfs = get_arr(o, "packet_formats", p, empty);
        for (std::size_t i = 0; i < pfs.size(); ++i) {
            const auto ip = idx("packet_formats", i);
            const J& n = as_obj(pfs[i], ip, {"name", "description", "fields"});
            PacketFormat pf;
            pf.name = get_str(n, "name", ip);
            pf.description = get_str(n, "description", ip);
            const J& fl = get_arr(n, "fields", ip, empty);
            for (std::size_t k = 0; k < fl.size(); ++k) {
                const auto fp = idx(sub(ip, "fields"), k);
                const J& x = as_obj(fl[k], fp, {"name", "type", "bits", "default", "format_ref"});
                PacketField f;
                f.name = get_str(x, "name", fp);
                f.type = get_enum(x, "type", fp, kFieldTypes, FieldType::Integer);
                f.bits = get_u32(x, "bits", fp);
                if (const J* d = find(x, "default"); d && !d->is_null()) {
                    f.has_default = true;
                    f.default_value = parse_value(*d, sub(fp, "default"), 0);
                }
                f.format_ref = get_str(x, "format_ref", fp);
                pf.fields.push_back(std::move(f));
            }
            m.packet_formats.push_back(std::move(pf));
        }

        const J& sns = get_arr(o, "subnets", p, empty);
        for (std::size_t i = 0; i < sns.size(); ++i) {
            const auto ip = idx("subnets", i);
            const J& n = as_obj(sns[i], ip, {"name", "parent", "x", "y"});
            m.subnets.push_back(Subnet{get_str(n, "name", ip), get_str(n, "parent", ip), get_dbl(n, "x", ip), get_dbl(n, "y", ip)});
        }

        const J& nds = get_arr(o, "nodes", p, empty);
        for (std::size_t i = 0; i < nds.size(); ++i) {
            const auto ip = idx("nodes", i);
            const J& n = as_obj(nds[i], ip, {"name", "subnet", "node_model", "x", "y", "attrs"});
            Node nd;
            nd.name = get_str(n, "name", ip);
            nd.subnet = get_str(n, "subnet", ip);
            nd.node_model = get_str(n, "node_model", ip);
            nd.x = get_dbl(n, "x", ip);
            nd.y = get_dbl(n, "y", ip);
            nd.attrs = parse_named(get_arr(n, "attrs", ip, empty), sub(ip, "attrs"), 0);
            m.nodes.push_back(std::move(nd));
        }

        const J& lks = get_arr(o, "links", p, empty);
        for (std::size_t i = 0; i < lks.size(); ++i) {
            const auto ip = idx("links", i);
            const J& n = as_obj(lks[i], ip, {"name", "link_model", "a", "b", "a_module", "b_module", "attrs"});
            Link l;
            l.name = get_str(n, "name", ip);
            l.link_model = get_str(n, "link_model", ip);
            l.a = get_str(n, "a", ip);
            l.b = get_str(n, "b", ip);
            l.a_module = get_str(n, "a_module", ip);
            l.b_module = get_str(n, "b_module", ip);
            l.attrs = parse_named(get_arr(n, "attrs", ip, empty), sub(ip, "attrs"), 0);
            m.links.push_back(std::move(l));
        }

        const J& scs = get_arr(o, "scenarios", p, empty);
        for (std::size_t i = 0; i < scs.size(); ++i) {
            const auto ip = idx("scenarios", i);
            const J& n = as_obj(scs[i], ip, {"name", "description", "seed", "duration_ps", "overrides", "statistics"});
            Scenario s;
            s.name = get_str(n, "name", ip);
            s.description = get_str(n, "description", ip);
            s.seed = get_u64(n, "seed", ip);
            s.duration = SimTime::from_ps(get_i64(n, "duration_ps", ip));
            const J& ov = get_arr(n, "overrides", ip, empty);
            for (std::size_t k = 0; k < ov.size(); ++k) {
                const auto op = idx(sub(ip, "overrides"), k);
                const J& x = as_obj(ov[k], op, {"target_kind", "target", "attr", "value"});
                Override w;
                w.target_kind = get_enum(x, "target_kind", op, kTargetKinds, TargetKind::Node);
                w.target = get_str(x, "target", op);
                w.attr = get_str(x, "attr", op);
                if (const J* v = find(x, "value")) w.value = parse_value(*v, sub(op, "value"), 0);
                s.overrides.push_back(std::move(w));
            }
            const J& st = get_arr(n, "statistics", ip, empty);
            for (std::size_t k = 0; k < st.size(); ++k) {
                const auto sp = idx(sub(ip, "statistics"), k);
                const J& x = as_obj(st[k], sp, {"scope", "name", "mode", "enabled"});
                s.statistics.push_back(StatSelection{get_str(x, "scope", sp), get_str(x, "name", sp),
                                                     get_enum(x, "mode", sp, kStatModes, StatMode::Normal), get_bool(x, "enabled", sp, true)});
            }
            m.scenarios.push_back(std::move(s));
        }
        m.extensions = parse_named(get_arr(o, "extensions", p, empty), "extensions", 0);
        return m;
    } catch (const JErr& e) {
        return std::unexpected(Error{ErrorCode::Invalid, e.path, e.msg});
    }
}

}  // namespace netlab::model::json
