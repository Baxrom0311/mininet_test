#include "netlab/atm/attributes.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "netlab/atm/processes.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::atm::attr {
namespace {

using process::AttrDef;
using process::AttrValue;
using Symbols = std::vector<std::pair<std::string, double>>;

AttrDef a_int(std::string_view name, std::int64_t v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{v}, std::string(units), std::string(doc), std::move(syms)};
}
AttrDef a_dbl(std::string_view name, double v, std::string_view units, std::string_view doc,
              Symbols syms = {}) {
    return AttrDef{std::string(name), AttrValue{v}, std::string(units), std::string(doc), std::move(syms)};
}
Symbols toggle_symbols() { return {{"Disabled", 0.0}, {"Enabled", 1.0}}; }
Symbols scheme_symbols() {
    return {{std::string(scheme_round_robin), 0.0}, {std::string(scheme_weighted_round_robin), 1.0}};
}

std::optional<double> changed_dbl(process::ObjId obj, std::string_view name, double decl) {
    auto v = process::kp::op_ima_obj_attr_get_dbl(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<std::int32_t> changed_int(process::ObjId obj, std::string_view name, std::int32_t decl) {
    auto v = process::kp::op_ima_obj_attr_get_int32(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}
std::optional<bool> changed_toggle(process::ObjId obj, std::string_view name, bool decl) {
    auto v = process::kp::op_ima_obj_attr_get_toggle(obj, name);
    if (!v || *v == decl) return std::nullopt;
    return *v;
}

// The port queue block, which both models publish because both own a `PortQueueConfig`. The
// thresholds are declared as a percentage of the queue size, which is how the reference states
// them; the struct holds them as fractions.
void push_queue_block(std::vector<AttrDef>& d, const PortQueueConfig& q) {
    d.push_back(a_int(queue_size, q.capacity_cells, "cells",
                      "the port buffer, in cells, shared by every queue on the port. The "
                      "reference's own default is 10000 cells; this port has always used 1000."));
    d.push_back(a_int(queuing_scheme, q.scheme == ServiceScheme::WeightedRoundRobin ? 1 : 0, "",
                      "how the VCs of one service category are served. The reference offers a "
                      "third setting, `Priority Queuing`, which this port does not implement and "
                      "therefore does not declare.",
                      scheme_symbols()));
    d.push_back(a_dbl(efci_threshold, q.thresholds.efci * 100.0, "%Q Size",
                      "occupancy above which a user cell leaving this port has its EFCI bit set; "
                      "100 disables marking. The reference's own default is 50%.",
                      {{"Disabled", 100.0}}));
    d.push_back(a_dbl(clp0_epd_threshold, q.thresholds.clp0_epd * 100.0, "%Q Size",
                      "occupancy at which a whole CLP=0 AAL5 PDU is given up from its first cell. "
                      "The reference states this one against the space below CLP0PPD; here, and "
                      "in every test this module ships, it is a plain fraction of the buffer."));
    d.push_back(a_dbl(clp1_epd_threshold, q.thresholds.clp1_epd * 100.0, "%Q Size",
                      "the same for a CLP=1 PDU, which is given up earlier"));
    d.push_back(a_dbl(clp0_ppd_threshold, q.thresholds.clp0_ppd * 100.0, "%Q Size",
                      "occupancy at which the rest of a CLP=0 PDU that has already lost a cell is "
                      "dropped, keeping the cell that carries the AUU bit. The shipped 100 means "
                      "only a genuinely full buffer starts partial packet discard; the reference's "
                      "own default is 87.5%."));
    d.push_back(a_dbl(clp1_ppd_threshold, q.thresholds.clp1_ppd * 100.0, "%Q Size",
                      "the same for a CLP=1 PDU. The reference's own default is 50%."));
}

void apply_queue_block(process::ObjId module, PortQueueConfig& q, const PortQueueConfig& decl) {
    if (auto v = changed_int(module, queue_size, static_cast<std::int32_t>(decl.capacity_cells))) {
        if (*v > 0) q.capacity_cells = static_cast<std::uint32_t>(*v);
    }
    if (auto v = changed_int(module, queuing_scheme,
                             decl.scheme == ServiceScheme::WeightedRoundRobin ? 1 : 0)) {
        q.scheme = *v == 1 ? ServiceScheme::WeightedRoundRobin : ServiceScheme::RoundRobin;
    }
    const auto pct = [&](std::string_view name, double decl_fraction, double& out) {
        if (auto v = changed_dbl(module, name, decl_fraction * 100.0)) out = *v / 100.0;
    };
    pct(efci_threshold, decl.thresholds.efci, q.thresholds.efci);
    pct(clp0_epd_threshold, decl.thresholds.clp0_epd, q.thresholds.clp0_epd);
    pct(clp1_epd_threshold, decl.thresholds.clp1_epd, q.thresholds.clp1_epd);
    pct(clp0_ppd_threshold, decl.thresholds.clp0_ppd, q.thresholds.clp0_ppd);
    pct(clp1_ppd_threshold, decl.thresholds.clp1_ppd, q.thresholds.clp1_ppd);
}

}  // namespace

const std::vector<AttrDef>& switch_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const SwitchSetup s{};
        std::vector<AttrDef> d;
        d.push_back(a_dbl(vp_lookup_delay, s.delays.vp_lookup.seconds(), "sec",
                          "the delay a cell switched on its virtual path alone is held for before "
                          "it reaches an output queue. At the default of zero no extra event is "
                          "created and the cell is handled on arrival."));
        d.push_back(a_dbl(vc_lookup_delay, s.delays.vc_lookup.seconds(), "sec",
                          "the same for a cell switched on its virtual channel, which the "
                          "reference charges separately because it is the costlier lookup"));
        // The port block is the default for every port of this switch; a scenario that wants one
        // port configured differently from the rest still has to say so through `SwitchSetup`.
        push_queue_block(d, PortQueueConfig{});
        return d;
    }();
    return defs;
}

