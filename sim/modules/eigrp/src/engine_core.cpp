// Start-up, interface and neighbour handling, the common receive path and the shared helpers
// (sim/docs/spec-eigrp.md sections 3.2, 4.1, 5.1, 5.4, 6, 7.3, 7.4, 17).
#include <algorithm>
#include <cmath>
#include <format>

#include "netlab/eigrp/engine.hpp"

namespace netlab::eigrp {

AsEngine::AsEngine(AsConfig cfg, Deviations dev, AsHost& host)
    : cfg_(std::move(cfg)), dev_(dev), host_(&host) {
    cfg_.k = reduce_mod_256(cfg_.k);
}

bool AsEngine::auto_summary_enabled() const {
    // 19.12: the reference keeps `Auto Summary` in module-wide memory, so with several ASes the
    // last one read wins. We keep it per AS unless the reference's behaviour is asked for.
    if (dev_.opnet_module_wide_auto_summary && module_auto_summary_ != nullptr) return *module_auto_summary_;
    return cfg_.auto_summary;
}

std::size_t AsEngine::route_table_size() const {
    // spec 17.2: `eigrp_route_table_size_get` counts installed successor routes, and makes two
    // exclusions its own comments name -- a summary entry "is not counted", and a route whose
    // cost is infinite is not a route to anywhere. Both bite by default: every summary carries
    // one infinite-cost route and `Auto Summary` is enabled, and a destination driven active by a
    // failure keeps route 0 installed with an infinite cost (19.5).
    std::size_t n = 0;
    for (const Destination& d : topo_.dests()) {
        if (d.summary()) continue;
        const std::size_t count =
            std::min(static_cast<std::size_t>(std::max(d.successor_count, 0)), d.routes.size());
        for (std::size_t i = 0; i < count; ++i) {
            if (d.routes[i].cost != kInfiniteMetric) ++n;
        }
    }
    return n;
}

double AsEngine::metric_compute(const MetricComponents& c) const {
    return netlab::eigrp::metric_compute(c, cfg_.k, dev_);
}

void AsEngine::add_unique(Indices& v, DestId id) {
    if (id == kInvalidDestId) return;
    if (!v.contains(id)) v.push_back(id);
}

void AsEngine::merge_unique(Indices& into, const Indices& from) {
    for (const DestId id : from) add_unique(into, id);
}

void AsEngine::sort_tables() {
    topo_.sort();
}

void AsEngine::write_table_size() {
    // spec 17.2: written only when the statistic is being collected, because counting the routes
    // is expensive.
    if (!host_->stat_collected(AsStat::TableSize)) return;
    host_->stat(AsStat::TableSize, static_cast<double>(route_table_size()));
}

// ---- interface initialisation (spec 3.2 step 7, 16.2) ----------------------------------------

void AsEngine::interfaces_init(const std::vector<IfaceInit>& ifaces, const std::vector<IfaceConfig>& rows,
                               std::vector<std::pair<ConfigLog, AttrKind>>& log) {
    ip_ifaces_ = ifaces;
    ifaces_.resize(ifaces.size());
    // `rows_` is re-keyed by INTERFACE INDEX here, so every later use of it (the metric
    // recomputation of 7.3, the recovery path of 13.4, the manual summaries of 11.5 and the
    // redistribution metric of 12.4) names the row of the interface it is working on. The row an
    // interface takes is found by NAME, as the reference's interface-name lookup table does
    // (spec 13.2); a nameless row is taken by position, which is what a configuration that gives
    // no names means.
    std::vector<const IfaceConfig*> matched(ifaces.size(), nullptr);
    for (std::size_t i = 0; i < ifaces.size(); ++i) {
        for (const IfaceConfig& candidate : rows) {
            if (candidate.name == ifaces[i].name) {
                matched[i] = &candidate;
                break;
            }
        }
        if (matched[i] == nullptr && i < rows.size() && rows[i].name.empty()) matched[i] = &rows[i];
    }
    rows_.assign(ifaces.size(), IfaceConfig{});
    for (std::size_t i = 0; i < ifaces.size(); ++i) {
        if (matched[i] != nullptr) rows_[i] = *matched[i];
    }
    const MetricComponentTable& table =
        metric_table_ != nullptr ? *metric_table_ : MetricComponentTable::shipped();
    for (std::size_t i = 0; i < ifaces.size(); ++i) {
        const IfaceInit& init = ifaces[i];
        const IfaceConfig* row = matched[i];
        Interface& f = ifaces_.at(static_cast<std::int32_t>(i));
        f.name = init.name;
        f.intf_addr = init.addr;
        f.intf_mask = init.prefix.mask();
        f.dest_net = init.prefix;
        f.mtu = init.mtu;
        f.loopback = init.loopback;
        f.link_up = init.link_up;
        // spec 16.2: a loopback is marked as not running EIGRP (so no Hello ever leaves it) and
        // takes the fixed loopback delay, before any other resolution.
        const bool for_this_as =
            row == nullptr || row->ases.empty() ||
            std::find(row->ases.begin(), row->ases.end(), as_id()) != row->ases.end();
        f.eigrp_used = !init.loopback && init.runs_eigrp && for_this_as;
        const ResolvedIface r = resolve_iface(row, as_id(), init.loopback, log);
        f.hello_period = r.hello_period;
        // The reference defends against BOTH encodings of "3 Hello Times". The symbol map carries
        // -1, and `eigrp_intf_info_read` folds that inside the read (eigrp.pr.c:1392-1395), which
        // `resolve_iface` reproduces. A row that reaches the CALLER still holding 0.0 is folded a
        // second time there, by eigrp.pr.c:1557-1559, under a comment saying 0.0 is what selecting
        // that symbol leaves behind. Without this the hold time stays 0, and the damage is at the
        // PEER, not here: a neighbour record carries the hold time the NEIGHBOUR advertised, so
        // this router's own adjacencies survive, but the 0 goes out in the Parameters TLV of
        // every Hello it sends and the peer arms its hold timer from that. Measured: the peer
        // ends the run with zero neighbours. Finding E3.
        //
        // It sits AFTER `resolve_iface` deliberately. The reference's `hello >= hold` warning
        // (eigrp.pr.c:1407-1413, ours at config.cpp:124-126) is written BEFORE the second fold, so
        // a Hold Time of 0 is reported and then corrected; folding inside `resolve_iface` would
        // suppress a log entry the reference writes.
        f.hold_time = r.hold_time == 0.0 ? kDefaultHoldTimeFactor * f.hello_period : r.hold_time;
        f.split_hor_flag = r.split_horizon;
        if (init.loopback) {
            f.delay = kLoopbackIfaceDelay;
        } else if (row != nullptr && row->user_delay >= 0) {
            f.delay = row->user_delay;
        } else {
            const double d = table.delay_from_iface_speed(init.link_bandwidth);
            f.delay = d < 0 ? 0 : d;
        }
        if (row != nullptr) {
            f.filter_in = row->receive_filter;
            f.filter_out = row->send_filter;
            f.offsets = row->offsets;
            if (row->passive) f.hello_period = kPassiveIface;
        }
        // The interface's own metric components, which every accumulation reads (spec 7.2, 7.4).
        Route probe;
        (void)metric_intf_compute(init, row, probe, static_cast<std::int32_t>(i), init.loopback);
        f.metric = probe.m;
    }
}

void AsEngine::passive_ifaces_read(std::vector<std::pair<ConfigLog, AttrKind>>& log) {
    // spec 16.2: an unresolvable name produces the "invalid passive interface name" entry.
    for (const std::string& name : cfg_.passive_interfaces) {
        bool found = false;
        for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
            Interface& f = ifaces_.at(static_cast<std::int32_t>(i));
            if (f.name != name) continue;
            f.hello_period = kPassiveIface;
            found = true;
        }
        if (!found) log.emplace_back(ConfigLog::InvalidPassiveName, AttrKind::HelloInt);
    }
}

