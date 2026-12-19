#include "netlab/ip/forwarding.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

#include "netlab/ip/stats.hpp"

namespace netlab::ip::fwd {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

SimTime now_time() { return op_sim_time().value_or(SimTime{}); }

// A uniform [0,1) draw from the current process's own stream (determinism rule of CONTRACT.md).
double uniform01() { return op_dist_uniform(1.0).value_or(0.0); }

Uniform01 process_uniform() { return Uniform01{[] { return uniform01(); }}; }

void log_line(std::string text) { (void)op_sim_message(text); }

}  // namespace

void register_segment_format(packet::FormatRegistry& reg) {
    if (reg.find(kSegmentFormat) != nullptr) return;
    packet::FormatDef d;
    d.name = std::string(kSegmentFormat);
    d.fields = {packet::FieldDef::packet("payload")};
    (void)reg.add(std::move(d));
}

// ---- routing record plumbing -----------------------------------------------------------------

std::int64_t attach_record(ModuleData& md, packet::Packet& pk) {
    const std::int64_t h = md.records.create();
    auto ici = op_ici_create(fmt_name::rte_ind_v4);
    if (!ici) {
        md.records.destroy(h);
        return -1;
    }
    (void)op_ici_attr_set_int64(*ici, "rte_info_fields", h);
    (void)op_pk_ici_set(pk, std::move(*ici));
    return h;
}

std::int64_t record_handle(const packet::Packet& pk) {
    const packet::Ici* ici = pk.ici();
    if (ici == nullptr) return -1;
    auto v = ici->get_int("rte_info_fields");
    if (!v) return -1;
    return *v;
}

RteInfo* record_of(ModuleData& md, const packet::Packet& pk) { return md.records.get(record_handle(pk)); }

void detach_record(ModuleData& md, packet::Packet& pk, bool keep_record) {
    const std::int64_t h = record_handle(pk);
    if (!keep_record) md.records.destroy(h);
    packet::Packet& p = pk;
    p.clear_ici();
}

std::int64_t copy_record(ModuleData& md, const packet::Packet& from, packet::Packet& to) {
    const RteInfo* src = record_of(md, from);
    const RteInfo snapshot = src != nullptr ? *src : RteInfo{};
    const std::int64_t h = attach_record(md, to);
    if (RteInfo* dst = md.records.get(h); dst != nullptr) *dst = snapshot;
    return h;
}

// ---- statistics ------------------------------------------------------------------------------

void write_rate(const process::Stathandle& h, double v) {
    if (!op_stat_valid(h)) return;
    (void)op_stat_write(h, v);
    (void)op_stat_write(h, 0.0);
}

void discard(ModuleData& md, packet::Packet& pk, DropReason reason) {
    ++md.dropped_packets;
    ++md.drops_by_reason[reason];
    write_rate(md.stats.traffic_dropped, 1.0);
    write_rate(md.stats.traffic_dropped_global, 1.0);
    if (auto d = dgram_get(pk); d && d->dest.is_multicast()) {
        write_rate(md.stats.mcast_dropped_pkts, 1.0);
        write_rate(md.stats.mcast_dropped_bits, static_cast<double>(pk.size_bits()));
    }
    const std::int64_t h = record_handle(pk);
    md.records.destroy(h);
    (void)op_pk_destroy(pk);
}

// ---- packet info -----------------------------------------------------------------------------

PacketInfo packet_info(const packet::Packet& pk, const Dgram& d, std::int32_t incoming_iface) {
    PacketInfo p;
    p.tos = d.tos;
    p.protocol = d.protocol;
    p.src = d.src;
    p.dest = d.dest;
    p.incoming_iface = incoming_iface;
    p.ect = d.ect;
    p.ce = d.ce;
    p.size_bytes = pk.size_bits() / 8;
    // Ports come from the transport header when the payload exposes the conventional field
    // names; a transport that does not is simply unclassifiable by port.
    if (const packet::Packet* payload = pk.payload(); payload != nullptr && payload->format() != nullptr) {
        if (auto v = payload->get_uint("src_port")) p.src_port = static_cast<std::uint32_t>(*v);
        if (auto v = payload->get_uint("dest_port")) p.dest_port = static_cast<std::uint32_t>(*v);
        if (auto v = payload->get_uint("source port")) p.src_port = static_cast<std::uint32_t>(*v);
        if (auto v = payload->get_uint("destination port")) p.dest_port = static_cast<std::uint32_t>(*v);
    }
    return p;
}

SimTime cpu_service_time(const ModuleData& md, const packet::Packet& pk, bool labeled) {
    const ProcessingInfo& pi = md.processing;
    if (pi.forwarding_rate < 0) return SimTime{};  // Efficiency Mode
    if (labeled && pi.switching_rate > 0) return SimTime::from_seconds(1.0 / pi.switching_rate);
    if (pi.forwarding_rate <= 0) return SimTime{};
    if (pi.rate_in_packets) return SimTime::from_seconds(1.0 / pi.forwarding_rate);
    return SimTime::from_seconds(static_cast<double>(pk.size_bits()) / pi.forwarding_rate);
}

bool link_transmits(const ModuleData& md, std::int32_t iface) {
    if (!md.ifaces.valid(iface)) return true;  // logical/pseudo interfaces have no link
    return md.ifaces.at(iface).link_up;
}

// ---- destination resolution (spec 9) ----------------------------------------------------------

