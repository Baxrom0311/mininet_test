// Message assembly and transmission: the per-neighbour unicasts, the MTU-driven splitting, the
// filters, the offset lists and the optional reliable transport
// (sim/docs/spec-eigrp.md sections 7.6, 9.2, 9.4, 11.2, 14.4, 14.5, 19.22).
#include <algorithm>
#include <format>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp {

namespace {

// `eigrp_msg_reply_unreach_dest_tlv_add` (spec 14.2): the infinite-metric answer to a query for a
// prefix we have never heard of.
RouteTlv unreach_tlv(const RouteTlv& query_tlv, Ipv4Address intf_addr) {
    RouteTlv t;
    t.type = kTypeIpInternalRoute;
    t.length = static_cast<std::int32_t>(kInternalRouteTlvSize);
    t.next_hop = intf_addr;
    t.m.delay = 0.0;
    t.m.bandwidth = 0.0;
    t.m.mtu = 0.0;
    t.m.reliability = 0.0;
    t.m.load = kLoadInfinite;
    t.hopcount = 0;
    t.prefix_length = query_tlv.prefix_length;
    t.destination = query_tlv.destination;
    t.cost = kInfiniteMetric;
    return t;
}

// The "route withdrawn" TLV `eigrp_message_send` builds for a destination with no routes left.
RouteTlv withdrawn_tlv(const Destination& d, Ipv4Address intf_addr) {
    RouteTlv t;
    t.type = kTypeIpInternalRoute;
    t.length = static_cast<std::int32_t>(kInternalRouteTlvSize);
    t.next_hop = intf_addr;
    t.m.load = kLoadInfinite;
    t.m.reliability = 0.0;
    t.hopcount = 0;
    t.prefix_length = d.prefix.length();
    t.destination = d.prefix.network();
    t.cost = kInfiniteMetric;
    return t;
}

}  // namespace

// ---- filters and offset lists (spec 7.6, 8.3) -------------------------------------------------

bool AsEngine::filter_rejects(const Interface& intf, const Ipv4Prefix& p, bool inbound) const {
    const std::string& iface_name = inbound ? intf.filter_in : intf.filter_out;
    const std::string& proc_name = inbound ? cfg_.filter_in : cfg_.filter_out;
    for (const std::string* name : {&iface_name, &proc_name}) {
        if (name->empty()) continue;
        const RouteFilter* f = cfg_.filter(*name);
        if (f == nullptr) continue;
        if (!f->permits(p)) return true;
    }
    return false;
}

void AsEngine::offsets_apply(RouteTlv& tlv, const Interface& intf, MetricOffsetDir dir) const {
    // spec 7.6: never raise an already-infinite cost; the interface table is searched before the
    // process table and the first matching row with a non-zero offset wins overall.
    if (tlv.cost == kInfiniteMetric) return;
    for (const OffsetTable* table : {&intf.offsets, &cfg_.offsets}) {
        for (const MetricOffset& entry : table->offsets) {
            if (entry.offset == 0) continue;
            if (entry.direction != dir) continue;
            if (!entry.access_list.empty()) {
                const RouteFilter* f = cfg_.filter(entry.access_list);
                if (f != nullptr && !f->matches(tlv.prefix())) continue;
            }
            // The offset is added to the scaled cost but to the delay only after dividing by
            // 256, so that re-deriving the cost from the components reproduces the same number.
            tlv.m.delay += entry.offset / kMetricCoefficient;
            tlv.cost += entry.offset;
            return;
        }
    }
}

// ---- spec 9.2: one message per neighbour --------------------------------------------------------

int AsEngine::messages_to_neighbors_send(std::int32_t excluded_intf, const Indices& dests, Opcode type,
                                         const Ipv4Address* excluded_neighbour) {
    host_->convergence_event();
    int count = 0;
    for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
        const auto index = static_cast<std::int32_t>(i);
        if (index == excluded_intf) continue;
        const Interface& f = ifaces_.at(index);
        if (!f.eigrp_used) continue;
        // A copy, because sending can change the neighbour records (the RTP queue).
        const std::size_t neighbours = f.neighbours.size();
        for (std::size_t j = 0; j < neighbours; ++j) {
            const Neighbour n = ifaces_.at(index).neighbours[j];
            if (excluded_neighbour != nullptr && n.address == *excluded_neighbour) continue;
            if (type == Opcode::Query && stub_suppresses_query(n)) continue;
            (void)message_send(n, index, dests, std::vector<RouteTlv>{}, type, false);
            // One per neighbour, regardless of how many packets were actually emitted.
            ++count;
        }
    }
    return count;
}