double AsEngine::metric_intf_compute(const IfaceInit& ip_iface, const IfaceConfig* row, Route& route,
                                     std::int32_t intf_index, bool loopback) {
    // spec 7.4.
    curr_.delay = ifaces_.valid(intf_index) ? ifaces_.at(intf_index).delay
                                            : (loopback ? kLoopbackIfaceDelay : 0.0);
    if (!loopback) {
        const double kbps = row != nullptr && row->user_bandwidth > 0 ? row->user_bandwidth
                                                                      : ip_iface.link_bandwidth / 1000.0;
        curr_.bandwidth = inverse_bandwidth_from_kbps(kbps);
        curr_.load = row != nullptr && row->user_load >= 0 ? row->user_load : 0.0;
        curr_.reliability = row != nullptr && row->user_reliability >= 0 ? row->user_reliability
                                                                        : ip_iface.reliability * kMaxReliability;
    } else {
        // 1e7 / 8e6 = 1.25, which floors to 1 inside the formula.
        curr_.bandwidth = kBwNormalizationKbps / kLoopbackIfaceBandwidth;
        curr_.load = kMaxLoad;
        curr_.reliability = kMaxReliability;
    }
    curr_.mtu = static_cast<double>(ip_iface.mtu);
    const double metric = metric_compute(curr_);
    route.m = curr_;
    return metric;
}