namespace {

// Spec 9.3 step 3: the matched route is Direct or Local.
void direct_connected_handle(ModuleData& md, const Dgram& d, RteInfo& rec, std::int32_t out_iface) {
    const AddressRange* range = md.ifaces.range_containing(out_iface, d.dest);
    const Iface& f = md.ifaces.at(out_iface);
    if (md.ifaces.by_address(d.dest) != kIfaceInvalid) {
        if (rec.force_fwd && rec.from_higher_layer) {
            rec.next_hop = d.dest;
            rec.out_iface = out_iface;
        } else {
            rec.higher_layer = true;
        }
        return;
    }
    if (range != nullptr && range->is_subnet_broadcast(d.dest)) {
        rec.broadcast = true;
        rec.dest_type = PktDestType::Broadcast;
        rec.next_hop = d.dest;
        rec.out_iface = out_iface;
        if (!rec.from_higher_layer) rec.higher_layer = true;
        return;
    }
    if (!rec.from_higher_layer && !md.gateway) {
        rec.destroy_pkt = true;
        rec.drop = DropReason::DroppedOnNonRoutingNode;
        return;
    }
    if (f.is_loopback()) {
        rec.destroy_pkt = true;
        rec.drop = DropReason::ForwardingInterfaceLoopback;
        return;
    }
    rec.next_hop = d.dest;
    rec.out_iface = out_iface;
}

void host_higher_layer_dest_get(ModuleData& md, const Dgram& d, RteInfo& rec) {
    if (d.dest.is_limited_broadcast()) {
        rec.broadcast = true;
        rec.dest_type = PktDestType::Broadcast;
        rec.out_iface = kIfaceAll;
        rec.next_hop = d.dest;
        return;
    }
    const std::int32_t local = md.ifaces.containing(d.dest);
    if (local != kIfaceInvalid) {
        direct_connected_handle(md, d, rec, local);
        return;
    }
    if (md.host_default_route.has_value()) {
        rec.next_hop = md.host_default_route->addr;
        rec.out_iface = md.host_default_route->port.iface;
        rec.route_proto = RouteProto::Default;
        return;
    }
    rec.destroy_pkt = true;
    rec.drop = DropReason::NoRouteToDestinationHost;
}

void host_lower_layer_dest_get(ModuleData& md, const Dgram& d, RteInfo& rec) {
    if (d.dest.is_limited_broadcast()) {
        rec.broadcast = true;
        rec.higher_layer = true;
        rec.dest_type = PktDestType::Broadcast;
        rec.out_iface = rec.iface_index;
        return;
    }
    const std::int32_t local = md.ifaces.containing(d.dest);
    if (local != kIfaceInvalid) {
        direct_connected_handle(md, d, rec, local);
        return;
    }
    rec.destroy_pkt = true;
    rec.drop = DropReason::DroppedOnNonRoutingNode;
}

void gateway_dest_get(ModuleData& md, const Dgram& d, RteInfo& rec) {
    if (d.dest.is_limited_broadcast()) {
        rec.broadcast = true;
        rec.dest_type = PktDestType::Broadcast;
        if (rec.from_higher_layer) {
            rec.out_iface = kIfaceAll;
        } else {
            rec.higher_layer = true;
            rec.out_iface = rec.iface_index;
        }
        rec.next_hop = d.dest;
        return;
    }
    // A packet to one of our own addresses is accepted through the /32 Local route even when a
    // covering prefix has a more specific route (spec 9.3 note).
    const LookupResult lr = md.fib.lookup(d.dest, process_uniform(), false, d.src);
    if (!lr.found) {
        if (!md.gateway && md.host_default_route.has_value()) {
            // A passive-RIP host falls back to its default route.
            rec.next_hop = md.host_default_route->addr;
            rec.out_iface = md.host_default_route->port.iface;
            rec.route_proto = RouteProto::Default;
            return;
        }
        rec.destroy_pkt = true;
        rec.drop = DropReason::NoRouteToDestination;
        return;
    }
    rec.route_proto = lr.proto;
    if (lr.port.iface == kIfaceNull0) {
        rec.destroy_pkt = true;
        rec.drop = DropReason::Null0NextHop;
        return;
    }
    if (is_connected_proto(lr.proto) && md.ifaces.valid(lr.port.iface)) {
        direct_connected_handle(md, d, rec, lr.port.iface);
        return;
    }
    if (!md.ifaces.valid(lr.port.iface)) {
        rec.destroy_pkt = true;
        rec.drop = DropReason::InvalidOutputInterface;
        return;
    }
    rec.next_hop = lr.next_hop;
    rec.out_iface = lr.port.iface;
    rec.out_minor_port = lr.port.minor_port;
}

}  // namespace

netaddr::Ipv4Address src_address_determine(const ModuleData& md, const RteInfo& rec) {
    if (md.ifaces.valid(rec.out_iface)) {
        const Iface& f = md.ifaces.at(rec.out_iface);
        if (f.has_address) return f.primary.addr;
    }
    // Delivered back to the same node without ever leaving: the source becomes the destination.
    return rec.dest;
}

void datagram_dest_get(ModuleData& md, const Dgram& d, RteInfo& rec) {
    rec.dest = d.dest;
    if (d.dest.is_multicast()) {
        rec.dest_type = PktDestType::Multicast;
        // Multicast routing is out of scope (spec 0). What IS modelled is per-interface group
        // membership, the mechanism the real model uses as well: ip_rte_default_mcast_addr_register
        // registers 224.0.0.1 on every multicast-enabled interface and 224.0.0.2 / 224.0.0.13 in
        // addition on a multicast router, and a routing protocol registers its own group the same
        // way (224.0.0.5/6 OSPF, 224.0.0.9 RIPv2, 224.0.0.10 EIGRP). A datagram from below whose
        // group the receiving interface joined is delivered upward; a group nobody joined is
        // refused, and a multicast datagram from above is refused as before.
        const auto joined = md.mcast_groups.find(rec.iface_index);
        if (!rec.from_higher_layer && joined != md.mcast_groups.end() &&
            std::find(joined->second.begin(), joined->second.end(), d.dest) != joined->second.end()) {
            rec.higher_layer = true;
            rec.out_iface = rec.iface_index;
            rec.next_hop = d.dest;
            return;
        }
        rec.destroy_pkt = true;
        rec.drop = DropReason::RoutingBlackhole;
        return;
    }
    if (d.dest.is_limited_broadcast()) rec.dest_type = PktDestType::Broadcast;
    const bool host_rules = !md.gateway && !md.passive_rip;
    if (host_rules) {
        if (rec.from_higher_layer) {
            host_higher_layer_dest_get(md, d, rec);
        } else {
            host_lower_layer_dest_get(md, d, rec);
        }
        return;
    }
    gateway_dest_get(md, d, rec);
}