void AsEngine::reply_to_query_send(Ipv4Address src, std::int32_t intf_index, const Indices& replied,
                                   const std::vector<RouteTlv>& unreach) {
    // spec 9.4: the receiving interface's neighbour list is searched for the querier; if it has
    // gone, nothing is sent.
    if (!ifaces_.valid(intf_index)) return;
    const Interface& f = ifaces_.at(intf_index);
    const Neighbour* n = f.neighbour_by_address(src);
    if (n == nullptr) return;
    (void)message_send(*n, intf_index, replied, unreach, Opcode::Reply, false);
}

void AsEngine::delayed_replies_send(Indices replied) {
    // spec 9.4: one Reply per neighbour; destinations keep the order they had in `replied`;
    // interfaces and neighbours are walked in index/list order, so this is deterministic.
    while (!replied.empty()) {
        Indices group;
        group.push_back(replied.front());
        replied.pop_front();
        const auto first = topo_.index_of(group.front());
        if (!first.has_value()) continue;
        const Ipv4Address owed = topo_.at(*first).query_neighbor;
        const bool has_owner = topo_.at(*first).has_query_neighbor;
        bool found = false;
        std::int32_t intf = -1;
        std::size_t nbr = 0;
        if (has_owner) {
            for (std::size_t i = 0; i < ifaces_.num_interfaces() && !found; ++i) {
                const auto index = static_cast<std::int32_t>(i);
                const Interface& f = ifaces_.at(index);
                for (std::size_t j = 0; j < f.neighbours.size(); ++j) {
                    if (f.neighbours[j].address != owed) continue;
                    found = true;
                    intf = index;
                    nbr = j;
                    break;
                }
            }
        }
        // Clear the first destination's owner and sweep the rest of `replied` for destinations
        // owed to the same neighbour, keeping their order.
        auto clear_owner = [this](DestId id) {
            const auto i = topo_.index_of(id);
            if (!i.has_value()) return;
            topo_.at(*i).query_neighbor = Ipv4Address{};
            topo_.at(*i).has_query_neighbor = false;
        };
        if (found || !dev_.opnet_stale_query_neighbor) {
            // 19.9: the reference leaves the field pointing at a dead neighbour when it cannot
            // deliver; by default we clear it whether or not the Reply goes out.
            clear_owner(group.front());
        }
        for (std::size_t k = 0; k < replied.size();) {
            const auto i = topo_.index_of(replied[k]);
            if (i.has_value() && topo_.at(*i).has_query_neighbor && topo_.at(*i).query_neighbor == owed) {
                group.push_back(replied[k]);
                if (found || !dev_.opnet_stale_query_neighbor) clear_owner(replied[k]);
                replied.erase_at(k);
            } else {
                ++k;
            }
        }
        if (!found) continue;  // the querier went down while DUAL ran: nothing is sent
        const Neighbour n = ifaces_.at(intf).neighbours[nbr];
        (void)message_send(n, intf, group, std::vector<RouteTlv>{}, Opcode::Reply, false);
    }
}