double AsEngine::intf_metric_update(const IfaceSample& s, std::int32_t intf_index) {
    // spec 7.3: the lazy recomputation that runs on every received EIGRP packet. The returned
    // value is discarded by the caller; the side effect on `curr_` is what matters.
    if (!ifaces_.valid(intf_index)) return kInfiniteMetric;
    Interface& f = ifaces_.at(intf_index);
    const IfaceConfig* row = static_cast<std::size_t>(intf_index) < rows_.size()
                                 ? &rows_[static_cast<std::size_t>(intf_index)]
                                 : nullptr;
    const IfaceInit* init = static_cast<std::size_t>(intf_index) < ip_ifaces_.size()
                                ? &ip_ifaces_[static_cast<std::size_t>(intf_index)]
                                : nullptr;
    curr_.delay = f.delay;
    const double kbps = row != nullptr && row->user_bandwidth > 0
                            ? row->user_bandwidth
                            : (init != nullptr ? init->link_bandwidth / 1000.0 : 0.0);
    curr_.bandwidth = inverse_bandwidth_from_kbps(kbps);
    if (s.valid) {
        curr_.load = s.iface_speed > 0 ? std::floor((s.iface_load / s.iface_speed) * kMaxLoad) : 0.0;
        curr_.reliability = s.iface_reliability * kMaxReliability;
        curr_.mtu = s.iface_mtu;
    } else {
        curr_.load = f.metric.load;
        curr_.reliability = f.metric.reliability;
        curr_.mtu = f.metric.mtu;
    }
    f.metric = curr_;
    return metric_compute(curr_);
}

// ---- connected networks (spec 5.4) ------------------------------------------------------------