// ---- arrival pipeline (spec 8) ----------------------------------------------------------------

ArrivalResult packet_arrival(ModuleData& md, packet::Packet& pk, std::int32_t instrm) {
    if (!is_dgram(pk)) {
        discard(md, pk, DropReason::NonIpPacket);
        return ArrivalResult::Dropped;
    }
    auto maybe = dgram_get(pk);
    if (!maybe) {
        discard(md, pk, DropReason::NonIpPacket);
        return ArrivalResult::Dropped;
    }
    Dgram d = *maybe;
    const bool from_higher = instrm == md.instrm_from_ip_encap || instrm == kPortNumInvalid;

    std::int32_t forced_out_iface = kIfaceInvalid;
    std::int32_t in_iface = kIfaceInvalid;
    if (!from_higher) {
        in_iface = md.ifaces.by_in_stream(instrm);
        if (in_iface == kIfaceInvalid) {
            discard(md, pk, DropReason::MinorPortUnknown);
            return ArrivalResult::Dropped;
        }
        // Strip the PPP header a dumb point-to-point interface added on the way out (spec 10.3).
        if (md.ifaces.at(in_iface).adds_ppp_header()) {
            const std::uint64_t own = pk.own_size_bits();
            if (own >= kPppHeaderBits) pk.set_abstract_size(own - kPppHeaderBits);
        }
    }

    const std::int64_t handle = attach_record(md, pk);
    RteInfo* recp = md.records.get(handle);
    if (recp == nullptr) {
        (void)op_pk_destroy(pk);
        return ArrivalResult::Dropped;
    }
    RteInfo& rec = *recp;
    rec.in_strm = instrm;
    rec.from_higher_layer = from_higher;
    rec.insertion_time = now_time();
    rec.processed = false;

    if (from_higher) {
        if (d.ident == 0 && d.protocol != proto::background) {
            d.ident = ++md.dgram_id;
        }
        rec.iface_index = md.ifaces.first_loopback();
        rec.in_iface_name = "Local";
        rec.force_fwd = md.lan_node;
        // Spec 8 step 9: an `ip_rte_req_v4` ICI installed by the higher layer names the output
        // interface this datagram must leave by (a routing protocol sending a hello out one
        // named interface, or an IS-IS PDU).
        if (const packet::Ici* req = op_intrpt_ici().value_or(nullptr);
            req != nullptr && req->format() != nullptr && req->format()->name() == fmt_name::rte_req_v4) {
            if (auto v = req->get_int("out_intf_index")) {
                forced_out_iface = static_cast<std::int32_t>(*v);
            }
        }
        // The source node keeps the handle of its own hop statistic in the header so that the
        // destination can write it (spec 11 step 3).
        if (d.src_hops_module == kInvalidObjId &&
            !proto::is_routing_packet_ext(d.protocol, d.connection_class) &&
            d.protocol != proto::background) {
            d.src_hops_module = md.module;
        }
    } else {
        const Iface& f = md.ifaces.at(in_iface);
        // A shutdown interface, or one whose link has failed, accepts nothing. OPNET relies on
        // the kernel not delivering over a failed link; our streams have no link object, so the
        // check lives here (deviation 20.25).
        if (f.status == IfaceStatus::Shutdown || !f.link_up) {
            (void)dgram_set(pk, d);
            discard(md, pk, DropReason::ShutdownInterface);
            return ArrivalResult::Dropped;
        }
        if (!f.has_address) {
            (void)dgram_set(pk, d);
            discard(md, pk, DropReason::NoIpAddressInterface);
            return ArrivalResult::Dropped;
        }
        rec.iface_received = f.primary.addr;
        rec.major_port = f.addr_index;
        rec.iface_index = in_iface;
        rec.minor_port_received = kMinorPortPhysical;
        rec.in_mtu = f.mtu;
        rec.in_load = f.load_bps;
        rec.in_speed = f.link_bandwidth;
        rec.in_reliability = f.reliability;
        rec.slot_index = 1;
        rec.in_iface_name = f.name;
        // Inbound CAR policing happens before routing and before the received statistics.
        auto car = md.car_in.find(in_iface);
        if (car != md.car_in.end()) {
            PacketInfo pi = packet_info(pk, d, in_iface);
            if (car->second.apply(pi, now_time()) == CarVerdict::Drop) {
                write_rate(md.stats.car_in_pkts, 1.0);
                write_rate(md.stats.car_in_bits, static_cast<double>(pk.size_bits()));
                (void)dgram_set(pk, d);
                discard(md, pk, DropReason::CarPolicyViolation);
                return ArrivalResult::Dropped;
            }
            d.tos = pi.tos;  // an inbound marking action may have rewritten the ToS byte
        }
    }

    // TTL default (spec 8 step 10).
    if (d.ttl == kTtlUnset) d.ttl = kDefaultTtl;

    if (forced_out_iface != kIfaceInvalid) {
        // Spec 8 step 13: the lookup is bypassed, the next hop is the destination itself and the
        // broadcast flag is set when the destination is the broadcast address of that
        // interface's range (index -1 means "all interfaces", spec 9.1/9.4).
        rec.dest = d.dest;
        rec.next_hop = d.dest;
        if (forced_out_iface == kIfaceAll) {
            rec.out_iface = kIfaceAll;
            rec.broadcast = true;
            rec.dest_type = PktDestType::Broadcast;
        } else if (!md.ifaces.valid(forced_out_iface)) {
            (void)dgram_set(pk, d);
            discard(md, pk, DropReason::InvalidOutputInterface);
            return ArrivalResult::Dropped;
        } else {
            rec.out_iface = forced_out_iface;
            rec.out_minor_port = 0;
            const AddressRange* range = md.ifaces.range_containing(forced_out_iface, d.dest);
            if (d.dest.is_limited_broadcast() || (range != nullptr && range->is_subnet_broadcast(d.dest))) {
                rec.broadcast = true;
                rec.dest_type = PktDestType::Broadcast;
            } else if (d.dest.is_multicast()) {
                // A link-local multicast datagram a routing protocol asked to leave by one named
                // interface: the lookup is bypassed, but the kind is still multicast.
                rec.dest_type = PktDestType::Multicast;
            }
        }
    } else {
        datagram_dest_get(md, d, rec);
    }

    if (rec.destroy_pkt) {
        const DropReason reason = rec.drop == DropReason::None ? DropReason::RoutingBlackhole : rec.drop;
        (void)dgram_set(pk, d);
        if (reason == DropReason::NoRouteToDestination || reason == DropReason::NoRouteToDestinationHost) {
            (void)icmp_error_send(md, pk, icmp::msg_dest_unreachable, icmp::code_host_unreachable);
        }
        discard(md, pk, reason);
        return ArrivalResult::Dropped;
    }

    // Received statistics: only now, and only for packets from below (spec 8 step 19).
    if (!from_higher) {
        write_rate(md.stats.traffic_received, 1.0);
        if (rec.dest_type == PktDestType::Broadcast) write_rate(md.stats.bcast_received, 1.0);
        if (rec.dest_type == PktDestType::Multicast) write_rate(md.stats.mcast_received, 1.0);
    }

    if (md.ifaces.valid(rec.out_iface) && md.ifaces.at(rec.out_iface).status == IfaceStatus::Shutdown) {
        (void)dgram_set(pk, d);
        discard(md, pk, DropReason::RejectedAtShutdownInterface);
        return ArrivalResult::Dropped;
    }

    // Record-route option: one hop per forwarding decision (spec 10.4).
    if (d.options_set && md.ifaces.valid(rec.out_iface)) {
        rec.record_route.push_back(md.ifaces.at(rec.out_iface).primary.addr);
    }

    if (md.ifaces.valid(rec.out_iface)) {
        const Iface& of = md.ifaces.at(rec.out_iface);
        rec.out_mtu = of.mtu;
        rec.out_speed = of.link_bandwidth;
        rec.out_iface_type = of.type;
        rec.out_strm = of.out_strm;
    }
    (void)dgram_set(pk, d);
    return ArrivalResult::Accepted;
}

