#include "netlab/mpls/log.hpp"

#include <format>

namespace netlab::mpls {

namespace {

int severity_of(LogCategory c) {
    switch (c) {
        case LogCategory::Configuration: return 1;
        case LogCategory::Protocol: return 2;
        case LogCategory::Results: return 3;
    }
    return 0;
}

// The three-part shape every message keeps: a headline, a numbered cause block and a numbered
// action block.
std::string body(std::string_view headline, std::string_view block_title,
                 const std::vector<std::string>& causes, const std::vector<std::string>& actions) {
    std::string out(headline);
    if (!causes.empty()) {
        out += std::format("\n{}:", block_title);
        for (std::size_t i = 0; i < causes.size(); ++i) out += std::format("\n{}) {}", i + 1, causes[i]);
    }
    if (!actions.empty()) {
        out += "\nACTION(S):";
        for (std::size_t i = 0; i < actions.size(); ++i) out += std::format("\n{}) {}", i + 1, actions[i]);
    }
    return out;
}

std::string emit(MplsLog& log, std::string text) {
    log.write(text);
    return text;
}

}  // namespace

void MplsLog::open(const LogHandleSpec& spec, std::int32_t limit_override) {
    limit_ = limit_override > 0 ? limit_override : spec.limit;
    auto h = process::kp::op_prg_log_handle_create(severity_of(spec.category), spec.klass, spec.subcategory, limit_);
    if (h) handle_ = *h;
}

bool MplsLog::write(std::string_view text) {
    if (limit_ > 0 && written_ >= static_cast<std::size_t>(limit_)) {
        ++dropped_;
        return false;
    }
    ++written_;
    if (record_) entries_.emplace_back(text);
    if (handle_) (void)process::kp::op_prg_log_entry_write(*handle_, text);
    return true;
}

std::string invalid_binding_object_log_write(MplsLog& log, std::string_view name, ObjectType type) {
    const char* kind = type == ObjectType::MplsC_FEC ? "FEC" : (type == ObjectType::MplsC_Trunk ? "trunk" : "LSP");
    return emit(log, body(std::format("MPLS traffic mapping names a {} that does not exist: {}", kind, name),
                          "ERROR(S)", {"the name in the traffic-mapping row matches no configured object"},
                          {"correct the name, or define the object on the MPLS configuration node",
                           "note that a dummy trunk with the default configuration is installed instead and "
                           "will carry all of this mapping's traffic"}));
}

std::string no_route_found(MplsLog& log, std::string_view node, std::string_view dest, std::string_view lsp) {
    return emit(log, body(std::format("No route from {} to {} for LSP {}", node, dest, lsp), "ERROR(S)",
                          {"the destination is unreachable because of a failure",
                           "the outgoing link has insufficient resources for the requested constraints",
                           "constrained routing is selected but neither OSPF nor IS-IS runs on this router",
                           "the loopback interfaces along the path do not run OSPF or IS-IS"},
                          {"check the failures, the link capacities and the IGP configuration"}));
}

std::string lsp_setup_failed(MplsLog& log, std::string_view node, std::string_view lsp, double next_attempt_time,
                             std::int32_t attempts_left) {
    return emit(log, body(std::format("LSP {} could not be set up at {}", lsp, node), "ERROR(S)",
                          {std::format("the next attempt starts at {:.6g} s and {} retries remain",
                                       next_attempt_time, attempts_left)},
                          {"check the constraints of the LSP and the resources of its configured routes"}));
}

std::string discovery_not_configured(MplsLog& log) {
    return emit(log, body("LDP is needed on this node but its discovery is not configured", "ERROR(S)",
                          {"no LDP discovery start time is set, or link hellos are disabled"},
                          {"set the LDP discovery start time and enable link hellos"}));
}

std::string remote_next_hop_not_supported_log_write(MplsLog& log, std::string_view address) {
    return emit(log, body(std::format("An explicit route names the next hop {}, which is not directly attached",
                                      address),
                          "ERROR(S)", {"this LDP implementation has no adjacency to a next hop that is not "
                                       "directly connected"},
                          {"use a directly connected hop, or make the hop loose"}));
}

std::string per_iface_label_space_not_supported_log_write(MplsLog& log) {
    return emit(log, body("Topology-driven LDP needs a global label space on this node", "ERROR(S)",
                          {"the node is configured for an interface-specific label space, for which no label "
                           "bindings are produced"},
                          {"set the label space allocation of this node to global"}));
}

std::string invalid_label_space_log_write(MplsLog& log) {
    return emit(log, body("The label space of this interface could not be resolved", "ERROR(S)",
                          {"the interface index does not name a label space on this node"},
                          {"check the MPLS interface configuration"}));
}

namespace {

std::string bypass_reason(BypassTunnelErrCode code) {
    switch (code) {
        case BypassTunnelErrCode::MplsC_Not_Nhop_Nnhop:
            return "the merge node is neither the next nor the next-next hop of the protected LSP";
        case BypassTunnelErrCode::MplsC_Not_Nnhop:
            return "the merge node is not the next-next hop, which node protection needs";
        case BypassTunnelErrCode::MplsC_Not_Enough_BW:
            return "the bypass offers less bandwidth than the protected LSP needs";
        case BypassTunnelErrCode::MplsC_Egress_Not_GLA:
            return "the egress of the bypass does not use a global label space";
        case BypassTunnelErrCode::MplsC_Bypass_Does_Not_Exist:
            return "the named bypass tunnel is not in the network";
    }
    return "the bypass is not eligible";
}

}  // namespace

std::string bypass_tunnel_not_eligible(MplsLog& log, std::string_view tunnel, std::string_view lsp,
                                       BypassTunnelErrCode code) {
    return emit(log, body(std::format("Bypass tunnel {} cannot protect LSP {}", tunnel, lsp), "ERROR(S)",
                          {bypass_reason(code)}, {"configure a bypass whose merge node and resources fit the "
                                                  "protected LSP"}));
}

std::string bypass_tunnel_hop_not_eligible(MplsLog& log, std::string_view tunnel, std::string_view lsp,
                                           BypassTunnelErrCode code) {
    return emit(log, body(std::format("A hop of bypass tunnel {} cannot protect LSP {}", tunnel, lsp), "ERROR(S)",
                          {bypass_reason(code)}, {"choose a bypass whose last hop is the next or next-next hop "
                                                  "of the protected LSP"}));
}

std::string bypass_tunnel_bw_not_sufficient(MplsLog& log, std::string_view tunnel, std::string_view lsp) {
    return emit(log, body(std::format("Bypass tunnel {} has too little bandwidth for LSP {}", tunnel, lsp),
                          "ERROR(S)", {"the bypass reserves less bandwidth than the protected LSP"},
                          {"configure a bypass with equal or more bandwidth"}));
}

std::string bypass_tunnel_does_not_exist(MplsLog& log, std::string_view tunnel, std::string_view node) {
    return emit(log, body(std::format("Node {} names bypass tunnel {}, which does not exist", node, tunnel),
                          "ERROR(S)", {"no LSP of that name is configured in the network"},
                          {"create the bypass LSP or correct the name"}));
}

std::string bypass_tunnel_egress_does_not_use_gla(MplsLog& log, std::string_view tunnel, std::string_view lsp) {
    return emit(log, body(std::format("The egress of bypass tunnel {} does not use a global label space, so it "
                                      "cannot protect LSP {}",
                                      tunnel, lsp),
                          "ERROR(S)", {"the merge node uses an interface-specific label space"},
                          {"configure a global label space on that node"}));
}

std::string notify_fast_reroute_with_ldp(MplsLog& log) {
    return emit(log, body("Fast reroute is configured while the dynamic LSPs are signalled with CR-LDP",
                          "WARNING", {"fast reroute protects no LSP in this run"},
                          {"remove the fast-reroute configuration, or set the signalling protocol to RSVP-TE"}));
}

std::string notify_lsp_path_configured_not_found(MplsLog& log, std::string_view lsp) {
    return emit(log, body(std::format("LSP {} names a configured path that does not exist", lsp), "ERROR(S)",
                          {"the path details of the LSP are not configured",
                           "the configured path names on the LSP match no path"},
                          {"configure the path details, or correct the names"}));
}

std::string single_hop_lsp_interference_log_write(MplsLog& log, std::string_view lsp) {
    return emit(log, body(std::format("The single-hop LSP {} interferes with another LSP's label assignment", lsp),
                          "WARNING", {"a single-hop LSP shares a label with an LSP that crosses this node"},
                          {"check the label assignment of the LSPs that end at this node"}));
}

std::string rsvp_log_route_not_found(MplsLog& log, std::string_view address, std::string_view reason) {
    std::vector<std::string> causes{"the route query for this explicit-route hop found nothing"};
    if (!reason.empty()) causes.emplace_back(reason);
    return emit(log, body(std::format("RSVP found no route to {}", address), "ERROR(S)", causes,
                          {"check the IGP, the failures and the constraints of the LSP"}));
}

std::string rsvp_notif_log_higher_max_res_bw_log_write(MplsLog& log, std::string_view iface_name) {
    return emit(log, body(std::format("The maximum reservable bandwidth of {} is above 75 % of the link rate",
                                      iface_name),
                          "WARNING", {"reserving more than 75 % of a link for RSVP leaves little for best-effort "
                                      "traffic"},
                          {"lower the maximum reservable bandwidth of this interface"}));
}

LogShape log_shape(std::string_view b) {
    LogShape s;
    bool in_actions = false;
    std::size_t pos = 0;
    while (pos <= b.size()) {
        const std::size_t nl = b.find('\n', pos);
        std::string_view line = b.substr(pos, nl == std::string_view::npos ? b.size() - pos : nl - pos);
        if (line == "ACTION(S):") {
            in_actions = true;
        } else if (line.size() > 2 && line[1] == ')') {
            if (in_actions) {
                ++s.actions;
            } else {
                ++s.causes;
            }
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return s;
}

}  // namespace netlab::mpls
