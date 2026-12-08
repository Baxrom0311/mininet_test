// Build a Network from a model::Model (sim/docs/netmodel.md section 9).
#include "netlab/netmodel/instantiate.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace netlab::netmodel {

namespace {
using model::AttrDef;
using model::Value;
using model::ValueKind;

std::optional<double> as_double(const Value& v) {
    if (v.kind == ValueKind::Double) return v.d;
    if (v.kind == ValueKind::Int) return static_cast<double>(v.i);
    if (v.kind == ValueKind::Bool) return v.b ? 1.0 : 0.0;
    return std::nullopt;
}
std::optional<std::string> as_string(const Value& v) {
    if (v.kind == ValueKind::String || v.kind == ValueKind::Enum) return v.s;
    return std::nullopt;
}
std::optional<bool> as_bool(const Value& v) {
    if (v.kind == ValueKind::Bool) return v.b;
    if (v.kind == ValueKind::Int) return v.i != 0;
    return std::nullopt;
}
const Value* field(const Value& compound, std::string_view name) {
    if (compound.kind != ValueKind::Compound) return nullptr;
    for (const auto& f : compound.fields)
        if (f.name == name) return &f.value;
    return nullptr;
}
const Value* named(const std::vector<model::NamedValue>& list, std::string_view name) {
    for (const auto& nv : list)
        if (nv.name == name) return &nv.value;
    return nullptr;
}
const Value* def_default(const std::vector<AttrDef>& defs, std::string_view name) {
    for (const auto& d : defs)
        if (d.name == name && d.has_default) return &d.default_value;
    return nullptr;
}

// Resolution: scenario override > instance assignment > model default.
struct Resolver {
    const model::Scenario* sc = nullptr;
    model::TargetKind kind = model::TargetKind::Node;
    const std::string* target = nullptr;
    const std::vector<model::NamedValue>* instance = nullptr;
    const std::vector<AttrDef>* defs = nullptr;

    const Value* get(std::string_view name) const {
        if (sc && target)
            for (const auto& o : sc->overrides)
                if (o.target_kind == kind && o.target == *target && o.attr == name) return &o.value;
        if (instance)
            if (const Value* v = named(*instance, name)) return v;
        if (defs) return def_default(*defs, name);
        return nullptr;
    }
};

// Module attribute: node-level "<module>.<attr>" (resolved) > module attrs > nullptr.
const Value* module_attr(const Resolver& node, const model::Module& mod, std::string_view attr) {
    if (const Value* v = node.get(mod.name + "." + std::string(attr))) return v;
    return named(mod.attrs, attr);
}
const Value* channel_attr(const Resolver& node, const model::Module& mod, std::uint32_t ch, std::string_view attr) {
    const std::string key = "channel [" + std::to_string(ch) + "]." + std::string(attr);
    if (const Value* v = module_attr(node, mod, key)) return v;
    return module_attr(node, mod, attr);
}

Medium medium_of(std::string_view s) {
    if (s == "bus") return Medium::Bus;
    if (s == "radio") return Medium::Radio;
    return Medium::PointToPoint;
}
Medium medium_of(model::LinkKind k) {
    switch (k) {
        case model::LinkKind::Bus: return Medium::Bus;
        case model::LinkKind::Radio: return Medium::Radio;
        default: return Medium::PointToPoint;
    }
}

template <class T>
void set_double(T& out, const Value* v) {
    if (v)
        if (auto d = as_double(*v)) out = *d;
}
void set_optional(std::optional<double>& out, const Value* v) {
    if (!v) return;
    if (v->kind == ValueKind::Bool && !v->b) {
        out.reset();
        return;
    }
    if (auto d = as_double(*v)) out = *d;
}
void set_string(std::string& out, const Value* v) {
    if (v)
        if (auto s = as_string(*v)) out = *s;
}

struct Endpoint {
    std::optional<ModuleIndex> tx, rx;
};

}  // namespace