void AsEngine::tables_conn_ntwrk_init() {
    for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
        const auto index = static_cast<std::int32_t>(i);
        Interface& f = ifaces_.at(index);
        if (!f.eigrp_used) continue;
        const IfaceInit& init = ip_ifaces_[i];
        const IfaceConfig* row = i < rows_.size() ? &rows_[i] : nullptr;
        std::vector<Ipv4Prefix> prefixes{init.prefix};
        for (const Ipv4Prefix& p : init.secondary) prefixes.push_back(p);
        for (const Ipv4Prefix& p : prefixes) {
            if (topo_.find(p, DestType::Explicit).has_value()) continue;
            Destination d;
            d.prefix = p;
            d.summary_status = SummaryRole::None;
            d.status = DestStatus::Passive;
            Route r;
            r.intf_index = index;
            r.connected = true;
            r.hopcount = 0;
            r.successor_addr = f.intf_addr;
            const double metric = metric_intf_compute(init, row, r, index, f.loopback);
            r.cost = metric;
            // spec 5.4: a directly connected network needs no next hop, so its reported distance
            // is zero -- which is also what keeps the route out of `feasibility_check`'s reach
            // once a learned route for the same prefix sorts above it.
            r.advertised_cost = 0;
            d.fd = metric;
            d.best_cost = metric;
            d.successor_count = 1;
            d.routes.push_back(r);
            (void)topo_.insert_sorted(std::move(d));
        }
    }
}

// ---- neighbour discovery (spec 6) -------------------------------------------------------------

void AsEngine::first_hello_send() {
    // spec 6.1: every EIGRP, non-passive interface sends its first Hello at the same instant and
    // the periodic chain starts from there.
    for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
        const auto index = static_cast<std::int32_t>(i);
        const Interface& f = ifaces_.at(index);
        if (!f.eigrp_used || f.passive()) continue;
        hello_send(index, true);
    }
}

void AsEngine::hello_send(std::int32_t intf_index, bool schedule_next) {
    if (!ifaces_.valid(intf_index)) return;
    Interface& f = ifaces_.at(intf_index);
    if (f.passive()) return;  // the second, defensive check of spec 6.2
    OutMessage m;
    m.opcode = Opcode::Hello;
    m.as = as_id();
    m.dest_addr = Ipv4Address{kAllEigrpRoutersValue};
    m.out_intf = intf_index;
    m.multicast = true;
    ParametersTlv p;
    p.value = f.hold_time;
    if (dev_.stub_routing && cfg_.stub) {
        p.has_stub = true;
        p.stub_flags = cfg_.stub_flags;
    }
    m.params = p;
    // spec 6.2, verified in the reference: the guard really is
    // (stop_time == infinity) || (schedule_next && now + hello_period < stop_time), so with
    // simulation efficiency disabled every Hello re-arms the chain, `schedule_next` or not.
    const SimTime now = host_->now();
    const SimTime next = now + SimTime::from_seconds(f.hello_period);
    if (!stop_time_.has_value() || (schedule_next && next < *stop_time_)) {
        f.hello_timer = host_->schedule(next, hello_code(intf_index));
    }
    if (host_->trace_active(trace::hello)) {
        host_->trace(trace::hello, std::format("Sending an EIGRP Hello message on interface {}.", f.name));
    }
    pk_send(std::move(m));
}

void AsEngine::unicast_hello_send(const Neighbour& n, std::int32_t intf_index) {
    if (!ifaces_.valid(intf_index)) return;
    const Interface& f = ifaces_.at(intf_index);
    if (f.passive()) return;
    OutMessage m;
    m.opcode = Opcode::Hello;
    m.as = as_id();
    m.dest_addr = n.address;
    m.out_intf = intf_index;
    m.multicast = false;
    ParametersTlv p;
    p.value = f.hold_time;
    if (dev_.stub_routing && cfg_.stub) {
        p.has_stub = true;
        p.stub_flags = cfg_.stub_flags;
    }
    m.params = p;
    if (host_->trace_active(trace::hello)) {
        host_->trace(trace::hello,
                     std::format("Sending a unicast EIGRP Hello to {} on interface {}.", n.address.to_string(),
                                 f.name));
    }
    pk_send(std::move(m));
}

