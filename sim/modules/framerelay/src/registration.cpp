// CLI registry plug-in: what `netlab info` knows about Frame Relay.
//
// The two process models are registered WITHOUT a `netmodel::ProcessFactory`, on purpose and
// not from laziness: an FSM process model on `netlab::process` is not a
// `netmodel::ProcessBehaviour`, and the adapter between the two does not exist yet (see
// sim/docs/cli.md, "Where an FSM process model plugs in"). So `netlab info` lists the models,
// their attribute interfaces and their statistics, `netlab verify` reports the missing factory
// per module, and `netlab run` refuses to run them - which is the truthful state of affairs and
// is what every other FSM protocol module in this tree is in too. The node and link models
// below are complete: they go into a model file and survive a round trip.
#include <string>
#include <vector>

#include "netlab/cli/registry.hpp"
#include "netlab/framerelay/access.hpp"
#include "netlab/framerelay/builder.hpp"
#include "netlab/framerelay/constants.hpp"
#include "netlab/framerelay/fr_switch.hpp"
#include "netlab/framerelay/stats.hpp"
#include "netlab/process/json.hpp"

namespace {

using netlab::cli::ProcessModelInfo;
using netlab::cli::Registry;
using netlab::cli::StatInfo;
using netlab::model::AttrDef;
using netlab::model::Value;
using netlab::model::ValueKind;

AttrDef number(std::string name, double v, std::string units, std::string doc) {
    AttrDef a = AttrDef::make(std::move(name), ValueKind::Double, Value::real(v));
    a.units = std::move(units);
    a.description = std::move(doc);
    a.promoted = true;
    return a;
}
AttrDef integer(std::string name, std::int64_t v, std::string units, std::string doc) {
    AttrDef a = AttrDef::make(std::move(name), ValueKind::Int, Value::integer(v));
    a.units = std::move(units);
    a.description = std::move(doc);
    a.promoted = true;
    return a;
}

std::vector<StatInfo> pvc_stats() {
    std::vector<StatInfo> v;
    for (std::string_view n : netlab::framerelay::stat_name::pvc_names()) {
        v.push_back(StatInfo{std::string(n), "", "per PVC, dimensioned by the PVC's index"});
    }
    for (std::string_view n : netlab::framerelay::stat_name::global_names()) {
        v.push_back(StatInfo{std::string(n), "", "network-wide"});
    }
    return v;
}

std::vector<StatInfo> switch_stats() {
    std::vector<StatInfo> v;
    v.push_back(StatInfo{std::string(netlab::framerelay::stat_name::kNetworkCongestionStatus), "",
                         "1 while any output buffer of any switch is congested"});
    v.push_back(StatInfo{std::string(netlab::framerelay::stat_name::kResidualErrorRate), "",
                         "frames destroyed over frames sent, by this switch"});
    for (std::string_view n : netlab::framerelay::stat_name::cloud_names()) {
        v.push_back(StatInfo{std::string(n), "", "the cloud view of this switch"});
    }
    return v;
}

netlab::model::NodeModel access_node_model() {
    netlab::model::NodeModel m;
    m.name = "fr_access_node";
    m.description =
        "A frame-relay access device: one fr_access queue module whose stream 0 faces the higher layer and "
        "whose stream p + 1 is port p.";
    netlab::model::Module mod;
    mod.name = "fr";
    mod.kind = netlab::model::ModuleKind::Queue;
    mod.process_model = std::string(netlab::framerelay::kModelAccess);
    m.modules.push_back(mod);
    m.attributes = {integer("Maximum Frame Size", netlab::framerelay::kDefaultMaxFrameOctets, "bytes",
                            "largest frame the network carries"),
                    number("default data rate", netlab::framerelay::kRateT1, "bits/sec", "port line rate")};
    return m;
}

netlab::model::NodeModel switch_node_model() {
    netlab::model::NodeModel m;
    m.name = "fr_switch_node";
    m.description = "A frame-relay switch: one fr_switch queue module with one subqueue per port, port p on stream p.";
    netlab::model::Module mod;
    mod.name = "fr_switch";
    mod.kind = netlab::model::ModuleKind::Queue;
    mod.process_model = std::string(netlab::framerelay::kModelSwitch);
    m.modules.push_back(mod);
    m.attributes = {
        integer("Port Count", 2, "", "ports of this switch"),
        integer("Buffer Capacity (for each subqueue)",
                static_cast<std::int64_t>(netlab::framerelay::kDefaultBufferCapacityBits), "bits",
                "the most one output buffer holds"),
    };
    return m;
}

}  // namespace