// ---- send decision (spec 8.2 / 8.3 / 9.4) ------------------------------------------------------

namespace {

void interface_forward_direct(ModuleData& md, packet::Packet pk);

void broadcast_procedure(ModuleData& md, packet::Packet pk) {
    RteInfo* rec = record_of(md, pk);
    auto maybe = dgram_get(pk);
    if (rec == nullptr || !maybe) {
        (void)op_pk_destroy(pk);
        return;
    }
    Dgram d = *maybe;
    if (rec->out_iface == kIfaceAll) {
        // Only an unset TTL is filled in; an all-interfaces broadcast whose TTL the higher layer
        // chose keeps it (the clamp belongs to the subnet-directed branch below, spec 9.4).
        if (d.ttl == kTtlUnset) d.ttl = 1;
        (void)dgram_set(pk, d);
        for (std::size_t k = 0; k < md.ifaces.size(); ++k) {
            const auto index = static_cast<std::int32_t>(k);
            const Iface& f = md.ifaces.at(index);
            if (f.is_loopback() || f.status != IfaceStatus::Active || !f.has_address) continue;
            if (f.out_strm == kPortNumInvalid) continue;
            auto copy = op_pk_copy(pk);
            if (!copy) continue;
            copy->clear_ici();
            const std::int64_t h = copy_record(md, pk, *copy);
            RteInfo* cr = md.records.get(h);
            if (cr == nullptr) {
                (void)op_pk_destroy(*copy);
                continue;
            }
            Dgram cd = d;
            if (cd.src.is_unspecified()) cd.src = f.primary.addr;
            cr->next_hop = f.primary.prefix.broadcast();
            cr->out_iface = index;
            cr->out_strm = f.out_strm;
            cr->out_mtu = f.mtu;
            cr->out_speed = f.link_bandwidth;
            cr->out_iface_type = f.type;
            cr->broadcast = false;  // the copy is forwarded, not re-broadcast
            cr->higher_layer = false;
            cr->dest_type = PktDestType::Broadcast;
            if (cd.options_set) cr->record_route.push_back(f.primary.addr);
            (void)dgram_set(*copy, cd);
            interface_forward_direct(md, std::move(*copy));
        }
        const std::int64_t h = record_handle(pk);
        md.records.destroy(h);
        (void)op_pk_destroy(pk);
        return;
    }
    // A subnet-directed broadcast: locally generated gets TTL 1, a forwarded one is clamped to 2
    // so that after the decrement in 8.3 it arrives with TTL 1 and cannot be re-forwarded.
    if (rec->from_higher_layer) {
        d.ttl = 1;
    } else if (d.ttl > 2) {
        d.ttl = 2;
    }
    if (d.src.is_unspecified()) d.src = src_address_determine(md, *rec);
    (void)dgram_set(pk, d);
    interface_forward_direct(md, std::move(pk));
}

void interface_forward_direct(ModuleData& md, packet::Packet pk) {
    RteInfo* rec = record_of(md, pk);
    auto maybe = dgram_get(pk);
    if (rec == nullptr || !maybe) {
        (void)op_pk_destroy(pk);
        return;
    }
    Dgram d = *maybe;
    if (!rec->from_higher_layer && !rec->higher_layer) {
        // Tested BEFORE the decrement and with a non-strict comparison: a header that arrives
        // with a TTL of 1 or less has nothing left to spend, and `== 0` after the decrement let
        // every value below 0 circulate for ever (and eventually overflow the counter).
        if (d.ttl <= 1) {
            (void)dgram_set(pk, d);
            log_line(std::format("{}: discarding packet with expired TTL, destination {}", md.node_name,
                                 d.dest.to_string()));
            (void)icmp_error_send(md, pk, icmp::msg_time_exceeded, icmp::code_ttl_exceeded);
            discard(md, pk, DropReason::RoutingLoop);
            return;
        }
        d.ttl -= 1;
    }
    if (rec->from_higher_layer && d.src.is_unspecified()) d.src = src_address_determine(md, *rec);
    if (md.ifaces.valid(rec->out_iface)) {
        const Iface& of = md.ifaces.at(rec->out_iface);
        if (of.status == IfaceStatus::Unconnected) {
            (void)dgram_set(pk, d);
            discard(md, pk, DropReason::OutputInterfaceUnconnected);
            return;
        }
    }
    d.next_addr = rec->next_hop;
    (void)dgram_set(pk, d);
    ++md.forwarded_packets;
    fragment_and_send(md, std::move(pk));
}

}  // namespace