void AsEngine::hello_process(Ipv4Address src, std::int32_t intf_index, const ParametersTlv& p) {
    // spec 6.3: three acceptance checks, then refresh or create.
    if (!ifaces_.valid(intf_index)) return;
    Interface& f = ifaces_.at(intf_index);
    if (f.passive()) return;
    if (!f.dest_net.contains(src)) return;
    if (ifaces_.is_local_address(src)) return;
    if (auto index = f.neighbour_index(src)) {
        Neighbour& n = f.neighbours[*index];
        n.hold_time = p.value;  // the neighbour dictates its own hold time
        if (dev_.stub_routing) {
            n.stub = p.has_stub;
            n.stub_flags = p.stub_flags;
        }
        if (n.hold_timer.valid()) host_->cancel(n.hold_timer);
        const SimTime at = host_->now() + SimTime::from_seconds(n.hold_time);
        if (!stop_time_.has_value() || at <= *stop_time_) {
            n.hold_timer = host_->schedule(at, hold_code(intf_index));
        } else {
            n.hold_timer = Timer{};
        }
        if (host_->trace_active(trace::hello)) {
            host_->trace(trace::hello, std::format("Refreshed the hold timer of neighbour {}.", src.to_string()));
        }
        return;
    }
    neighbour_add(src, intf_index, p);
}

void AsEngine::neighbour_add(Ipv4Address src, std::int32_t intf_index, const ParametersTlv& p) {
    // spec 6.3, in the reference's order.
    Interface& f = ifaces_.at(intf_index);
    Neighbour n;
    n.address = src;
    n.hold_time = p.value;
    if (dev_.stub_routing) {
        n.stub = p.has_stub;
        n.stub_flags = p.stub_flags;
    }
    // Not guarded against the stop time, unlike the refresh path (spec 6.3).
    n.hold_timer = host_->schedule(host_->now() + SimTime::from_seconds(n.hold_time), hold_code(intf_index));
    f.neighbours.push_back(n);
    if (host_->trace_active(trace::hello) || host_->trace_active(trace::failure_recovery)) {
        host_->trace(trace::hello,
                     std::format("Discovered EIGRP neighbour {} on interface {}.", src.to_string(), f.name));
    }
    const Neighbour& stored = f.neighbours.back();
    unicast_hello_send(stored, intf_index);
    // A full update: every destination of our route table, filtered and split across the MTU.
    (void)message_send(stored, intf_index, Indices{}, std::vector<RouteTlv>{}, Opcode::Update, true);
    host_->convergence_event();
}

void AsEngine::neighbour_remove(std::int32_t intf_index, std::size_t pos) {
    Interface& f = ifaces_.at(intf_index);
    if (pos >= f.neighbours.size()) return;
    Neighbour& n = f.neighbours[pos];
    if (n.hold_timer.valid()) host_->cancel(n.hold_timer);
    if (n.retransmit_timer.valid()) host_->cancel(n.retransmit_timer);
    if (host_->trace_active(trace::failure_recovery)) {
        host_->trace(trace::failure_recovery,
                     std::format("Removing EIGRP neighbour {} on interface {}.", n.address.to_string(), f.name));
    }
    f.neighbours.erase(f.neighbours.begin() + static_cast<std::ptrdiff_t>(pos));
}

// ---- the common receive path (spec 4.1) -------------------------------------------------------

