// Packet transmission: the unicast path to one neighbour, the adjacency (multicast) path out of
// one interface, the Hello send path and the Hello builder
// (spec-ospf.md sections 5.7, 6.14, 7.2, 8.15).
#include <utility>

#include "netlab/ip/formats.hpp"
#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

double ospf_uniform(rng::Rng* r, double limit) {
    if (r == nullptr || !(limit > 0.0)) return 0.0;
    return rng::uniform_real(*r, 0.0, limit);
}

namespace {

// The ICI `ip_encap_req_v4` replaces the reference model's `inet_encap_req` (spec 6.14, 17.3).
// `src_addr` is left unspecified so that IP picks the outgoing interface's address, as the
// reference model does for v2.
constexpr std::int64_t kSrcUnspecified = -16843010;  // ip_encap's "let IP choose" sentinel

bool install_encap_ici(Ipv4Address dest, std::int32_t out_intf_index) {
    auto ici = op_ici_create(ip::fmt_name::encap_req_v4);
    if (!ici) return false;
    (void)op_ici_attr_set_int64(*ici, "dest_addr", static_cast<std::int64_t>(dest.value()));
    (void)op_ici_attr_set_int64(*ici, "src_addr", kSrcUnspecified);
    (void)op_ici_attr_set_int32(*ici, "out_intf_index", out_intf_index);
    (void)op_ici_attr_set_int32(*ici, "connection_class", kConnectionClass);
    (void)op_ici_attr_set_int32(*ici, "Type of Service", 0);
    (void)op_ici_attr_set_int32(*ici, "TTL", 1);
    (void)op_ici_attr_set_int32(*ici, "version", 4);
    (void)op_ici_attr_set_int32(*ici, "vrf_index", -1);
    return op_ici_install(std::move(*ici)).has_value();
}

SentKind kind_of(MsgType t, bool multicast) {
    switch (t) {
        case MsgType::Hello: return SentKind::Hello;
        case MsgType::DbaseDesc: return SentKind::DbaseDesc;
        case MsgType::LsRequest: return SentKind::LsRequest;
        case MsgType::LsUpdate: return multicast ? SentKind::LsUpdateMulticast : SentKind::LsUpdateUnicast;
        case MsgType::LsAck: return multicast ? SentKind::LsAckMulticast : SentKind::LsAckUnicast;
    }
    return SentKind::Hello;
}

// The one place a packet leaves the module.
void send_to_ip(OspfInterface& intf, packet::Packet pk, Ipv4Address dest, bool multicast, bool rxmt = false) {
    OspfRouter& router = *intf.router;
    OspfModuleData& md = *router.module_data;
    const MsgType type = packet_type(pk).value_or(MsgType::Hello);
    const std::uint64_t bits = pk.size_bits();
    if (!install_encap_ici(dest, intf.interface_num)) {
        (void)op_pk_destroy(pk);
        return;
    }
    if (!op_pk_send(std::move(pk), router.ip_outstrm)) {
        (void)op_ici_install(std::nullopt);
        return;
    }
    (void)op_ici_install(std::nullopt);
    ++md.packets_sent;
    account_sent(router.stats, md.stats, kind_of(type, multicast), bits, rxmt);
}

}  // namespace

void neighbor_message_send(OspfNeighbor& nbr, packet::Packet pk, bool rxmt_message, bool is_retransmission) {
    OspfInterface& intf = *nbr.interface;
    OspfRouter& router = *intf.router;
    OspfModuleData& md = *router.module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    // Spec 6.14: once simulation efficiency has cut in the packet is destroyed, not sent.
    if (efficiency_blocks(md, now)) {
        (void)op_pk_destroy(pk);
        return;
    }
    const MsgType type = packet_type(pk).value_or(MsgType::Hello);
    if (rxmt_message) {
        auto copy = op_pk_copy(pk);
        if (copy) {
            if (nbr.last_message) (void)op_pk_destroy(*nbr.last_message);
            nbr.last_message = std::move(*copy);
        }
        (void)op_ev_cancel_if_pending(nbr.rxmt_timer);
        const double at = now + ospf_uniform(nbr.rng, 1.0) + intf.retransmit_interval;
        auto h = op_intrpt_schedule_call(
            at, 0, [](void* arg) { neighbor_message_rxmt(*static_cast<OspfNeighbor*>(arg)); }, &nbr);
        nbr.rxmt_timer = h.value_or(Evhandle{});
    }
    if (type == MsgType::DbaseDesc) ++nbr.dd_packets_sent;
    if (type == MsgType::LsRequest) ++nbr.ls_request_packets_sent;
    if (ospf_tracing(md, trace_tag::message_send)) {
        ospf_trace(md, trace_tag::message_send,
                   msg::unicast_message_sent(to_string(type), nbr.ip_address.to_string(),
                                             intf.interface_address.to_string()));
    }
    // Spec 6.14: on an unnumbered interface the packet goes to AllSPFRouters instead.
    const bool multicast = intf.intf_unnumbered;
    const Ipv4Address dest = multicast ? all_spf_routers() : nbr.ip_address;
    send_to_ip(intf, std::move(pk), dest, multicast, is_retransmission);
}