void packet_send(ModuleData& md, packet::Packet pk) {
    RteInfo* rec = record_of(md, pk);
    if (rec == nullptr) {
        (void)op_pk_destroy(pk);
        return;
    }
    if (rec->destroy_pkt) {
        const DropReason reason = rec->drop == DropReason::None ? DropReason::RoutingBlackhole : rec->drop;
        discard(md, pk, reason);
        return;
    }
    if (rec->higher_layer) {
        auto d = dgram_get(pk);
        // A remote directed broadcast is both delivered up and forwarded (spec 8.2, RFC 919 6).
        if (rec->broadcast && d && !d->dest.is_limited_broadcast() && md.ifaces.valid(rec->out_iface) &&
            rec->out_iface != rec->iface_index) {
            auto copy = op_pk_copy(pk);
            if (copy) {
                copy->clear_ici();
                const std::int64_t h = copy_record(md, pk, *copy);
                if (RteInfo* cr = md.records.get(h); cr != nullptr) {
                    const Iface& of = md.ifaces.at(rec->out_iface);
                    cr->higher_layer = false;
                    cr->broadcast = false;
                    cr->out_strm = of.out_strm;
                    cr->out_mtu = of.mtu;
                    cr->out_speed = of.link_bandwidth;
                    cr->out_iface_type = of.type;
                    interface_forward_direct(md, std::move(*copy));
                } else {
                    (void)op_pk_destroy(*copy);
                }
            }
        }
        // Hand the packet up (spec 11; see the note on deliver_to_higher_layer).
        deliver_to_higher_layer(md, std::move(pk));
        return;
    }
    if (rec->broadcast) {
        broadcast_procedure(md, std::move(pk));
        return;
    }
    interface_forward_direct(md, std::move(pk));
}

// ---- fragmentation (spec 10) -------------------------------------------------------------------

namespace {

// Hands one datagram (or fragment) to the interface: statistics, QoS or a plain send.
void frag_send(ModuleData& md, packet::Packet pk) {
    RteInfo* rec = record_of(md, pk);
    auto maybe = dgram_get(pk);
    if (rec == nullptr || !maybe) {
        (void)op_pk_destroy(pk);
        return;
    }
    if (rec->out_strm == kPortNumInvalid) {
        discard(md, pk, DropReason::InvalidOutputAggregate);
        return;
    }
    const Iface* f = md.ifaces.valid(rec->out_iface) ? &md.ifaces.at(rec->out_iface) : nullptr;
    // `IP.Traffic Sent` counts every fragment handed down (spec 10.2).
    write_rate(md.stats.traffic_sent, 1.0);
    const bool queued = f != nullptr && f->qos.scheme != QueueScheme::None &&
                        md.output_ifaces.count(rec->out_iface) != 0;
    if (!queued) {
        if (rec->dest_type == PktDestType::Broadcast) write_rate(md.stats.bcast_sent, 1.0);
        if (rec->dest_type == PktDestType::Multicast) write_rate(md.stats.mcast_sent, 1.0);
    }

    const std::int32_t outstrm = rec->out_strm;
    const bool smart = f != nullptr && f->type == IfaceType::Smart;
    const netaddr::Ipv4Address next = rec->next_hop;
    const std::int32_t minor = rec->out_minor_port;
    const std::int32_t incoming = rec->iface_index;
    const std::int32_t out_iface = rec->out_iface;
    const PktDestType dest_type = rec->dest_type;
    const bool ppp = f != nullptr && f->adds_ppp_header();

    if (queued) {
        auto ici = op_ici_create(fmt_name::qos_info);
        if (!ici) {
            discard(md, pk, DropReason::QueueOverflow);
            return;
        }
        (void)op_ici_attr_set_int64(*ici, "next_addr", static_cast<std::int64_t>(next.value()));
        (void)op_ici_attr_set_dbl(*ici, "arrival_time", now_time().seconds());
        (void)op_ici_attr_set_int32(*ici, "pkt_txtype", static_cast<std::int32_t>(dest_type));
        (void)op_ici_attr_set_int32(*ici, "incoming_iface", incoming);
        (void)op_ici_attr_set_int32(*ici, "minor_port", minor);
        (void)op_ici_attr_set_int32(*ici, "outstrm", outstrm);
        detach_record(md, pk, false);
        (void)op_pk_ici_set(pk, std::move(*ici));
        // The output process receives the packet as the argument of a direct invocation.
        const auto it = md.output_ifaces.find(out_iface);
        packet::Packet handed = std::move(pk);
        ChildArg arg{&handed, kPortNumInvalid};
        (void)op_pro_invoke(it->second, &arg);
        if (handed.valid()) (void)op_pk_destroy(handed);
        return;
    }

    detach_record(md, pk, false);
    if (!link_transmits(md, out_iface)) {
        // The link is down: its transmitter destroys the datagram. `IP.Traffic Sent` has already
        // counted it and no drop statistic is written (deviation 20.25).
        ++md.link_lost_packets;
        (void)op_pk_destroy(pk);
        return;
    }
    if (smart) {
        auto ici = op_ici_create(fmt_name::arp_req_v4);
        if (ici) {
            // This module is IPv4-only, so the family is always v4 and `next_addr v6` stays unset.
            (void)op_ici_attr_set_int32(*ici, arp_attr::next_addr_family, arp_attr::addr_family_v4);
            (void)op_ici_attr_set(*ici, arp_attr::next_addr_v4,
                                  packet::Value{static_cast<std::uint64_t>(next.value())});
            (void)op_ici_attr_set_int32(*ici, "minor_port", minor);
            (void)op_ici_install(std::move(*ici));
        }
        (void)op_pk_send_forced(std::move(pk), outstrm);
        (void)op_ici_install(std::nullopt);
        return;
    }
    if (ppp) pk.set_abstract_size(pk.own_size_bits() + kPppHeaderBits);
    (void)op_pk_send(std::move(pk), outstrm);
}

}  // namespace