void AsEngine::triggered_updates_and_queries_send(const Indices& updated, const Indices& dual) {
    if (!updated.empty()) {
        (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
    }
    if (dual.empty()) return;
    const int q = messages_to_neighbors_send(kInvalidIntfIndex, dual, Opcode::Query, nullptr);
    Indices replied, updated2, deleted;
    for (const DestId id : dual) {
        const auto index = topo_.index_of(id);
        if (!index.has_value()) continue;
        topo_.at(*index).query_count = q;
        if (q == 0) dual_computation_complete(*index, replied, updated2, deleted);
    }
    if (!replied.empty()) delayed_replies_send(replied);
    if (!updated2.empty()) {
        (void)messages_to_neighbors_send(kInvalidIntfIndex, updated2, Opcode::Update, nullptr);
    }
    dest_delete(deleted);
}

// ---- spec 14.4: building the messages for one neighbour -----------------------------------------

int AsEngine::message_send(const Neighbour& n, std::int32_t intf_index, const Indices& dests,
                           const std::vector<RouteTlv>& unreach, Opcode type, bool all_routes) {
    if (!ifaces_.valid(intf_index)) return 0;
    const Interface& f = ifaces_.at(intf_index);
    const std::uint64_t capacity = static_cast<std::uint64_t>(f.mtu) * 8 > kMaxIpHeaderSize * 8 + kPacketHeaderSize
                                       ? static_cast<std::uint64_t>(f.mtu) * 8 - kMaxIpHeaderSize * 8 -
                                             kPacketHeaderSize
                                       : kInternalRouteTlvSize;
    std::int64_t available = static_cast<std::int64_t>(capacity);
    std::vector<RouteTlv> tlvs;
    int messages = 0;
    auto flush = [&] {
        if (tlvs.empty()) return;
        OutMessage m;
        m.opcode = type;
        m.as = as_id();
        m.dest_addr = n.address;
        m.out_intf = intf_index;
        m.multicast = false;
        m.tlvs = std::move(tlvs);
        tlvs.clear();
        pk_send(std::move(m));
        ++messages;
        available = static_cast<std::int64_t>(capacity);
    };

    const std::size_t count = all_routes ? topo_.num_destinations() : dests.size();
    for (std::size_t k = 0; k < count; ++k) {
        std::optional<std::size_t> di;
        if (all_routes) {
            di = k;
        } else {
            di = topo_.index_of(dests[k]);
        }
        if (!di.has_value()) continue;
        const Destination& d = topo_.at(*di);
        if (filter_rejects(f, d.prefix, false)) {
            if (host_->trace_active(trace::acl)) {
                host_->trace(trace::acl,
                             std::format("Outbound filter dropped {}.", d.prefix.to_string()));
            }
            continue;
        }
        if (type == Opcode::Update && !summary_dest_advertise(d, f.intf_addr)) continue;
        if (type == Opcode::Update && !stub_allows_advertise(d)) continue;
        RouteTlv tlv;
        if (!all_routes && d.routes.empty() && (type == Opcode::Reply || type == Opcode::Update)) {
            tlv = withdrawn_tlv(d, f.intf_addr);
        } else if (d.routes.empty()) {
            continue;
        } else {
            const Route& r = d.routes.front();
            tlv.type = kTypeIpInternalRoute;
            tlv.length = static_cast<std::int32_t>(kInternalRouteTlvSize);
            tlv.next_hop = f.intf_addr;
            tlv.destination = d.prefix.network();
            tlv.prefix_length = d.prefix.length();
            tlv.hopcount = r.hopcount;
            tlv.m = r.m;
            tlv.cost = r.cost;
            // spec 11.6 / 12.2 / 19.28: by default a summary is advertised as an internal route
            // whatever its components are, which is what Cisco does and what the reference's own
            // comment claims; the reference's condition instead keeps the external data for an
            // auto summary and strips it for a manual one.
            const bool keep_ext = dev_.opnet_summary_ext_data
                                      ? !dest_is_manual_summary(d.summary_status)
                                      : !d.summary();
            if (r.external() && keep_ext) {
                tlv.ext = r.ext;
                if (dev_.rfc_external_tlv) {
                    tlv.type = kTypeIpExternalRoute;
                    tlv.length = static_cast<std::int32_t>(kExternalRouteTlvSize);
                }
            }
        }
        offsets_apply(tlv, f, MetricOffsetDir::Out);
        const std::uint64_t bits = tlv_bits(tlv, dev_.rfc_external_tlv);
        tlvs.push_back(std::move(tlv));
        available -= static_cast<std::int64_t>(bits);
        // The emit test is "is there room for one more", so a message leaves as soon as the TLV
        // that fills the packet has been added (spec 14.4).
        if (available - static_cast<std::int64_t>(kInternalRouteTlvSize) < 0) flush();
    }
    if (!unreach.empty()) {
        // Built after the known destinations and appended at the tail, which is why the
        // unreachable answers appear last; the reference pops them from the tail of the query's
        // list, so they come out in reverse order (spec 14.2). Unlike the reference (19.21) they
        // obey the same MTU budget as everything else, so a Query for more prefixes than one
        // message can answer is answered in several.
        for (std::size_t k = unreach.size(); k-- > 0;) {
            RouteTlv t = unreach_tlv(unreach[k], f.intf_addr);
            const std::uint64_t bits = tlv_bits(t, dev_.rfc_external_tlv);
            tlvs.push_back(std::move(t));
            available -= static_cast<std::int64_t>(bits);
            if (available - static_cast<std::int64_t>(kInternalRouteTlvSize) < 0) flush();
        }
    }
    flush();
    return messages;
}

void AsEngine::pk_send(OutMessage m) {
    m.total_bits = message_bits(m, dev_.rfc_external_tlv);
    if (dev_.reliable_transport && m.opcode != Opcode::Hello && !m.multicast) {
        if (!ifaces_.valid(m.out_intf)) return;
        Interface& f = ifaces_.at(m.out_intf);
        if (Neighbour* n = f.neighbour_by_address(m.dest_addr); n != nullptr) {
            rtp_enqueue(*n, m.out_intf, std::move(m));
            return;
        }
    }
    ++messages_sent_;
    switch (m.opcode) {
        case Opcode::Hello: ++hellos_sent_; break;
        case Opcode::Update: ++updates_sent_; break;
        case Opcode::Query: ++queries_sent_; break;
        case Opcode::Reply: ++replies_sent_; break;
        default: break;
    }
    host_->stat(AsStat::SentBits, static_cast<double>(m.total_bits));
    host_->stat(AsStat::SentPkts, 1.0);
    if (m.opcode != Opcode::Hello && host_->trace_active(trace::msg)) {
        host_->trace(trace::msg, print_message(m.opcode, m.tlvs));
    }
    host_->send(m);
}

// ---- the optional reliable transport (19.22) -----------------------------------------------------

void AsEngine::rtp_enqueue(Neighbour& n, std::int32_t intf_index, OutMessage m) {
    // RFC 7868 section 5.3: one outstanding packet per neighbour, numbered, retransmitted until
    // acknowledged. The reference models none of this; it is reachable only through the switch.
    n.queue.push_back(std::move(m));
    rtp_send_next(n, intf_index);
}

void AsEngine::rtp_send_next(Neighbour& n, std::int32_t intf_index) {
    if (n.awaiting_ack || n.queue.empty()) return;
    OutMessage next = n.queue.front();
    n.queue.erase(n.queue.begin());
    ++n.last_seq_sent;
    // The sequence and ack ride in the 120-bit header field, which already reserves 32 bits for
    // each, so a reliable Update is exactly the size of an unreliable one. They used to travel in
    // a Parameters TLV plus a Sequence TLV, which added 160 bits per packet to every traffic
    // statistic although the Parameters TLV is Hello-only in the reference format (spec 14.1) and
    // RFC 7868's Sequence TLV carries the conditional-receive address list, which this model has
    // no multicast to gate.
    next.sequence = n.last_seq_sent;
    next.ack = n.last_seq_received;
    next.total_bits = message_bits(next, dev_.rfc_external_tlv);
    n.awaiting_ack = true;
    n.retries = 0;
    n.outstanding = next;  // retained so a timeout can re-emit it
    const auto nbr_index = ifaces_.at(intf_index).neighbour_index(n.address).value_or(0);
    n.retransmit_timer = host_->schedule(host_->now() + SimTime::from_seconds(dev_.rtp_retransmit_timeout),
                                         rtp_code(intf_index, nbr_index));
    ++messages_sent_;
    host_->stat(AsStat::SentBits, static_cast<double>(next.total_bits));
    host_->stat(AsStat::SentPkts, 1.0);
    host_->send(next);
}

void AsEngine::rtp_ack_send(const Neighbour& n, std::int32_t intf_index) {
    // RFC 7868 section 5.3.3: an acknowledgement is a unicast Hello with a non-zero ack field
    // and no sequence number of its own, so it is never itself acknowledged. Without it nothing
    // in this mode ever acknowledged anything, because a Hello does not go through the RTP queue
    // and a data packet only leaves when the protocol has something to say.
    if (!ifaces_.valid(intf_index)) return;
    const Interface& f = ifaces_.at(intf_index);
    OutMessage m;
    m.opcode = Opcode::Hello;
    m.as = as_id();
    m.dest_addr = n.address;
    m.out_intf = intf_index;
    m.multicast = false;
    ParametersTlv p;
    p.value = f.hold_time;
    m.params = p;
    m.ack = n.last_seq_received;
    pk_send(std::move(m));
}

void AsEngine::rtp_ack_received(Neighbour& n, std::int32_t intf_index, std::uint32_t ack) {
    if (!dev_.reliable_transport) return;
    if (!n.awaiting_ack || ack < n.last_seq_sent) return;
    if (n.retransmit_timer.valid()) host_->cancel(n.retransmit_timer);
    n.retransmit_timer = Timer{};
    n.awaiting_ack = false;
    n.outstanding.reset();
    n.retries = 0;
    // The next queued packet goes out in order; it is not re-queued, so the order is kept.
    rtp_send_next(n, intf_index);
}

void AsEngine::rtp_retransmit(int code) {
    if (!dev_.reliable_transport) return;
    const int offset = code - kRtpCodeBase;
    const auto intf_index = static_cast<std::int32_t>(offset / kRtpCodeStride);
    const auto nbr_index = static_cast<std::size_t>(offset % kRtpCodeStride);
    if (!ifaces_.valid(intf_index)) return;
    Interface& f = ifaces_.at(intf_index);
    if (nbr_index >= f.neighbours.size()) return;
    Neighbour& n = f.neighbours[nbr_index];
    if (!n.awaiting_ack) return;
    ++n.retries;
    if (n.retries <= dev_.rtp_max_retries && n.outstanding.has_value()) {
        // RFC 7868 section 5.3: the unacknowledged packet is sent again, unchanged, so the peer
        // sees the same sequence number.
        const OutMessage again = *n.outstanding;
        ++messages_sent_;
        host_->stat(AsStat::SentBits, static_cast<double>(again.total_bits));
        host_->stat(AsStat::SentPkts, 1.0);
        host_->send(again);
    }
    if (n.retries > dev_.rtp_max_retries) {
        // The adjacency is reset after the retry limit, as RFC 7868 requires.
        Indices updated, dual, replied, deleted, summary;
        const bool more = more_neighbors_exist(intf_index, nullptr);
        const Neighbour copy = n;
        down_neighbor_process_many(copy, updated, dual, replied, deleted, summary, more);
        neighbour_remove(intf_index, nbr_index);
        if (!replied.empty()) delayed_replies_send(replied);
        summary_update(summary, deleted);
        // This path has no reference counterpart at all, which is worth stating because the
        // other two `summary_update` + merge pairs do. The reference has no RTP (deviation
        // 19.22): `retrans`, `rtp`, `Acknowl` and `Sequence Number` return zero hits across every
        // .c file of its eigrp tree, so retransmission exhaustion never declares a neighbour down
        // there and there is nothing here to reproduce or deviate from.
        merge_unique(updated, summary);
        triggered_updates_and_queries_send(updated, dual);
        dest_delete(deleted);
        return;
    }
    n.retransmit_timer = host_->schedule(host_->now() + SimTime::from_seconds(dev_.rtp_retransmit_timeout),
                                         rtp_code(intf_index, nbr_index));
}

bool AsEngine::stub_suppresses_query(const Neighbour& n) const {
    // 19.25: inert by default. With `stub_routing` on, a stub neighbour is never queried.
    return dev_.stub_routing && n.stub;
}

bool AsEngine::stub_allows_advertise(const Destination& d) const {
    if (!dev_.stub_routing || !cfg_.stub) return true;
    if ((cfg_.stub_flags & stub_flag::receive_only) != 0) return false;
    if (d.summary()) return (cfg_.stub_flags & stub_flag::summary) != 0;
    const bool connected = !d.routes.empty() && d.routes.front().connected;
    if (connected) return (cfg_.stub_flags & stub_flag::connected) != 0;
    const bool redistributed = !d.routes.empty() && d.routes.front().redistributed();
    if (redistributed) {
        return (cfg_.stub_flags & (stub_flag::static_ | stub_flag::redistributed)) != 0;
    }
    return false;  // a stub router does not advertise routes it learned from EIGRP
}

}  // namespace netlab::eigrp