void interface_message_adj_send(OspfInterface& intf, packet::Packet pk) {
    OspfModuleData& md = *intf.router->module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    if (efficiency_blocks(md, now)) {
        (void)op_pk_destroy(pk);
        return;
    }
    switch (intf.interface_type) {
        case InterfaceType::NonBroadcast:
        case InterfaceType::PtToMultiPt: {
            // Successive unicasts to every adjacent neighbour (spec 8.15).
            for (const auto& up : intf.neighbors) {
                if (up->state < NeighborState::Exchange) continue;
                auto copy = op_pk_copy(pk);
                if (!copy) continue;
                neighbor_message_send(*up, std::move(*copy), false);
            }
            (void)op_pk_destroy(pk);
            return;
        }
        default: break;
    }
    // Spec 8.15: the test is `DR || Backup`; everything else falls into the AllDRRouters branch.
    const bool to_all_spf = intf.interface_type == InterfaceType::PtToPt ||
                            intf.interface_type == InterfaceType::Manet ||
                            intf.oper_state == InterfaceState::Dr || intf.oper_state == InterfaceState::Backup;
    send_to_ip(intf, std::move(pk), to_all_spf ? all_spf_routers() : all_dr_routers(), true);
}

void interface_hello_message_send(OspfInterface& intf, packet::Packet pk) {
    OspfModuleData& md = *intf.router->module_data;
    const double now = op_sim_time_sec().value_or(0.0);
    if (efficiency_blocks(md, now)) {
        (void)op_pk_destroy(pk);
        return;
    }
    ++intf.hellos_sent;
    switch (intf.interface_type) {
        case InterfaceType::VirtualLink: {
            // A virtual link unicasts its Hello to the remote endpoint (spec 5.7).
            if (intf.neighbors.empty()) {
                (void)op_pk_destroy(pk);
                return;
            }
            send_to_ip(intf, std::move(pk), intf.neighbors.front()->ip_address, false);
            return;
        }
        case InterfaceType::NonBroadcast:
        case InterfaceType::PtToMultiPt: {
            // Successive unicasts to EVERY neighbour on the list, including ones in Down.
            std::size_t n = 0;
            for (const auto& up : intf.neighbors) {
                auto copy = op_pk_copy(pk);
                if (!copy) continue;
                ++n;
                neighbor_message_send(*up, std::move(*copy), false);
            }
            if (ospf_tracing(md, trace_tag::message_hello)) {
                ospf_trace(md, trace_tag::message_hello,
                           msg::hello_successive_unicasts(n, intf.interface_address.to_string()));
            }
            (void)op_pk_destroy(pk);
            return;
        }
        default: break;
    }
    // Spec 5.7: a Hello always goes to AllSPFRouters, whatever the interface state.
    send_to_ip(intf, std::move(pk), all_spf_routers(), true);
}

packet::Packet message_hello_create(OspfInterface& intf) {
    HelloFields f;
    f.hdr.router_id = intf.router->router_id;
    f.hdr.area_id = intf.parent_area != nullptr ? intf.parent_area->area_id : Ipv4Address{};
    f.hdr.ospf_version = intf.ospf_version;
    f.hdr.instance_id = intf.router->instance_id;
    f.network_mask = intf.interface_mask;
    f.hello_interval = intf.hello_interval;
    f.router_priority = intf.router_priority;
    f.dead_interval = intf.router_dead_interval;
    // v2 carries the DR and BDR as INTERFACE addresses (spec 7.2.1).
    f.designated_router = intf.dr_intf_addr;
    f.backup_designated_router = intf.backup_dr_intf_addr;
    const bool normal = intf.parent_area != nullptr && intf.parent_area->normal();
    f.options = normal ? msg_option::kExt : 0;
    // A neighbour is listed iff its state is Init or higher, in neighbour-list order.
    for (const auto& up : intf.neighbors) {
        if (up->state >= NeighborState::Init) f.neighbors.push_back(up->nbr_id);
    }
    auto pk = build_hello(f);
    return pk ? std::move(*pk) : packet::Packet{};
}

}  // namespace netlab::ospf