void fragment_and_send(ModuleData& md, packet::Packet pk) {
    RteInfo* rec = record_of(md, pk);
    auto maybe = dgram_get(pk);
    if (rec == nullptr || !maybe) {
        (void)op_pk_destroy(pk);
        return;
    }
    Dgram d = *maybe;
    // `IP.Processing Delay` is the time this datagram spent inside IP on this node (spec 10.1).
    if (op_stat_valid(md.stats.processing_delay)) {
        (void)op_stat_write(md.stats.processing_delay, (now_time() - rec->insertion_time).seconds());
    }
    // Outbound CAR policing on the whole datagram.
    if (auto car = md.car_out.find(rec->out_iface); car != md.car_out.end()) {
        PacketInfo pi = packet_info(pk, d, rec->iface_index);
        if (car->second.apply(pi, now_time()) == CarVerdict::Drop) {
            write_rate(md.stats.car_out_pkts, 1.0);
            write_rate(md.stats.car_out_bits, static_cast<double>(pk.size_bits()));
            discard(md, pk, DropReason::CarPolicyViolation);
            return;
        }
        d.tos = pi.tos;
        (void)dgram_set(pk, d);
    }

    const std::uint64_t mtu = rec->out_mtu > 0 ? rec->out_mtu : 1500u;
    const std::uint64_t frag_size = pk.size_bits() / 8;
    if (frag_size <= mtu) {
        frag_send(md, std::move(pk));
        return;
    }
    if (d.df) {
        (void)icmp_error_send(md, pk, icmp::msg_dest_unreachable, icmp::code_frag_needed);
        discard(md, pk, DropReason::DfBitSet);
        return;
    }
    const std::uint64_t header_size = frag_size - d.frag_len;
    if (mtu <= header_size) {
        discard(md, pk, DropReason::DfBitSet);
        return;
    }
    const std::uint64_t per_frag = mtu - header_size;
    const std::uint64_t num_frags = (d.frag_len + per_frag - 1) / per_frag;
    // The payload moves into a segmentation buffer; each fragment carries its share of the bits
    // and a reference to the original payload (see formats.hpp).
    std::optional<packet::Packet> payload = pk.decapsulate();
    std::optional<packet::Packet> inner;
    if (payload && payload->format() != nullptr && payload->format()->name() == kSegmentFormat) {
        // Already a segment: unwrap it so the carried payload travels on unchanged.
        if (auto got = payload->get_packet("payload")) inner = *got;
    } else {
        inner = payload;
    }

    std::uint64_t emitted = 0;
    for (std::uint64_t i = 0; i < num_frags; ++i) {
        const std::uint64_t len = (i + 1 == num_frags) ? (d.frag_len - emitted) : per_frag;
        auto copy = op_pk_copy(pk);
        if (!copy) break;
        copy->clear_ici();
        const std::int64_t h = copy_record(md, pk, *copy);
        RteInfo* cr = md.records.get(h);
        if (cr == nullptr) {
            (void)op_pk_destroy(*copy);
            break;
        }
        Dgram fd = d;
        fd.frag = true;
        fd.frag_len = static_cast<std::uint32_t>(len);
        fd.offset = d.offset + static_cast<std::uint32_t>(emitted);
        (void)dgram_set(*copy, fd);
        copy->set_abstract_size(dgram_own_bits(fd));
        auto seg = op_pk_create_fmt(kSegmentFormat);
        if (seg) {
            if (inner) (void)seg->set_packet("payload", *inner);
            seg->set_abstract_size(len * 8);
            copy->encapsulate(std::move(*seg));
        }
        emitted += len;
        frag_send(md, std::move(*copy));
    }
    const std::int64_t h = record_handle(pk);
    md.records.destroy(h);
    (void)op_pk_destroy(pk);
}

// ---- reassembly (spec 10.5) --------------------------------------------------------------------

void reassembly_timer_arm(ModuleData& md) {
    (void)op_ev_cancel_if_pending(md.reassembly_timer);
    md.reassembly_timer = process::Evhandle{};
    if (md.reassembly.empty()) return;
    SimTime earliest = SimTime::max();
    for (const auto& [key, r] : md.reassembly) {
        (void)key;
        if (r.first_insert < earliest) earliest = r.first_insert;
    }
    if (earliest == SimTime::max()) return;
    const SimTime at = earliest + SimTime::from_seconds(kReassemblyTimeoutSec);
    if (auto h = op_intrpt_schedule_process(md.root, at, kCodeReassemblyFlush)) md.reassembly_timer = *h;
}