void netlab_register_framerelay(Registry& r);

void netlab_register_framerelay(Registry& r) {
    {
        ProcessModelInfo p;
        p.name = std::string(netlab::framerelay::kModelAccess);
        p.provider = "netlab_framerelay";
        p.description =
            "Frame-relay access device: encapsulates higher-layer packets into Q.922 frames on a PVC, enforces "
            "CIR/Bc/Be by policing or shaping, and strips arriving frames.";
        for (const auto& a : netlab::framerelay::FrAccess::table().attributes) {
            AttrDef d = AttrDef::make(a.name, ValueKind::Double, Value::real(0));
            if (const auto* i = std::get_if<std::int64_t>(&a.default_value)) {
                d = AttrDef::make(a.name, ValueKind::Int, Value::integer(*i));
            } else if (const auto* x = std::get_if<double>(&a.default_value)) {
                d = AttrDef::make(a.name, ValueKind::Double, Value::real(*x));
            }
            d.units = a.units;
            d.description = a.doc;
            d.promoted = true;
            p.attributes.push_back(d);
        }
        p.statistics = pvc_stats();
        p.fsm_json = [] { return netlab::process::fsm_to_json(netlab::framerelay::FrAccess::table()); };
        (void)r.add_process_model(std::move(p));
    }
    {
        ProcessModelInfo p;
        p.name = std::string(netlab::framerelay::kModelSwitch);
        p.provider = "netlab_framerelay";
        p.description =
            "Frame-relay switch: translates the DLCI per hop along static PVCs, sets FECN, BECN and DE, and "
            "discards above the buffer thresholds.";
        for (const auto& a : netlab::framerelay::FrSwitch::table().attributes) {
            AttrDef d = AttrDef::make(a.name, ValueKind::Double, Value::real(0));
            if (const auto* i = std::get_if<std::int64_t>(&a.default_value)) {
                d = AttrDef::make(a.name, ValueKind::Int, Value::integer(*i));
            } else if (const auto* x = std::get_if<double>(&a.default_value)) {
                d = AttrDef::make(a.name, ValueKind::Double, Value::real(*x));
            }
            d.units = a.units;
            d.description = a.doc;
            d.promoted = true;
            p.attributes.push_back(d);
        }
        p.statistics = switch_stats();
        p.fsm_json = [] { return netlab::process::fsm_to_json(netlab::framerelay::FrSwitch::table()); };
        (void)r.add_process_model(std::move(p));
    }

    (void)r.add_node_model(netlab::cli::NodeModelInfo{"fr_access_node", "netlab_framerelay",
                                                      "a frame-relay access device", access_node_model});
    (void)r.add_node_model(
        netlab::cli::NodeModelInfo{"fr_switch_node", "netlab_framerelay", "a frame-relay switch", switch_node_model});

    for (const netlab::framerelay::FrLinkType& t : netlab::framerelay::link_types()) {
        const std::string name = t.name;
        const double rate = t.rate_bps;
        (void)r.add_link_model(netlab::cli::LinkModelInfo{
            name, "netlab_framerelay", "frame-relay access link", [name, rate] {
                netlab::model::LinkModel m;
                m.name = name;
                m.kind = netlab::model::LinkKind::PointToPoint;
                m.rate_bps = rate;
                // The reference's FR link models carry a "DLC Identifier" attribute whose
                // default is auto-assign, and leave the propagation delay distance based.
                AttrDef dlci = AttrDef::make("DLC Identifier", ValueKind::Int,
                                             Value::integer(netlab::framerelay::kDlciAutoAssign));
                dlci.description = "the PVC's DLCI on this link; -1 = auto-assign";
                dlci.promoted = true;
                m.attributes.push_back(dlci);
                return m;
            }});
    }
}