const std::vector<AttrDef>& uni_attribute_defs() {
    static const std::vector<AttrDef> defs = [] {
        const HostSetup s{};
        std::vector<AttrDef> d;
        push_queue_block(d, s.port.queues);
        d.push_back(a_int(strict_vc_mapping, s.strict_mapping ? 1 : 0, "",
                          "with a strict mapping an SDU whose next hop is in neither the static "
                          "table nor a default connection is dropped; without it the first "
                          "connection is used, which is what a point-to-point PVC wants",
                          toggle_symbols()));
        d.push_back(a_dbl(reassembly_timeout, s.reassembly_timeout.seconds(), "sec",
                          "how long an incomplete AAL5 reassembly context is kept before its "
                          "cells are given up"));
        d.push_back(a_int(aal5_cpcs_uu, s.aal5.cpcs_uu, "",
                          "the CPCS user-to-user octet this host puts in the AAL5 trailer"));
        d.push_back(a_int(aal5_cpi, s.aal5.cpi, "", "the common part indicator octet of the trailer"));
        return d;
    }();
    return defs;
}

void apply_switch_overrides(process::ObjId module, SwitchSetup& setup) {
    const SwitchSetup decl{};
    if (auto v = changed_dbl(module, vp_lookup_delay, decl.delays.vp_lookup.seconds())) {
        setup.delays.vp_lookup = SimTime::from_seconds(*v);
    }
    if (auto v = changed_dbl(module, vc_lookup_delay, decl.delays.vc_lookup.seconds())) {
        setup.delays.vc_lookup = SimTime::from_seconds(*v);
    }
    // The declared port block is the default for every port, so an attribute moved off its
    // default is applied to each of them; one left alone leaves every port's own setting intact.
    for (SwitchPortConfig& p : setup.ports) apply_queue_block(module, p.queues, PortQueueConfig{});
}

void apply_uni_overrides(process::ObjId module, HostSetup& setup) {
    const HostSetup decl{};
    apply_queue_block(module, setup.port.queues, decl.port.queues);
    if (auto v = changed_toggle(module, strict_vc_mapping, decl.strict_mapping)) {
        setup.strict_mapping = *v;
    }
    if (auto v = changed_dbl(module, reassembly_timeout, decl.reassembly_timeout.seconds())) {
        setup.reassembly_timeout = SimTime::from_seconds(*v);
    }
    if (auto v = changed_int(module, aal5_cpcs_uu, static_cast<std::int32_t>(decl.aal5.cpcs_uu))) {
        setup.aal5.cpcs_uu = static_cast<std::uint32_t>(*v);
    }
    if (auto v = changed_int(module, aal5_cpi, static_cast<std::int32_t>(decl.aal5.cpi))) {
        setup.aal5.cpi = static_cast<std::uint32_t>(*v);
    }
}

}  // namespace netlab::atm::attr