std::size_t reassembly_flush(ModuleData& md) {
    const SimTime now = now_time();
    const SimTime limit = SimTime::from_seconds(kReassemblyTimeoutSec);
    std::vector<ReassemblyKey> gone;
    for (auto& [key, r] : md.reassembly) {
        if (now - r.first_insert >= limit) gone.push_back(key);
    }
    for (const ReassemblyKey& key : gone) {
        auto it = md.reassembly.find(key);
        if (it == md.reassembly.end()) continue;
        if (it->second.last.has_value()) {
            md.records.destroy(it->second.last_rte);
            (void)op_pk_destroy(*it->second.last);
        }
        md.reassembly.erase(it);
        ++md.reassembly_timeouts;
    }
    md.reassembly_timer = process::Evhandle{};
    reassembly_timer_arm(md);
    return gone.size();
}

std::optional<packet::Packet> reassemble(ModuleData& md, packet::Packet pk) {
    auto maybe = dgram_get(pk);
    if (!maybe) return pk;
    Dgram d = *maybe;
    if (!d.is_fragment_of_larger()) return pk;

    const ReassemblyKey key{d.src, d.ident, d.protocol};
    Reassembly& r = md.reassembly[key];
    const bool fresh = r.orig_len == 0 && r.have == 0;
    if (fresh) {
        r.orig_len = d.orig_len;
        r.first_insert = now_time();
    }
    r.have += d.frag_len;
    // The reassembled payload goes back into the LAST arriving fragment's datagram (spec 20.19).
    if (r.last.has_value()) {
        md.records.destroy(r.last_rte);
        (void)op_pk_destroy(*r.last);
        r.last.reset();
    }
    if (r.have < r.orig_len) {
        r.last = std::move(pk);
        r.last_rte = record_handle(*r.last);
        if (fresh) reassembly_timer_arm(md);
        return std::nullopt;
    }
    // Complete: restore the payload and the unfragmented header.
    std::optional<packet::Packet> seg = pk.decapsulate();
    std::optional<packet::Packet> inner;
    if (seg && seg->format() != nullptr && seg->format()->name() == kSegmentFormat) {
        if (auto got = seg->get_packet("payload")) inner = *got;
    } else {
        inner = seg;
    }
    d.frag_len = d.orig_len;
    d.offset = 0;
    d.frag = false;
    (void)dgram_set(pk, d);
    pk.set_abstract_size(dgram_own_bits(d));
    if (inner) pk.encapsulate(std::move(*inner));
    md.reassembly.erase(key);
    reassembly_timer_arm(md);
    return pk;
}

// ---- delivery to the higher layer (spec 11) ------------------------------------------------

void deliver_to_higher_layer(ModuleData& md, packet::Packet pk) {
    auto maybe = dgram_get(pk);
    if (!maybe) {
        (void)op_pk_destroy(pk);
        return;
    }
    Dgram d = *maybe;
    // A packet the node sent to itself has no source yet (spec 11 step 2).
    if (d.src.is_unspecified()) {
        d.src = d.dest;
        (void)dgram_set(pk, d);
    }
    // Number of Hops for data packets (spec 11 step 3). OPNET also writes the *source* node's
    // `IP.Number of Hops -->` from here, through a statistic handle carried in the header. That
    // is a write into another module's statistic, which a partitioned run either refuses or
    // races on, so the sample set would depend on the partition count -- forbidden by
    // CONTRACT.md. We therefore write only the destination-local and the global series and
    // leave the source-side one empty (recorded as deviation 20.26 in the spec).
    // The source node already applied the control-traffic predicate when it decided to store
    // its statistic handle, so the presence of the handle is the whole test here.
    if (d.src_hops_module != kInvalidObjId) {
        const double hops = static_cast<double>(kHopStatBase - d.ttl);
        (void)op_stat_write(md.stats.hops_dest, hops);
        (void)op_stat_write(md.stats.hops_global, hops);
    }
    auto whole = reassemble(md, std::move(pk));
    if (!whole) return;  // incomplete
    packet::Packet full = std::move(*whole);
    maybe = dgram_get(full);
    if (!maybe) {
        (void)op_pk_destroy(full);
        return;
    }
    d = *maybe;
    const RteInfo* rec = record_of(md, full);
    ++md.delivered_packets;

    // ICMP demux (spec 11.1).
    if (d.protocol == proto::icmp || d.protocol == proto::icmpv6) {
        if (md.icmp_child.valid()) {
            packet::Packet handed = std::move(full);
            ChildArg arg{&handed, kPortNumInvalid};
            (void)op_pro_invoke(md.icmp_child, &arg);
            if (handed.valid()) {
                detach_record(md, handed, false);
                (void)op_pk_destroy(handed);
            }
            return;
        }
        detach_record(md, full, false);
        (void)op_pk_destroy(full);
        return;
    }

    // End-to-end delay and jitter, per flow, for unicast deliveries only (spec 17.1).
    const bool measurable = rec != nullptr && rec->dest_type == PktDestType::Unicast && !rec->broadcast;
    if (measurable) {
        const double delay = (op_sim_time().value_or(SimTime{}) - full.creation_time()).seconds();
        FlowStats::Flow fresh;
        fresh.src = d.src;
        fresh.dest = d.dest;
        if (md.flows.index_of(d.src, d.dest) < 0 && md.flows.flows.size() < kFlowMaxDimension) {
            // Dimension 0 is the probe, so the first flow is dimension 1.
            const auto dimension = static_cast<std::int32_t>(md.flows.flows.size()) + 1;
            fresh.delay = op_stat_reg(stat_name::ete_delay, dimension, OPC_STAT_LOCAL).value_or(Stathandle{});
            fresh.variation =
                op_stat_reg(stat_name::ete_variation, dimension, OPC_STAT_LOCAL).value_or(Stathandle{});
            (void)op_stat_annotate(fresh.delay,
                                   std::format("{} --> {}", d.src.to_string(), d.dest.to_string()));
        } else if (md.flows.overflow.count == 0) {
            // Past the ceiling every further flow shares the dimension-0 probe.
            md.flows.overflow.delay = md.stats.ete_probe;
            md.flows.overflow.variation = md.stats.ete_var_probe;
        }
        FlowStats::Flow& flow = md.flows.row_for(d.src, d.dest, fresh);
        (void)op_stat_write(flow.delay, delay);
        // Add THEN measure. `ip_dispatch.pr.c:12098-12099` calls `oms_stat_sample_add` and only
        // then `oms_stat_point_deviance_obtain`, which takes the average at
        // `oms_stat_support.ex.c:231` -- so the mean the deviation is measured against INCLUDES
        // this sample. The result is exactly (k-1)/k of the measure-then-add form, and the first
        // sample still writes 0 because there x_1 - m_1 = 0. The reference is inconsistent with
        // itself here: `oms_qm.ex.c` uses the other order for queueing-delay jitter. This is the
        // end-to-end statistic, so it takes the end-to-end dispatcher's order. Finding U2.
        ++flow.count;
        flow.mean += (delay - flow.mean) / static_cast<double>(flow.count);
        (void)op_stat_write(flow.variation, std::abs(delay - flow.mean));
    }

    // Build the indication ICI and send the datagram up to ip_encap.
    //
    // OPNET leaves the `ip_rte_ind_v4` ICI on the packet and lets `ip_encap` read the routing
    // record through the pointer it carries. A record lives in this module's memory, so a
    // neighbouring module may not follow that pointer in a partitioned run; we therefore copy
    // the indication values into the ICI itself (deviation 20.27).
    if (md.outstrm_to_ip_encap == kPortNumInvalid) {
        detach_record(md, full, false);
        (void)op_pk_destroy(full);
        return;
    }
    if (auto ici = op_ici_create(fmt_name::encap_ind_v4)) {
        (void)op_ici_attr_set_int64(*ici, "src_addr", static_cast<std::int64_t>(d.src.value()));
        (void)op_ici_attr_set_int64(*ici, "dest_addr", static_cast<std::int64_t>(d.dest.value()));
        (void)op_ici_attr_set_int32(*ici, "Type of Service", static_cast<std::int32_t>(d.tos));
        (void)op_ici_attr_set_int32(*ici, "congestion_experienced", d.ce ? 1 : 0);
        if (rec != nullptr) {
            (void)op_ici_attr_set_int64(*ici, "interface_received",
                                        static_cast<std::int64_t>(rec->iface_received.value()));
            (void)op_ici_attr_set_int32(*ici, "major_port_received", rec->major_port);
            (void)op_ici_attr_set_int32(*ici, "minor_port_received", rec->minor_port_received);
            (void)op_ici_attr_set_int32(*ici, "incoming_intf_index", rec->iface_index);
            (void)op_ici_attr_set_int32(*ici, "iface_mtu", static_cast<std::int32_t>(rec->in_mtu));
            (void)op_ici_attr_set_dbl(*ici, "iface_load", rec->in_load);
            (void)op_ici_attr_set_dbl(*ici, "iface_speed", rec->in_speed);
            (void)op_ici_attr_set_dbl(*ici, "iface_reliability", rec->in_reliability);
        }
        detach_record(md, full, false);
        (void)op_pk_ici_set(full, std::move(*ici));
    } else {
        detach_record(md, full, false);
    }
    (void)op_pk_send(std::move(full), md.outstrm_to_ip_encap);
}