Result<std::unique_ptr<Network>> instantiate(const model::Model& m, const InstantiateOptions& opts) {
    auto net = std::make_unique<Network>();
    const model::Scenario* sc = nullptr;
    if (!opts.scenario.empty()) {
        for (const auto& s : m.scenarios)
            if (s.name == opts.scenario) sc = &s;
        if (!sc) return std::unexpected(Error{"instantiate: unknown scenario '" + opts.scenario + "'"});
    } else if (!m.scenarios.empty()) {
        sc = &m.scenarios.front();
    }
    std::map<std::string, const model::NodeModel*> node_models;
    for (const auto& nm : m.node_models) node_models[nm.name] = &nm;
    std::map<std::string, const model::LinkModel*> link_models;
    for (const auto& lm : m.link_models) link_models[lm.name] = &lm;

    // nodes
    std::map<std::string, NodeId> node_ids;
    std::vector<const model::NodeModel*> node_nm;
    for (const auto& n : m.nodes) {
        auto it = node_models.find(n.node_model);
        if (it == node_models.end()) return std::unexpected(Error{"instantiate: unknown node model '" + n.node_model + "'"});
        const model::NodeModel& nm = *it->second;
        Resolver res{sc, model::TargetKind::Node, &n.name, &n.attrs, &nm.attributes};
        Position pos{n.x, n.y, 0.0};
        set_double(pos.altitude, res.get("altitude"));
        const NodeId id = net->add_node(n.name, pos);
        node_ids[n.name] = id;
        node_nm.push_back(&nm);
        if (const Value* tr = res.get("trajectory"); tr && tr->kind == ValueKind::List) {
            std::vector<Waypoint> pts;
            for (const auto& item : tr->items) {
                Waypoint w;
                double t = 0;
                set_double(t, field(item, "time"));
                w.time = SimTime::from_seconds(t);
                set_double(w.pos.x, field(item, "x"));
                set_double(w.pos.y, field(item, "y"));
                set_double(w.pos.altitude, field(item, "altitude"));
                pts.push_back(w);
            }
            auto traj = Trajectory::make(std::move(pts));
            if (!traj) return std::unexpected(Error{"instantiate: node '" + n.name + "': " + traj.error()});
            net->set_trajectory(id, std::move(*traj));
        }
        if (const Value* c = res.get("condition"))
            if (auto b = as_bool(*c)) net->set_node_enabled(id, *b);

        // modules
        std::map<std::string, ModuleIndex> mod_ids;
        for (const auto& mod : nm.modules) {
            ModuleIndex mi = 0;
            switch (mod.kind) {
                case model::ModuleKind::Transmitter: {
                    TransmitterConfig cfg;
                    std::string med = "point-to-point";
                    set_string(med, module_attr(res, mod, "medium"));
                    cfg.medium = medium_of(med);
                    double count = 1;
                    set_double(count, module_attr(res, mod, "channel count"));
                    cfg.channels.assign(static_cast<std::size_t>(std::max(1.0, count)), TxChannelConfig{});
                    for (std::uint32_t c = 0; c < cfg.channels.size(); ++c) {
                        TxChannelConfig& ch = cfg.channels[c];
                        set_double(ch.data_rate_bps, channel_attr(res, mod, c, "data rate"));
                        set_string(ch.packet_formats, channel_attr(res, mod, c, "packet formats"));
                        set_double(ch.pk_capacity, channel_attr(res, mod, c, "pk capacity"));
                        set_double(ch.bit_capacity, channel_attr(res, mod, c, "bit capacity"));
                        set_double(ch.bandwidth_khz, channel_attr(res, mod, c, "bandwidth"));
                        set_double(ch.min_frequency_mhz, channel_attr(res, mod, c, "min frequency"));
                        set_double(ch.power_w, channel_attr(res, mod, c, "power"));
                        set_optional(ch.spreading_code, channel_attr(res, mod, c, "spreading code"));
                    }
                    set_string(cfg.modulation, module_attr(res, mod, "modulation"));
                    mi = net->add_transmitter(id, mod.name, std::move(cfg));
                    break;
                }
                case model::ModuleKind::Receiver: {
                    ReceiverConfig cfg;
                    std::string med = "point-to-point";
                    set_string(med, module_attr(res, mod, "medium"));
                    cfg.medium = medium_of(med);
                    double count = 1;
                    set_double(count, module_attr(res, mod, "channel count"));
                    cfg.channels.assign(static_cast<std::size_t>(std::max(1.0, count)), RxChannelConfig{});
                    for (std::uint32_t c = 0; c < cfg.channels.size(); ++c) {
                        RxChannelConfig& ch = cfg.channels[c];
                        set_double(ch.data_rate_bps, channel_attr(res, mod, c, "data rate"));
                        set_string(ch.packet_formats, channel_attr(res, mod, c, "packet formats"));
                        set_double(ch.bandwidth_khz, channel_attr(res, mod, c, "bandwidth"));
                        set_double(ch.min_frequency_mhz, channel_attr(res, mod, c, "min frequency"));
                        set_optional(ch.processing_gain_db, channel_attr(res, mod, c, "processing gain"));
                        set_optional(ch.spreading_code, channel_attr(res, mod, c, "spreading code"));
                    }
                    set_double(cfg.ecc_threshold, module_attr(res, mod, "ecc threshold"));
                    set_double(cfg.noise_figure, module_attr(res, mod, "noise figure"));
                    set_string(cfg.modulation, module_attr(res, mod, "modulation"));
                    mi = net->add_receiver(id, mod.name, std::move(cfg));
                    break;
                }
                default: {
                    ProcessFn fn;
                    if (auto pit = opts.process_models.find(mod.process_model); pit != opts.process_models.end()) fn = pit->second;
                    mi = mod.kind == model::ModuleKind::Queue ? net->add_queue(id, mod.name, fn) : net->add_processor(id, mod.name, fn);
                    break;
                }
            }
            mod_ids[mod.name] = mi;
        }
        for (const auto& c : nm.connections) {
            auto si = mod_ids.find(c.src_module);
            auto di = mod_ids.find(c.dst_module);
            if (si == mod_ids.end() || di == mod_ids.end())
                return std::unexpected(Error{"instantiate: node model '" + nm.name + "': connection '" + c.name + "' references an unknown module"});
            if (c.kind == model::ConnKind::Stream) {
                auto r = net->add_stream(id, si->second, static_cast<std::uint32_t>(std::max(0, c.src_index)), di->second,
                                         static_cast<std::uint32_t>(std::max(0, c.dst_index)));
                if (!r) return std::unexpected(Error{"instantiate: connection '" + c.name + "': " + r.error().message});
            } else {
                std::uint32_t dst_index = static_cast<std::uint32_t>(std::max(0, c.dst_index));
                if (c.dst_stat.rfind("instat [", 0) == 0) dst_index = static_cast<std::uint32_t>(std::stoul(c.dst_stat.substr(8)));
                auto r = net->add_statwire(id, si->second, c.src_stat, di->second, dst_index);
                if (!r) return std::unexpected(Error{"instantiate: connection '" + c.name + "': " + r.error().message});
            }
        }
    }

    // links
    std::map<NodeId, std::set<ModuleIndex>> used;
    auto pick_end = [&](NodeId node, const std::string& spec, Medium med) -> Result<Endpoint> {
        Endpoint e;
        std::vector<std::string> names;
        std::size_t pos = 0;
        while (pos <= spec.size() && !spec.empty()) {
            const auto comma = spec.find(',', pos);
            names.push_back(spec.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        for (const auto& nm : names) {
            auto mi = net->find_module(node, nm);
            if (!mi) return std::unexpected(Error{"instantiate: node '" + net->node_name(node) + "' has no module '" + nm + "'"});
            const auto kind = net->module_kind(node, *mi);
            if (kind != ModuleKind::Transmitter && kind != ModuleKind::Receiver)
                return std::unexpected(Error{"instantiate: module '" + nm + "' is not a transmitter or receiver"});
            if (net->module_medium(node, *mi) != med) return std::unexpected(Error{"instantiate: module '" + nm + "' has the wrong medium for its link"});
            if (kind == ModuleKind::Transmitter) e.tx = *mi;
            else e.rx = *mi;
            used[node].insert(*mi);
        }
        // fill the missing side with the first unused transceiver of the medium
        const auto& nm = *node_nm[node];
        for (std::size_t i = 0; i < nm.modules.size() && (!e.tx || !e.rx); ++i) {
            const auto mi = static_cast<ModuleIndex>(i);
            if (used[node].count(mi) || net->module_medium(node, mi) != med) continue;
            const auto k = net->module_kind(node, mi);
            if (!e.tx && k == ModuleKind::Transmitter) {
                e.tx = mi;
                used[node].insert(mi);
            } else if (!e.rx && k == ModuleKind::Receiver) {
                e.rx = mi;
                used[node].insert(mi);
            }
        }
        return e;
    };

    for (const auto& l : m.links) {
        auto lm = link_models.find(l.link_model);
        if (lm == link_models.end()) return std::unexpected(Error{"instantiate: unknown link model '" + l.link_model + "'"});
        const model::LinkModel& model_link = *lm->second;
        Resolver res{sc, model::TargetKind::Link, &l.name, &l.attrs, &model_link.attributes};
        const Medium med = medium_of(model_link.kind);
        auto a_it = node_ids.find(l.a);
        auto b_it = node_ids.find(l.b);
        if (a_it == node_ids.end() || b_it == node_ids.end()) return std::unexpected(Error{"instantiate: link '" + l.name + "' references an unknown node"});
        if (med == Medium::Radio) continue;  // radio has no link object
        auto ea = pick_end(a_it->second, l.a_module, med);
        if (!ea) return std::unexpected(ea.error());
        auto eb = pick_end(b_it->second, l.b_module, med);
        if (!eb) return std::unexpected(eb.error());
        double ber = model_link.error_kind == model::ErrorKind::BitErrorRate ? model_link.error_rate : 0.0;
        set_double(ber, res.get("ber"));
        double rate = model_link.rate_bps;
        set_double(rate, res.get("data rate"));
        double count = 1;
        set_double(count, res.get("channel count"));
        std::string formats = "all formatted,unformatted";
        set_string(formats, res.get("packet formats"));

        if (med == Medium::PointToPoint) {
            PtpLinkConfig cfg;
            cfg.name = l.name;
            cfg.a = LinkEnd{a_it->second, ea->tx, ea->rx};
            cfg.b = LinkEnd{b_it->second, eb->tx, eb->rx};
            bool duplex = true;
            if (const Value* v = res.get("duplex"))
                if (auto b = as_bool(*v)) duplex = *b;
            if (!duplex) cfg.b.tx.reset(), cfg.a.rx.reset();
            if (rate > 0) cfg.data_rate_bps = rate;
            cfg.delay = model_link.delay;
            if (const Value* v = res.get("delay"))
                if (auto d = as_double(*v)) cfg.delay = SimTime::from_seconds(*d);
            if (const Value* v = res.get("distance based"))
                if (auto b = as_bool(*v)) cfg.distance_based = *b;
            set_double(cfg.propagation_speed, res.get("propagation speed"));
            cfg.ber = ber;
            cfg.channel_count = static_cast<std::uint32_t>(std::max(1.0, count));
            cfg.packet_formats = formats;
            auto stage_none = [&](const char* attr) {
                const Value* v = res.get(attr);
                return v && as_string(*v) && *as_string(*v) == "NONE";
            };
            if (stage_none("txdel model")) cfg.pipeline.txdel = nullptr;
            if (stage_none("propdel model")) cfg.pipeline.propdel = nullptr;
            if (stage_none("error model")) cfg.pipeline.error = nullptr;
            if (stage_none("ecc model")) cfg.pipeline.ecc = nullptr;
            auto r = net->add_ptp_link(std::move(cfg));
            if (!r) return std::unexpected(Error{"instantiate: link '" + l.name + "': " + r.error().message});
        } else {
            BusConfig cfg;
            cfg.name = l.name;
            if (rate > 0) cfg.data_rate_bps = rate;
            cfg.delay_s_per_m = model_link.delay.seconds();
            set_double(cfg.delay_s_per_m, res.get("delay"));
            cfg.ber = ber;
            cfg.channel_count = static_cast<std::uint32_t>(std::max(1.0, count));
            cfg.packet_formats = formats;
            auto stage_none = [&](const char* attr) {
                const Value* v = res.get(attr);
                return v && as_string(*v) && *as_string(*v) == "NONE";
            };
            if (stage_none("txdel model")) cfg.pipeline.txdel = nullptr;
            if (stage_none("closure model")) cfg.pipeline.closure = nullptr;
            if (stage_none("propdel model")) cfg.pipeline.propdel = nullptr;
            if (stage_none("coll model")) cfg.pipeline.coll = nullptr;
            if (stage_none("error model")) cfg.pipeline.error = nullptr;
            if (stage_none("ecc model")) cfg.pipeline.ecc = nullptr;
            auto bus = net->add_bus(std::move(cfg));
            if (!bus) return std::unexpected(Error{"instantiate: bus '" + l.name + "': " + bus.error().message});
            TapConfig ta{a_it->second, ea->tx, ea->rx, 0.0};
            TapConfig tb{b_it->second, eb->tx, eb->rx, 0.0};
            set_double(ta.position_m, res.get("a position"));
            set_double(tb.position_m, res.get("b position"));
            if (auto r = net->add_tap(*bus, ta); !r) return std::unexpected(r.error());
            if (auto r = net->add_tap(*bus, tb); !r) return std::unexpected(r.error());
            if (const Value* taps = res.get("taps"); taps && taps->kind == ValueKind::List)
                for (const auto& item : taps->items) {
                    std::string node_name;
                    set_string(node_name, field(item, "node"));
                    auto ni = node_ids.find(node_name);
                    if (ni == node_ids.end()) return std::unexpected(Error{"instantiate: bus '" + l.name + "': tap on unknown node '" + node_name + "'"});
                    std::string modules;
                    set_string(modules, field(item, "modules"));
                    auto e = pick_end(ni->second, modules, Medium::Bus);
                    if (!e) return std::unexpected(e.error());
                    TapConfig t{ni->second, e->tx, e->rx, 0.0};
                    set_double(t.position_m, field(item, "position"));
                    if (auto r = net->add_tap(*bus, t); !r) return std::unexpected(r.error());
                }
        }
    }
    return net;
}

}  // namespace netlab::netmodel
