// Builds a Network from a loaded .nlm model. Conventions are documented in sim/docs/netmodel.md §5.
#include "netlab/netmodel/instantiate.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>

namespace netlab::netmodel {

namespace {

using model::Value;
using model::ValueKind;

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::optional<double> as_double(const Value& v) {
    if (v.kind == ValueKind::Double) return v.d;
    if (v.kind == ValueKind::Int) return static_cast<double>(v.i);
    if (v.kind == ValueKind::Bool) return v.b ? 1.0 : 0.0;
    return std::nullopt;
}
std::optional<std::int64_t> as_int(const Value& v) {
    if (v.kind == ValueKind::Int) return v.i;
    if (v.kind == ValueKind::Double) {
        // Range-check before converting: casting an out-of-range double to int64 is undefined.
        if (!std::isfinite(v.d) || v.d < -9.2e18 || v.d > 9.2e18 || v.d != std::trunc(v.d)) return std::nullopt;
        return static_cast<std::int64_t>(v.d);
    }
    if (v.kind == ValueKind::Bool) return v.b ? 1 : 0;
    return std::nullopt;
}
std::optional<std::string> as_string(const Value& v) {
    if (v.kind == ValueKind::String || v.kind == ValueKind::Enum) return v.s;
    return std::nullopt;
}
std::optional<bool> as_bool(const Value& v) {
    if (v.kind == ValueKind::Bool) return v.b;
    if (v.kind == ValueKind::Int) return v.i != 0;
    if (auto s = as_string(v)) {
        const auto l = lower(*s);
        if (l == "true" || l == "enabled" || l == "yes") return true;
        if (l == "false" || l == "disabled" || l == "no") return false;
    }
    return std::nullopt;
}
// List of strings, or a comma-separated string ("a,b , c"). Whitespace around items is trimmed.
std::vector<std::string> as_string_list(const Value& v) {
    std::vector<std::string> out;
    auto trim = [](std::string s) {
        const auto b = s.find_first_not_of(" \t");
        const auto e = s.find_last_not_of(" \t");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    };
    if (v.kind == ValueKind::List) {
        for (const auto& it : v.items)
            if (auto s = as_string(it)) out.push_back(trim(*s));
    } else if (auto s = as_string(v)) {
        std::string cur;
        for (char c : *s) {
            if (c == ',') {
                if (auto t = trim(cur); !t.empty()) out.push_back(t);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (auto t = trim(cur); !t.empty()) out.push_back(t);
    }
    return out;
}

const model::NodeModel* find_node_model(const model::Model& m, std::string_view name) {
    for (const auto& nm : m.node_models)
        if (nm.name == name) return &nm;
    return nullptr;
}
const model::LinkModel* find_link_model(const model::Model& m, std::string_view name) {
    for (const auto& lm : m.link_models)
        if (lm.name == name) return &lm;
    return nullptr;
}
const model::Scenario* find_scenario(const model::Model& m, std::string_view name) {
    for (const auto& s : m.scenarios)
        if (s.name == name) return &s;
    return nullptr;
}

std::optional<Value> override_value(const model::Scenario* sc, model::TargetKind kind, std::string_view target, std::string_view attr) {
    if (!sc) return std::nullopt;
    for (const auto& o : sc->overrides)
        if (o.target_kind == kind && o.target == target && o.attr == attr) return o.value;
    return std::nullopt;
}
std::optional<Value> named(const std::vector<model::NamedValue>& vals, std::string_view attr) {
    for (const auto& nv : vals)
        if (nv.name == attr) return nv.value;
    return std::nullopt;
}
std::optional<Value> default_of(const std::vector<model::AttrDef>& defs, std::string_view attr) {
    for (const auto& d : defs)
        if (d.name == attr && d.has_default) return d.default_value;
    return std::nullopt;
}

// Per-channel attribute: a scalar applies to every channel; a list gives one value per channel
// (the last entry repeats when the list is shorter than the channel count).
std::optional<Value> channel_value(const std::optional<Value>& v, std::uint32_t ch) {
    if (!v) return std::nullopt;
    if (v->kind != ValueKind::List) return v;
    if (v->items.empty()) return std::nullopt;
    const auto& items = v->items;
    // A list of strings is itself the "packet formats" value, not a per-channel list.
    if (std::all_of(items.begin(), items.end(), [](const Value& x) { return x.kind == ValueKind::String || x.kind == ValueKind::Enum; }))
        return v;
    return items[std::min<std::size_t>(ch, items.size() - 1)];
}

class InertBehaviour final : public ProcessBehaviour {};

LinkKind to_kind(model::LinkKind k) {
    switch (k) {
        case model::LinkKind::PointToPoint: return LinkKind::PointToPoint;
        case model::LinkKind::Bus: return LinkKind::Bus;
        case model::LinkKind::Radio: return LinkKind::Radio;
    }
    return LinkKind::PointToPoint;
}

std::optional<LinkKind> parse_kind(std::string_view s) {
    const auto l = lower(s);
    if (l == "ptp" || l == "point-to-point" || l == "point_to_point") return LinkKind::PointToPoint;
    if (l == "bus") return LinkKind::Bus;
    if (l == "radio") return LinkKind::Radio;
    return std::nullopt;
}

std::string kind_key(model::ModuleKind k) {
    switch (k) {
        case model::ModuleKind::Processor: return "Processor";
        case model::ModuleKind::Queue: return "Queue";
        case model::ModuleKind::Transmitter: return "Transmitter";
        case model::ModuleKind::Receiver: return "Receiver";
        case model::ModuleKind::Generator: return "Generator";
        case model::ModuleKind::Sink: return "Sink";
        case model::ModuleKind::Other: return "Other";
    }
    return "Other";
}

// Kinds of the links touching one node, from a single pass over the model's links.
struct NodeLinks {
    std::map<std::string, LinkKind, std::less<>> by_module;  // module named as a link endpoint -> link kind
    std::optional<LinkKind> common;                           // kind shared by all links at the node
    bool mixed = false;
};

struct Ctx {
    const model::Model& m;
    const model::Scenario* sc;
    Network& net;
    std::set<std::pair<NodeIndex, ModuleIndex>> used;  // transceiver modules already connected
    std::set<std::pair<LinkIndex, NodeIndex>> tapped;   // (bus, node) pairs already tapped
    std::map<std::string_view, NodeIndex> node_index;   // built as nodes are created
    std::map<std::string_view, NodeLinks> node_links;   // node name -> link kinds (built once)
    std::map<std::string_view, const model::LinkModel*> link_models;
    std::map<std::string_view, const model::NodeModel*> node_models;
    std::map<std::string_view, const model::ProcessModel*> process_models;

    std::optional<NodeIndex> find_node(std::string_view name) const {
        auto it = node_index.find(name);
        return it == node_index.end() ? std::nullopt : std::optional<NodeIndex>(it->second);
    }
    const model::LinkModel* link_model(std::string_view name) const {
        auto it = link_models.find(name);
        return it == link_models.end() ? nullptr : it->second;
    }
};

}  // namespace

const ProcessFactory* ProcessRegistry::find(std::string_view process_model) const {
    auto it = factories_.find(process_model);
    return it == factories_.end() ? nullptr : &it->second;
}

std::optional<Value> effective_node_attr(const model::Model& m, const model::Node& node, const model::Scenario* scenario, std::string_view attr) {
    if (auto v = override_value(scenario, model::TargetKind::Node, node.name, attr)) return v;
    if (auto v = named(node.attrs, attr)) return v;
    if (const auto* nm = find_node_model(m, node.node_model)) return default_of(nm->attributes, attr);
    return std::nullopt;
}

std::optional<Value> effective_link_attr(const model::Model& m, const model::Link& link, const model::Scenario* scenario, std::string_view attr) {
    if (auto v = override_value(scenario, model::TargetKind::Link, link.name, attr)) return v;
    if (auto v = named(link.attrs, attr)) return v;
    if (const auto* lm = find_link_model(m, link.link_model)) return default_of(lm->attributes, attr);
    return std::nullopt;
}

std::optional<Value> effective_module_attr(const model::Model& m, const model::Node& node, const model::Module& module,
                                           const model::Scenario* scenario, std::string_view attr) {
    const std::string promoted = module.name + "." + std::string(attr);
    if (auto v = effective_node_attr(m, node, scenario, promoted)) return v;
    return named(module.attrs, attr);
}

namespace {

Result<Trajectory> read_trajectory(const std::optional<Value>& v) {
    if (!v || v->kind != ValueKind::List || v->items.empty()) return Trajectory{};
    std::vector<Waypoint> wps;
    for (const auto& item : v->items) {
        if (item.kind != ValueKind::Compound) return fail(Errc::Model, "trajectory entries must be compounds (time, x, y, altitude)");
        auto t = named(item.fields, "time");
        auto x = named(item.fields, "x");
        auto y = named(item.fields, "y");
        auto alt = named(item.fields, "altitude");
        if (!t || !x || !y) return fail(Errc::Model, "trajectory entry needs time, x and y");
        auto td = as_double(*t), xd = as_double(*x), yd = as_double(*y);
        if (!td || !xd || !yd) return fail(Errc::Model, "trajectory fields must be numeric");
        const double a = alt ? as_double(*alt).value_or(0.0) : 0.0;
        wps.push_back(Waypoint{SimTime::from_seconds(*td), Position{*xd, *yd, a}});
    }
    auto tr = Trajectory::make(std::move(wps));
    if (!tr) return fail(Errc::Model, tr.error());
    return *tr;
}

// Transceiver kind of a Transmitter/Receiver module: explicit "transceiver" attribute, else the
// kind of a link naming the module, else the common kind of the links touching the node, else ptp.
LinkKind transceiver_kind(const Ctx& c, const model::Node& node, const model::Module& mod) {
    if (auto v = effective_module_attr(c.m, node, mod, c.sc, "transceiver"))
        if (auto s = as_string(*v))
            if (auto k = parse_kind(*s)) return *k;
    auto it = c.node_links.find(node.name);
    if (it == c.node_links.end()) return LinkKind::PointToPoint;
    const NodeLinks& nl = it->second;
    if (auto bm = nl.by_module.find(mod.name); bm != nl.by_module.end()) return bm->second;
    if (nl.common && !nl.mixed) return *nl.common;
    return LinkKind::PointToPoint;
}

// Reads a module-level scalar attribute (OPNET keeps these on the receiver module, not per channel).
Result<double> module_scalar(const std::optional<Value>& v, double def, const model::Node& node, const model::Module& mod, std::string_view attr) {
    if (!v) return def;
    if (v->kind == ValueKind::List || v->kind == ValueKind::Compound)
        return fail(Errc::Model, "node '" + node.name + "' module '" + mod.name + "': '" + std::string(attr) + "' is a module attribute and must be a single number");
    if (auto d = as_double(*v)) return *d;
    return fail(Errc::Model, "node '" + node.name + "' module '" + mod.name + "': '" + std::string(attr) + "' must be numeric");
}

Result<void> build_node(Ctx& c, const model::Node& node, const ProcessRegistry& processes, const InstantiateOptions& opt) {
    auto nmi = c.node_models.find(node.node_model);
    const auto* nm = nmi == c.node_models.end() ? nullptr : nmi->second;
    if (!nm) return fail(Errc::Model, "node '" + node.name + "': unknown node model '" + node.node_model + "'");
    Position pos{node.x, node.y, 0.0};
    if (auto v = effective_node_attr(c.m, node, c.sc, "altitude"))
        if (auto d = as_double(*v)) pos.altitude = *d;
    auto traj = read_trajectory(effective_node_attr(c.m, node, c.sc, "trajectory"));
    if (!traj) return fail(Errc::Model, "node '" + node.name + "': " + traj.error().message);
    auto added = c.net.add_node(node.name, pos, std::move(*traj));
    if (!added) return fail(Errc::Model, "node '" + node.name + "': " + added.error().message);
    const NodeIndex n = *added;
    c.node_index.emplace(std::string_view(node.name), n);  // views the model string (stable during instantiate)

    for (const auto& mod : nm->modules) {
        auto attr = [&](std::string_view a) { return effective_module_attr(c.m, node, mod, c.sc, a); };
        if (mod.kind == model::ModuleKind::Transmitter || mod.kind == model::ModuleKind::Receiver) {
            const LinkKind kind = transceiver_kind(c, node, mod);
            std::uint32_t count = 1;
            if (auto v = attr("channel count")) {
                auto i = as_int(*v);
                if (!i || *i < 1 || *i > 0xFFFFFFFFll)
                    return fail(Errc::Model, "node '" + node.name + "' module '" + mod.name + "': 'channel count' must be a positive integer");
                count = static_cast<std::uint32_t>(*i);
            }
            auto dbl = [&](std::string_view a, std::uint32_t ch, double def) {
                auto v = channel_value(attr(a), ch);
                if (!v) return def;
                return as_double(*v).value_or(def);
            };
            auto str = [&](std::string_view a, std::uint32_t ch, const char* def) {
                auto v = channel_value(attr(a), ch);
                return v ? as_string(*v).value_or(def) : std::string(def);
            };
            auto code = [&](std::uint32_t ch) -> std::int64_t {
                auto v = channel_value(attr("spreading code"), ch);
                if (!v) return kNoSpreadingCode;
                if (auto i = as_int(*v)) return *i;
                return kNoSpreadingCode;  // "NONE"/"disabled"
            };
            auto formats = [&](std::uint32_t ch) {
                auto v = channel_value(attr("packet formats"), ch);
                return v ? as_string_list(*v) : std::vector<std::string>{};
            };
            if (mod.kind == model::ModuleKind::Transmitter) {
                std::vector<TxChannelAttrs> chans;
                for (std::uint32_t ch = 0; ch < count; ++ch) {
                    TxChannelAttrs a;
                    a.data_rate_bps = dbl("data rate", ch, 0.0);
                    a.packet_formats = formats(ch);
                    a.bandwidth_hz = dbl("bandwidth", ch, 0.0);
                    a.min_frequency_hz = dbl("min frequency", ch, 0.0);
                    a.spreading_code = code(ch);
                    a.power_w = dbl("power", ch, 0.0);
                    a.modulation = str("modulation", ch, "bpsk");
                    chans.push_back(std::move(a));
                }
                if (auto r = c.net.add_transmitter(n, mod.name, kind, std::move(chans)); !r) return std::unexpected(r.error());
            } else {
                // "ecc threshold" and "noise figure" are receiver-module attributes: one value for all channels.
                auto ecc = module_scalar(attr("ecc threshold"), 0.0, node, mod, "ecc threshold");
                if (!ecc) return std::unexpected(ecc.error());
                auto nf = module_scalar(attr("noise figure"), 1.0, node, mod, "noise figure");
                if (!nf) return std::unexpected(nf.error());
                std::vector<RxChannelAttrs> chans;
                for (std::uint32_t ch = 0; ch < count; ++ch) {
                    RxChannelAttrs a;
                    a.data_rate_bps = dbl("data rate", ch, 0.0);
                    a.packet_formats = formats(ch);
                    a.ecc_threshold = *ecc;
                    a.bandwidth_hz = dbl("bandwidth", ch, 0.0);
                    a.min_frequency_hz = dbl("min frequency", ch, 0.0);
                    a.spreading_code = code(ch);
                    a.processing_gain_db = dbl("processing gain", ch, 0.0);
                    a.modulation = str("modulation", ch, "bpsk");
                    a.noise_figure = *nf;
                    chans.push_back(std::move(a));
                }
                if (auto r = c.net.add_receiver(n, mod.name, kind, std::move(chans)); !r) return std::unexpected(r.error());
            }
            continue;
        }
        // Process module.
        ProcessSpec spec;
        spec.process_model = mod.process_model;
        spec.node = node.name;
        spec.module = mod.name;
        spec.kind = mod.kind;
        if (!mod.process_model.empty())
            if (auto pm = c.process_models.find(mod.process_model); pm != c.process_models.end()) spec.definition = pm->second;
        for (const auto& nv : mod.attrs) {
            auto v = effective_module_attr(c.m, node, mod, c.sc, nv.name);
            spec.attrs.push_back(model::NamedValue{nv.name, v ? *v : nv.value});
        }
        if (spec.definition)
            for (const auto& d : spec.definition->attributes)
                if (!named(spec.attrs, d.name))
                    if (auto v = effective_module_attr(c.m, node, mod, c.sc, d.name); v || d.has_default)
                        spec.attrs.push_back(model::NamedValue{d.name, v ? *v : d.default_value});
        const std::string key = mod.process_model.empty() ? kind_key(mod.kind) : mod.process_model;
        const ProcessFactory* f = processes.find(key);
        std::unique_ptr<ProcessBehaviour> b;
        if (f) b = (*f)(spec);
        if (!b) {
            if (!opt.allow_missing_processes)
                return fail(Errc::UnknownName, "node '" + node.name + "' module '" + mod.name + "': no process factory for '" + key + "'");
            b = std::make_unique<InertBehaviour>();
        }
        if (auto r = c.net.add_processor(n, mod.name, std::move(b)); !r) return std::unexpected(r.error());
    }

    for (const auto& conn : nm->connections) {
        auto src = c.net.find_module(n, conn.src_module);
        auto dst = c.net.find_module(n, conn.dst_module);
        if (!src || !dst) return fail(Errc::Model, "node '" + node.name + "': connection '" + conn.name + "' references an unknown module");
        if (conn.src_index < 0 || conn.dst_index < 0) return fail(Errc::Model, "node '" + node.name + "': negative stream index");
        if (conn.kind == model::ConnKind::Stream) {
            StreamSpec s{*src, static_cast<unsigned>(conn.src_index), *dst, static_cast<unsigned>(conn.dst_index)};
            if (auto r = c.net.add_stream(n, s); !r) return fail(Errc::Model, "node '" + node.name + "': connection '" + conn.name + "': " + r.error().message);
        } else {
            StatWireSpec w;
            w.src = *src;
            w.src_stat = conn.src_stat;
            w.dst = *dst;
            w.dst_index = kAutoWireIndex;  // .nlm statwires carry no index: numbered in node-model order per destination
            w.dst_stat = conn.dst_stat;
            if (auto r = c.net.add_statwire(n, std::move(w)); !r) return fail(Errc::Model, "node '" + node.name + "': connection '" + conn.name + "': " + r.error().message);
        }
    }
    return {};
}

// First unconnected transceiver module of `type` and `kind` on node n (model order).
std::optional<ModuleIndex> free_module(Ctx& c, NodeIndex n, ModuleType type, LinkKind kind) {
    for (ModuleIndex m = 0; m < c.net.module_count(n); ++m) {
        if (c.net.module_type(n, m) != type || c.net.module_kind(n, m) != kind) continue;
        if (c.used.count({n, m})) continue;
        return m;
    }
    return std::nullopt;
}

Result<Endpoint> resolve_endpoint(Ctx& c, const model::Link& link, const std::string& node_name, const std::string& module_name, LinkKind kind,
                                  bool need_tx, bool need_rx) {
    auto n = c.find_node(node_name);
    if (!n) return fail(Errc::Model, "link '" + link.name + "': unknown node '" + node_name + "'");
    Endpoint e;
    e.node = *n;
    if (!module_name.empty()) {
        auto m = c.net.find_module(*n, module_name);
        if (!m) return fail(Errc::Model, "link '" + link.name + "': node '" + node_name + "' has no module '" + module_name + "'");
        if (c.net.module_type(*n, *m) == ModuleType::Transmitter) e.tx = *m; else e.rx = *m;
    }
    if (need_tx && e.tx == kNone) {
        auto m = free_module(c, *n, ModuleType::Transmitter, kind);
        if (!m) return fail(Errc::Model, "link '" + link.name + "': node '" + node_name + "' has no free transmitter");
        e.tx = *m;
    }
    if (need_rx && e.rx == kNone) {
        auto m = free_module(c, *n, ModuleType::Receiver, kind);
        if (!m) return fail(Errc::Model, "link '" + link.name + "': node '" + node_name + "' has no free receiver");
        e.rx = *m;
    }
    if (!need_tx) e.tx = kNone;
    if (!need_rx) e.rx = kNone;
    if (e.tx != kNone) c.used.insert({*n, e.tx});
    if (e.rx != kNone) c.used.insert({*n, e.rx});
    return e;
}

// Largest |seconds| that fits SimTime (int64 picoseconds).
constexpr double kMaxSimSeconds = 9.2e6;
// OPNET encodes "Distance Based" in the numeric delay as 1e15 seconds.
constexpr double kDistanceBasedSentinel = 1e15;

Result<void> build_link(Ctx& c, const model::Link& link) {
    const auto* lm = c.link_model(link.link_model);
    if (!lm) return fail(Errc::Model, "link '" + link.name + "': unknown link model '" + link.link_model + "'");
    const LinkKind kind = to_kind(lm->kind);
    auto attr = [&](std::string_view a) { return effective_link_attr(c.m, link, c.sc, a); };

    LinkAttrs attrs;
    attrs.data_rate_bps = lm->rate_bps;
    if (auto v = attr("data rate"))
        if (auto d = as_double(*v)) attrs.data_rate_bps = *d;
    attrs.delay = lm->delay;
    attrs.bus_delay_s_per_m = lm->delay.seconds();
    if (auto v = attr("delay")) {
        if (auto d = as_double(*v)) {
            if (*d >= kDistanceBasedSentinel) {
                attrs.distance_based = true;  // numeric sentinel
            } else if (!std::isfinite(*d) || *d < 0.0 || *d > kMaxSimSeconds) {
                return fail(Errc::Model, "link '" + link.name + "': delay " + std::to_string(*d) + " s does not fit the simulation clock");
            } else {
                attrs.delay = SimTime::from_seconds(*d);
                attrs.bus_delay_s_per_m = *d;
            }
        } else if (auto s = as_string(*v)) {
            const auto l = lower(*s);
            if (l == "distance based" || l == "distance_based") attrs.distance_based = true;
            else return fail(Errc::Model, "link '" + link.name + "': delay must be a number of seconds or 'Distance Based'");
        }
    }
    if (auto v = attr("distance based"))
        if (auto b = as_bool(*v)) attrs.distance_based = *b;
    attrs.ber = lm->error_kind == model::ErrorKind::BitErrorRate ? lm->error_rate : 0.0;
    if (auto v = attr("ber"))
        if (auto d = as_double(*v)) attrs.ber = *d;
    for (const char* name : {"Propagation Speed", "propagation speed", "propagation_speed"})
        if (auto v = attr(name))
            if (auto d = as_double(*v); d && *d > 0.0) attrs.propagation_speed_mps = *d;
    if (auto v = attr("packet formats")) attrs.packet_formats = as_string_list(*v);
    bool simplex = false;
    if (auto v = attr("simplex"))
        if (auto b = as_bool(*v)) simplex = *b;

    switch (kind) {
        case LinkKind::PointToPoint: {
            auto a = resolve_endpoint(c, link, link.a, link.a_module, kind, true, !simplex);
            if (!a) return std::unexpected(a.error());
            auto b = resolve_endpoint(c, link, link.b, link.b_module, kind, !simplex, true);
            if (!b) return std::unexpected(b.error());
            auto r = c.net.add_ptp_link(link.name, *a, *b, attrs, !simplex);
            if (!r) return fail(Errc::Model, "link '" + link.name + "': " + r.error().message);
            return {};
        }
        case LinkKind::Bus: {
            std::string bus_name = link.name;
            if (auto v = attr("bus"))
                if (auto s = as_string(*v); s && !s->empty()) bus_name = *s;
            LinkIndex bus;
            if (auto existing = c.net.find_link(bus_name)) {
                bus = *existing;
            } else {
                auto r = c.net.add_bus(bus_name, attrs);
                if (!r) return fail(Errc::Model, "link '" + link.name + "': " + r.error().message);
                bus = *r;
            }
            for (const auto& [node_name, mod_name] : {std::pair{link.a, link.a_module}, std::pair{link.b, link.b_module}}) {
                auto n = c.find_node(node_name);
                if (!n) return fail(Errc::Model, "link '" + link.name + "': unknown node '" + node_name + "'");
                if (!c.tapped.insert({bus, *n}).second) continue;
                auto e = resolve_endpoint(c, link, node_name, mod_name, kind, true, true);
                if (!e) return std::unexpected(e.error());
                if (auto r = c.net.add_bus_tap(bus, *e); !r) return fail(Errc::Model, "link '" + link.name + "': " + r.error().message);
            }
            return {};
        }
        case LinkKind::Radio: return {};  // radio needs no link object; the transceivers were marked radio
    }
    return {};
}

}  // namespace

Result<Instance> instantiate(const model::Model& m, const ProcessRegistry& processes, const InstantiateOptions& opt) {
    const model::Scenario* sc = nullptr;
    if (!opt.scenario.empty()) {
        sc = find_scenario(m, opt.scenario);
        if (!sc) return fail(Errc::UnknownName, "scenario '" + opt.scenario + "' not found");
    } else if (!m.scenarios.empty()) {
        sc = &m.scenarios.front();
    }
    Instance inst;
    inst.seed = opt.seed ? *opt.seed : (sc ? sc->seed : 0);
    inst.duration = sc ? sc->duration : SimTime{};
    inst.scenario = sc ? sc->name : std::string();
    inst.network = std::make_unique<Network>(inst.seed);
    Ctx c{m, sc, *inst.network, {}, {}, {}, {}, {}, {}, {}};
    for (const auto& lm : m.link_models) c.link_models.emplace(lm.name, &lm);
    for (const auto& nm : m.node_models) c.node_models.emplace(nm.name, &nm);
    for (const auto& pm : m.process_models) c.process_models.emplace(pm.name, &pm);
    // One pass over the links: which kind touches which node / which module (used by transceiver_kind).
    for (const auto& l : m.links) {
        const auto* lm = c.link_model(l.link_model);
        if (!lm) continue;
        const LinkKind k = to_kind(lm->kind);
        auto note = [&](const std::string& node, const std::string& module) {
            NodeLinks& nl = c.node_links[node];
            if (!module.empty()) nl.by_module.emplace(module, k);
            if (nl.common && *nl.common != k) nl.mixed = true;
            nl.common = k;
        };
        note(l.a, l.a_module);
        note(l.b, l.b_module);
    }

    for (const auto& node : m.nodes)
        if (auto r = build_node(c, node, processes, opt); !r) return std::unexpected(r.error());
    for (const auto& link : m.links)
        if (auto r = build_link(c, link); !r) return std::unexpected(r.error());
    if (sc)
        for (const auto& sel : sc->statistics)
            if (sel.enabled && sel.mode != model::StatMode::Disabled) inst.network->request_vectors(sel.scope, sel.name);
    return inst;
}

}  // namespace netlab::netmodel