RxPrepared AsEngine::prepare_receive(RxMessage rx) {
    RxPrepared p;
    p.src_addr = rx.src_addr;
    const std::int32_t intf = ifaces_.by_address(rx.iface_received);
    if (intf < 0) {
        host_->log(LogKind::AsIntfMismatch,
                   std::format("An EIGRP packet for AS {} arrived on interface {}, which is not in this "
                               "AS's interface table.",
                               as_id(), rx.iface_received.to_string()));
        return p;
    }
    Interface& f = ifaces_.at(intf);
    if (!f.eigrp_used) return p;  // discarded without a log
    host_->stat(AsStat::RcvdBits, static_cast<double>(rx.total_bits));
    host_->stat(AsStat::RcvdPkts, 1.0);
    p.intf_index = intf;
    const auto ni = f.neighbour_index(rx.src_addr);
    if (rx.opcode != Opcode::Hello) {
        if (ni.has_value()) {
            // The hold timer is refreshed before the message is parsed, for every opcode but
            // Hello (spec 4.1).
            Neighbour& n = f.neighbours[*ni];
            if (n.hold_timer.valid()) host_->cancel(n.hold_timer);
            const SimTime at = host_->now() + SimTime::from_seconds(n.hold_time);
            if (!stop_time_.has_value() || at <= *stop_time_) {
                n.hold_timer = host_->schedule(at, hold_code(intf));
            } else {
                n.hold_timer = Timer{};
            }
        } else if (!unknown_neighbour_logged_) {
            unknown_neighbour_logged_ = true;
            host_->log(LogKind::MsgFromUnknownNeighbour,
                       std::format("Received {} on interface {} from {}, with which no adjacency exists; "
                                   "the Hello messages were most likely lost.",
                                   opcode_article_name(rx.opcode), f.name, rx.src_addr.to_string()));
        }
    }
    (void)intf_metric_update(rx.sample, intf);
    p.opcode = rx.opcode;
    p.tlvs = std::move(rx.tlvs);
    p.params = rx.params;
    p.have_neighbour = ni.has_value();
    p.neighbour_index = ni.value_or(0);
    if (dev_.reliable_transport && ni.has_value()) {
        // The peer's sequence number is recorded BEFORE the ack is processed, so the next packet
        // out -- which `rtp_ack_received` may send straight away -- acknowledges it. Without
        // this every ack this node emitted was 0, every peer rejected it, and both adjacencies
        // were torn down once the retry limit ran out.
        const bool sequenced = rx.opcode != Opcode::Hello && rx.sequence != 0;
        if (rx.sequence > f.neighbours[*ni].last_seq_received) {
            f.neighbours[*ni].last_seq_received = rx.sequence;
        }
        const std::uint64_t sent_before = messages_sent_;
        rtp_ack_received(f.neighbours[*ni], intf, rx.ack);
        // The ack rides on whatever `rtp_ack_received` released from the queue; if that was
        // nothing, it needs a packet of its own.
        if (sequenced && messages_sent_ == sent_before) rtp_ack_send(f.neighbours[*ni], intf);
    }
    if ((rx.opcode == Opcode::Update || rx.opcode == Opcode::Query || rx.opcode == Opcode::Reply) &&
        host_->trace_active(trace::msg)) {
        // `p.tlvs` owns the list now: the parsed TLVs are moved into it rather than copied,
        // because this is on every Update, Query and Reply.
        host_->trace(trace::msg, print_message(rx.opcode, p.tlvs));
    }
    return p;
}

// ---- hold timer expiry (spec 6.4) -------------------------------------------------------------

void AsEngine::neighbor_down_process(int code) {
    const auto intf_index = static_cast<std::int32_t>(code - static_cast<int>(ifaces_.num_interfaces()));
    if (!ifaces_.valid(intf_index)) return;
    Interface& f = ifaces_.at(intf_index);
    const SimTime now = host_->now();
    Indices failed;  // ascending list positions
    for (std::size_t i = 0; i < f.neighbours.size(); ++i) {
        Neighbour& n = f.neighbours[i];
        if (!host_->pending(n.hold_timer)) {
            failed.push_back(i);
        } else if (n.hold_timer.valid() && n.hold_timer.at == now) {
            host_->cancel(n.hold_timer);
            failed.push_back(i);
        }
    }
    if (failed.empty()) return;
    if (host_->trace_active(trace::base)) {
        std::string text = std::format("EIGRP neighbours lost on interface {}:", f.name);
        for (const std::size_t i : failed) text += " " + f.neighbours[i].address.to_string();
        host_->trace(trace::base, text);
    }
    const bool neighbour_exists = more_neighbors_exist(intf_index, &failed);
    Indices updated, dual, replied, deleted, summary;
    for (std::size_t j = failed.size(); j-- > 0;) {
        const std::size_t i = failed[j];
        const Neighbour n = f.neighbours[i];  // a copy: the record is about to go
        down_neighbor_process_many(n, updated, dual, replied, deleted, summary, neighbour_exists);
        neighbour_remove(intf_index, i);
    }
    if (!replied.empty()) delayed_replies_send(replied);
    summary_update(summary, deleted);
    merge_unique(updated, summary);
    triggered_updates_and_queries_send(updated, dual);
    dest_delete(deleted);
    write_table_size();
    // The tables are not re-sorted: no destination was added (spec 6.4).
}