// ---- ICMP errors (our RFC mode) ----------------------------------------------------------------

bool icmp_error_send(ModuleData& md, const packet::Packet& offending, std::int32_t message_type,
                     std::int32_t code) {
    if (!md.compat.rfc_icmp_errors) return false;
    auto od = dgram_get(offending);
    if (!od) return false;
    // Never answer an ICMP error, a broadcast or a non-first fragment (RFC 1812 4.3.2.7).
    if (od->protocol == proto::icmp) {
        if (auto inner = offending.payload(); inner != nullptr) {
            if (auto m = icmp_get(*inner); m && m->message_type != icmp::msg_echo_request &&
                                               m->message_type != icmp::msg_echo_reply) {
                return false;
            }
        }
    }
    if (od->dest.is_limited_broadcast() || od->dest.is_multicast()) return false;
    if (od->offset != 0) return false;
    // The source must be a real address we can answer.
    if (od->src.is_unspecified()) return false;

    auto icmp_pk = op_pk_create_fmt(fmt_name::icmp);
    if (!icmp_pk) return false;
    IcmpMessage m;
    m.message_type = message_type;
    m.code = code;
    m.orig_src = od->src;
    m.orig_dest = od->dest;
    m.orig_protocol = od->protocol;
    m.orig_ident = od->ident;
    (void)icmp_set(*icmp_pk, m);
    icmp_pk->set_abstract_size(icmp_own_bits(message_type));

    auto dgram = op_pk_create_fmt(fmt_name::dgram_v4);
    if (!dgram) {
        (void)op_pk_destroy(*icmp_pk);
        return false;
    }
    Dgram nd;
    nd.dest = od->src;
    nd.src = netaddr::Ipv4Address::unspecified();  // chosen by the source-address rules
    nd.protocol = proto::icmp;
    nd.ttl = kTtlUnset;
    nd.orig_len = static_cast<std::uint32_t>(icmp_own_bits(message_type) / 8);
    nd.frag_len = nd.orig_len;
    nd.icmp_type = message_type;
    nd.original_size = kIpv4HeaderBits + icmp_own_bits(message_type);
    (void)dgram_set(*dgram, nd);
    dgram->set_abstract_size(dgram_own_bits(nd));
    dgram->encapsulate(std::move(*icmp_pk));
    ++md.icmp_errors_sent;

    // Inject it the way the ICMP child does: through the routing child, input stream -1.
    packet::Packet out = std::move(*dgram);
    if (packet_arrival(md, out, kPortNumInvalid) == ArrivalResult::Accepted) {
        packet_send(md, std::move(out));
    }
    return true;
}

}  // namespace netlab::ip::fwd
