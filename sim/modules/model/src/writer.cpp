// Canonical deterministic writer. Same Model => byte-identical output.
#include <algorithm>
#include <fstream>

#include "netlab/model/io.hpp"
#include "nlm_generated.h"

namespace netlab::model {
namespace {

namespace fb = netlab::model::fb;
using FBB = flatbuffers::FlatBufferBuilder;
template <class T> using Off = flatbuffers::Offset<T>;
template <class T> using VecOff = flatbuffers::Offset<flatbuffers::Vector<Off<T>>>;

Off<flatbuffers::String> str(FBB& b, const std::string& s) { return b.CreateString(s); }

Off<fb::Value> w_value(FBB& b, const Value& v);

// Named lists are emitted sorted by name (names are unique, so the order is total).
VecOff<fb::NamedValue> w_named(FBB& b, const std::vector<NamedValue>& in) {
    std::vector<const NamedValue*> p;
    p.reserve(in.size());
    for (const auto& x : in) p.push_back(&x);
    std::sort(p.begin(), p.end(), [](const NamedValue* l, const NamedValue* r) { return l->name < r->name; });
    std::vector<Off<fb::NamedValue>> out;
    out.reserve(p.size());
    for (const auto* x : p) {
        auto n = str(b, x->name);
        auto v = w_value(b, x->value);
        out.push_back(fb::CreateNamedValue(b, n, v));
    }
    return b.CreateVector(out);
}

// Compound fields keep their order (schema order is meaningful).
VecOff<fb::NamedValue> w_fields(FBB& b, const std::vector<NamedValue>& in) {
    std::vector<Off<fb::NamedValue>> out;
    out.reserve(in.size());
    for (const auto& x : in) {
        auto n = str(b, x.name);
        auto v = w_value(b, x.value);
        out.push_back(fb::CreateNamedValue(b, n, v));
    }
    return b.CreateVector(out);
}

Off<fb::Value> w_value(FBB& b, const Value& v) {
    auto s = str(b, v.s);
    std::vector<Off<fb::Value>> items;
    items.reserve(v.items.size());
    for (const auto& it : v.items) items.push_back(w_value(b, it));
    auto items_off = b.CreateVector(items);
    auto fields_off = w_fields(b, v.fields);
    return fb::CreateValue(b, static_cast<fb::ValueKind>(v.kind), v.b, v.i, v.d, s, items_off, fields_off);
}

Off<fb::AttrDef> w_attr_def(FBB& b, const AttrDef& d) {
    auto name = str(b, d.name);
    Off<fb::Value> def;
    if (d.has_default) def = w_value(b, d.default_value);
    std::vector<Off<flatbuffers::String>> ev;
    for (const auto& e : d.enum_values) ev.push_back(str(b, e));
    auto ev_off = b.CreateVector(ev);
    std::vector<Off<fb::AttrDef>> fl;
    for (const auto& f : d.fields) fl.push_back(w_attr_def(b, f));
    auto fl_off = b.CreateVector(fl);
    auto derived = str(b, d.derived);
    auto units = str(b, d.units);
    auto group = str(b, d.group);
    auto desc = str(b, d.description);
    return fb::CreateAttrDef(b, name, static_cast<fb::ValueKind>(d.kind), static_cast<fb::ValueKind>(d.element_kind),
                             def, ev_off, fl_off, d.promoted, derived, units, group, desc, d.has_range, d.min, d.max);
}

VecOff<fb::AttrDef> w_attr_defs(FBB& b, const std::vector<AttrDef>& in) {
    std::vector<Off<fb::AttrDef>> out;
    out.reserve(in.size());
    for (const auto& d : in) out.push_back(w_attr_def(b, d));
    return b.CreateVector(out);
}

Off<fb::NodeModel> w_node_model(FBB& b, const NodeModel& n) {
    auto name = str(b, n.name);
    auto desc = str(b, n.description);
    auto attrs = w_attr_defs(b, n.attributes);
    std::vector<Off<fb::Module>> mods;
    for (const auto& m : n.modules) {
        auto mn = str(b, m.name);
        auto pm = str(b, m.process_model);
        auto at = w_named(b, m.attrs);
        mods.push_back(fb::CreateModule(b, mn, static_cast<fb::ModuleKind>(m.kind), pm, at, m.x,
                                        m.y, m.has_position));
    }
    auto mods_off = b.CreateVector(mods);
    std::vector<Off<fb::Connection>> cons;
    for (const auto& c : n.connections) {
        auto cn = str(b, c.name);
        auto sm = str(b, c.src_module);
        auto dm = str(b, c.dst_module);
        auto ss = str(b, c.src_stat);
        auto ds = str(b, c.dst_stat);
        cons.push_back(fb::CreateConnection(b, cn, static_cast<fb::ConnKind>(c.kind), sm, c.src_index, dm, c.dst_index, ss, ds));
    }
    auto cons_off = b.CreateVector(cons);
    return fb::CreateNodeModel(b, name, desc, attrs, mods_off, cons_off);
}

Off<fb::ProcessModel> w_process_model(FBB& b, const ProcessModel& p) {
    auto name = str(b, p.name);
    auto desc = str(b, p.description);
    auto attrs = w_attr_defs(b, p.attributes);
    auto st = w_value(b, p.state_table);
    std::vector<Off<flatbuffers::String>> pf;
    for (const auto& s : p.packet_formats) pf.push_back(str(b, s));
    auto pf_off = b.CreateVector(pf);
    auto ext = w_named(b, p.extensions);
    return fb::CreateProcessModel(b, name, desc, attrs, st, pf_off, ext);
}

Off<fb::LinkModel> w_link_model(FBB& b, const LinkModel& l) {
    auto name = str(b, l.name);
    auto attrs = w_attr_defs(b, l.attributes);
    return fb::CreateLinkModel(b, name, static_cast<fb::LinkKind>(l.kind), l.rate_bps, l.delay.ps(),
                               static_cast<fb::ErrorKind>(l.error_kind), l.error_rate, attrs);
}

Off<fb::PacketFormat> w_packet_format(FBB& b, const PacketFormat& p) {
    auto name = str(b, p.name);
    auto desc = str(b, p.description);
    std::vector<Off<fb::PacketField>> fl;
    for (const auto& f : p.fields) {
        auto fname = str(b, f.name);
        Off<fb::Value> def;
        if (f.has_default) def = w_value(b, f.default_value);
        auto ref = str(b, f.format_ref);
        fl.push_back(fb::CreatePacketField(b, fname, static_cast<fb::FieldType>(f.type), f.bits, def, ref));
    }
    auto fl_off = b.CreateVector(fl);
    return fb::CreatePacketFormat(b, name, desc, fl_off);
}

Off<fb::Scenario> w_scenario(FBB& b, const Scenario& s) {
    auto name = str(b, s.name);
    auto desc = str(b, s.description);
    std::vector<Off<fb::Override>> ov;
    for (const auto& o : s.overrides) {
        auto t = str(b, o.target);
        auto a = str(b, o.attr);
        auto v = w_value(b, o.value);
        ov.push_back(fb::CreateOverride(b, static_cast<fb::TargetKind>(o.target_kind), t, a, v));
    }
    auto ov_off = b.CreateVector(ov);
    std::vector<Off<fb::StatSelection>> st;
    for (const auto& x : s.statistics) {
        auto sc = str(b, x.scope);
        auto n = str(b, x.name);
        st.push_back(fb::CreateStatSelection(b, sc, n, static_cast<fb::StatMode>(x.mode), x.enabled));
    }
    auto st_off = b.CreateVector(st);
    return fb::CreateScenario(b, name, desc, s.seed, s.duration.ps(), ov_off, st_off);
}

template <class T, class F>
auto vec_of(FBB& b, const std::vector<T>& in, F&& f) {
    std::vector<decltype(f(b, in[0]))> out;
    out.reserve(in.size());
    for (const auto& x : in) out.push_back(f(b, x));
    return b.CreateVector(out);
}

}  // namespace

std::expected<std::vector<std::uint8_t>, Error> write(const Model& m) {
    if (auto v = validate(m); !v) return std::unexpected(v.error());
    FBB b(1 << 16);
    b.ForceDefaults(true);

    auto name = str(b, m.name);
    auto desc = str(b, m.description);
    auto nms = vec_of(b, m.node_models, w_node_model);
    auto pms = vec_of(b, m.process_models, w_process_model);
    auto lms = vec_of(b, m.link_models, w_link_model);
    auto pfs = vec_of(b, m.packet_formats, w_packet_format);

    std::vector<Off<fb::Subnet>> subnets;
    subnets.reserve(m.subnets.size());
    for (const auto& s : m.subnets) {
        auto n = str(b, s.name);
        auto p = str(b, s.parent);
        subnets.push_back(fb::CreateSubnet(b, n, p, s.x, s.y));
    }
    auto sn_off = b.CreateVector(subnets);

    std::vector<Off<fb::Node>> nodes;
    nodes.reserve(m.nodes.size());
    for (const auto& n : m.nodes) {
        auto nm = str(b, n.name);
        auto sn = str(b, n.subnet);
        auto mo = str(b, n.node_model);
        auto at = w_named(b, n.attrs);
        nodes.push_back(fb::CreateNode(b, nm, sn, mo, n.x, n.y, at));
    }
    auto nodes_off = b.CreateVector(nodes);

    std::vector<Off<fb::Link>> links;
    links.reserve(m.links.size());
    for (const auto& l : m.links) {
        auto nm = str(b, l.name);
        auto lm = str(b, l.link_model);
        auto a = str(b, l.a);
        auto bb = str(b, l.b);
        auto am = str(b, l.a_module);
        auto bm = str(b, l.b_module);
        auto at = w_named(b, l.attrs);
        links.push_back(fb::CreateLink(b, nm, lm, a, bb, am, bm, at));
    }
    auto links_off = b.CreateVector(links);

    auto scen = vec_of(b, m.scenarios, w_scenario);
    auto ext = w_named(b, m.extensions);

    // The writer always emits the current minor version (unknown fields from newer minors are
    // never carried; see docs/model.md).
    auto root = fb::CreateModel(b, kFormatMajor, kFormatMinor, name, desc, nms, pms, lms, pfs, sn_off, nodes_off,
                                links_off, scen, ext);
    b.Finish(root, "NLM1");
    return std::vector<std::uint8_t>(b.GetBufferPointer(), b.GetBufferPointer() + b.GetSize());
}

std::expected<void, Error> write_file(const Model& m, const std::string& path) {
    auto bytes = write(m);
    if (!bytes) return std::unexpected(bytes.error());
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return std::unexpected(Error{ErrorCode::Io, path, "cannot open for writing"});
    f.write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
    if (!f) return std::unexpected(Error{ErrorCode::Io, path, "write failed"});
    return {};
}

}  // namespace netlab::model