bool AsEngine::more_neighbors_exist(std::int32_t intf_index, const Indices* failed) const {
    // spec 5.3.2. `failed == nullptr` means "the whole interface is gone"; our interface table
    // has no sub-interfaces, so the sub-interface span of the reference's loop is the interface
    // itself (spec 20.3).
    for (std::size_t i = 0; i < ifaces_.num_interfaces(); ++i) {
        const auto index = static_cast<std::int32_t>(i);
        if (failed == nullptr && index == intf_index) continue;
        const std::size_t n = ifaces_.at(index).neighbours.size();
        if (index != intf_index && n != 0) return true;
        if (index == intf_index && failed != nullptr && failed->size() != n) return true;
    }
    return false;
}

// ---- FIB helpers ------------------------------------------------------------------------------

void AsEngine::fib_add(const Destination& d, const Route& r) {
    if (r.redistributed()) return;  // EIGRP never installs another protocol's route (spec 8.10)
    FibRequest q;
    q.op = FibOp::Add;
    q.prefix = d.prefix;
    q.next_hop = r.successor_addr;
    q.out_iface = host_->port_of(r.successor_addr);
    if (q.out_iface < 0) q.out_iface = r.intf_index;
    q.metric = r.cost;
    q.external = r.external();
    q.admin = cfg_.admin_for(d.prefix, q.external);
    host_->fib(q);
}

void AsEngine::fib_delete(const Destination& d, const Route& r) {
    if (r.redistributed()) return;
    FibRequest q;
    q.op = FibOp::DeleteNextHop;
    q.prefix = d.prefix;
    q.next_hop = r.successor_addr;
    q.external = r.external();
    q.admin = cfg_.admin_for(d.prefix, q.external);
    host_->fib(q);
}

void AsEngine::fib_route_delete(const Destination& d, bool external) {
    FibRequest q;
    q.op = FibOp::RouteDelete;
    q.prefix = d.prefix;
    q.external = external;
    q.admin = cfg_.admin_for(d.prefix, external);
    host_->fib(q);
}

void AsEngine::fib_update(const Destination& d, const Route& r, double metric) {
    if (r.redistributed()) return;
    FibRequest q;
    q.op = FibOp::Update;
    q.prefix = d.prefix;
    q.next_hop = r.successor_addr;
    // 19.6: the reference passes `port_info` uninitialised here; we resolve it.
    q.out_iface = host_->port_of(r.successor_addr);
    if (q.out_iface < 0) q.out_iface = r.intf_index;
    q.metric = metric;
    q.external = r.external();
    q.admin = cfg_.admin_for(d.prefix, q.external);
    host_->fib(q);
}

void AsEngine::dest_delete(Indices deleted) {
    // Working on ids rather than on indices is what makes this safe while the list shrinks
    // underneath it (deviation 19.33, spec open item 7).
    for (const DestId id : deleted) {
        const auto i = topo_.index_of(id);
        if (!i.has_value()) continue;
        const Destination& d = topo_.at(*i);
        const Ipv4Prefix prefix = d.prefix;
        const SummaryRole role = d.summary_status;
        disarm_sia(*i);  // its timer and its SIA slot go with it
        topo_.erase(*i);
        // A destination that is deleted because it has no route left must also lose its place
        // in every summary's component list.
        if (role == SummaryRole::SummarizedAddr || role == SummaryRole::None) {
            for (std::size_t s = 0; s < topo_.num_destinations(); ++s) {
                if (!topo_.at(s).summary()) continue;
                summary_dest_route_update_dest_deleted(s, prefix);
            }
        }
    }
}

void AsEngine::exclude_active_destinations(Indices& updated) const {
    // spec 13.3: a destination that went active while another neighbour was being processed must
    // not appear in the triggered update.
    updated.erase_if([this](DestId id) {
        const auto i = topo_.index_of(id);
        return i.has_value() && topo_.at(*i).active();
    });
}

int AsEngine::sia_slot_acquire(DestId id) {
    for (const auto& [slot, owner] : sia_slots_) {
        if (owner == id) return slot;  // re-armed: the destination keeps its slot
    }
    int slot = 0;
    for (const auto& [used, owner] : sia_slots_) {  // ordered, so the first gap is the lowest free
        (void)owner;
        if (used != slot) break;
        ++slot;
    }
    sia_slots_[slot] = id;
    return slot;
}

void AsEngine::sia_slot_release(DestId id) {
    for (auto it = sia_slots_.begin(); it != sia_slots_.end(); ++it) {
        if (it->second != id) continue;
        sia_slots_.erase(it);
        return;
    }
}

std::optional<int> AsEngine::sia_code_of(DestId id) const {
    for (const auto& [slot, owner] : sia_slots_) {
        if (owner == id) return sia_code(slot);
    }
    return std::nullopt;
}

void AsEngine::arm_sia(std::size_t di) {
    if (!dev_.sia_timer) return;  // 19.10: no timer at all by default
    Destination& d = topo_.at(di);
    if (d.sia.valid()) host_->cancel(d.sia);
    d.sia = host_->schedule(host_->now() + SimTime::from_seconds(dev_.active_time),
                            sia_code(sia_slot_acquire(d.id)));
}

void AsEngine::disarm_sia(std::size_t di) {
    Destination& d = topo_.at(di);
    if (d.sia.valid()) {
        host_->cancel(d.sia);
        d.sia = Timer{};
    }
    sia_slot_release(d.id);  // the slot goes back whether or not a timer was armed
}

void AsEngine::sia_timeout(int code) {
    // The opt-in stuck-in-active timer (19.10). The destination gives up on every neighbour it
    // is still waiting for: the awaited replies are synthesised as infinite and DUAL completes.
    if (!dev_.sia_timer) return;
    // The timer has fired, so its slot is free again whatever happens next.
    const auto slot = sia_slots_.find(code - kSiaCodeBase);
    if (slot == sia_slots_.end()) return;
    const DestId id = slot->second;
    sia_slots_.erase(slot);
    const auto index = topo_.index_of(id);
    if (!index.has_value()) return;
    const std::size_t di = *index;
    Destination& d = topo_.at(di);
    d.sia = Timer{};
    if (!d.active()) return;
    Indices replied, updated, deleted;
    for (int k = 0; k < d.query_count; ++k) {
        Route synth;
        synth.advertised_cost = kInfiniteMetric;
        synth.cost = kInfiniteMetric;
        synth.m.delay = kInfiniteMetric;
        d.routes.push_back(synth);
    }
    d.query_count = 0;
    host_->log(LogKind::Error,
               std::format("Destination {} has been stuck in active for {} s; DUAL is completed with the "
                           "replies received so far.",
                           d.prefix.to_string(), dev_.active_time));
    dual_computation_complete(di, replied, updated, deleted);
    if (!replied.empty()) delayed_replies_send(replied);
    summary_update(updated, deleted);
    if (!updated.empty()) (void)messages_to_neighbors_send(kInvalidIntfIndex, updated, Opcode::Update, nullptr);
    dest_delete(deleted);
    write_table_size();
}

}  // namespace netlab::eigrp
