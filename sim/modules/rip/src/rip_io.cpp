// `rip_v3`, part two: the event demultiplexer, output processing (spec 10), input processing
// (spec 11), redistribution (spec 12) and failure and recovery (spec 13).
#include <algorithm>
#include <format>
#include <span>
#include <vector>

#include "netlab/rip/rip_v3.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/formats.hpp"

namespace netlab::rip {

using namespace netlab::process;
using namespace netlab::process::kp;
using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

namespace {
std::int32_t addr_to_int(Ipv4Address a) { return static_cast<std::int32_t>(a.value()); }
Ipv4Address int_to_addr(std::int64_t v) { return Ipv4Address{static_cast<std::uint32_t>(v)}; }
}  // namespace

// ---- the event demultiplexer (spec 4.11) -------------------------------------------------------

void RipV3::wait_exit() {
    intrpt_type_ = op_intrpt_type().value_or(IntrptType::Invalid);
    intrpt_code_ = op_intrpt_code().value_or(-99);
    command_ = 0;
    src_port_ = -1;
    src_addr_ = Ipv4Address{};
    node_status_change_ = false;
    link_status_change_ = false;

    if (intrpt_type_ == IntrptType::Stream) {
        pkptr_ = rip_receive(src_port_, src_addr_);
        if (pkptr_) {
            command_ = static_cast<int>(op_pk_nfd_get_int32(*pkptr_, fd_command).value_or(0));
            if (src_port_ == RIPNGC_PORT_NUMBER) {
                // spec 18.12k: the reference hands the packet to the RIPng child without testing
                // whether the child exists. We test, and destroy the datagram when there is none.
                if (st_->ripng_child_process_created) {
                    (void)op_pro_invoke(ripng_child_, &*pkptr_);
                    pkptr_.reset();
                } else {
                    (void)op_pk_destroy(*pkptr_);
                    pkptr_.reset();
                }
            }
        }
        return;
    }
    if (intrpt_type_ == IntrptType::EndSim) {
        // The convergence duration of this node: the window its route-table activity spanned
        // (spec 15.3). The reference's convergence package measures the same window through
        // oms_routing_convergence; ours writes it once, at the end of the run. Only the LOCAL
        // statistic is written: `RIP.Network Convergence Duration (sec)` is the aggregate the
        // convergence package maintains for the whole network, and filling it with one node's
        // own window would turn it into N unrelated samples (spec 19.6, 18.14.5).
        if (st_->convergence_events > 0 && conv_stats_[0]) {
            const double duration = st_->convergence_last.ps() > st_->convergence_first.ps()
                                        ? (st_->convergence_last - st_->convergence_first).seconds()
                                        : 0.0;
            (void)op_stat_write(*conv_stats_[0], duration);
        }
        small_flush_entry_emit();
        return;
    }
    // Failure and recovery arrive as IP's observer interrupts (spec 19.3.5). The reference
    // recovers the interface index by scanning for the failed link's objid; ours arrives with
    // the event.
    if (intrpt_type_ == IntrptType::Remote && ip::is_observer_code(intrpt_code_)) {
        const ip::FailRecEvent& ev = ip_.last_event();
        if (intrpt_code_ == ip::kCodeLinkFail || intrpt_code_ == ip::kCodeLinkRecover) {
            const std::int32_t i = ev.iface_index;
            if (i >= 0 && static_cast<std::size_t>(i) < st_->ifaces.size() &&
                st_->ifaces[static_cast<std::size_t>(i)].rip_enabled) {
                intf_index_ = i;
                link_status_change_ = true;
                fail_event_ = intrpt_code_ == ip::kCodeLinkFail;
            }
        } else if (intrpt_code_ == ip::kCodeNodeFail || intrpt_code_ == ip::kCodeNodeRecover) {
            node_status_change_ = true;
            fail_event_ = intrpt_code_ == ip::kCodeNodeFail;
        }
    }
}

// spec 4.19: a node with no IPv4 interfaces parks in `idle`. The reference dequeues a datagram,
// counts it and then leaks it; ours destroys it (spec 18.12h).
void RipV3::idle_exit() {
    const IntrptType type = op_intrpt_type().value_or(IntrptType::Invalid);
    if (type == IntrptType::EndSim) {
        small_flush_entry_emit();
        return;
    }
    if (type != IntrptType::Stream) return;
    int port = -1;
    Ipv4Address src;
    auto pk = rip_receive(port, src);
    if (!pk) return;
    (void)op_pk_nfd_get_int32(*pk, fd_command);
    if (port == RIPNGC_PORT_NUMBER && st_->ripng_child_process_created) {
        (void)op_pro_invoke(ripng_child_, &*pk);
        return;
    }
    (void)op_pk_destroy(*pk);
}

// ---- output processing (spec 10) ---------------------------------------------------------------

void RipV3::output_enter() {
    const int update_type = intrpt_code_;
    auto* s = static_cast<IntrptState*>(op_intrpt_state_ptr_get().value_or(nullptr));
    if (s != nullptr) {
        current_routing_instance_ = s->routing_instance;
        state_free(s->id);
    } else {
        current_routing_instance_ = static_cast<int>(st_->global_routing_instance_index);
    }
    ProcessParams& p = params();
    if (update_type == RIPC_REGULAR_ROUTE_UPDATE) {
        ++st_->regular_updates_fired;
        p.regular_update_timer = Evhandle{};
        p.regular_state = -1;
    } else {
        ++st_->triggered_updates_fired;
        p.triggered_update_timer = Evhandle{};
        p.triggered_state = -1;
    }

    rte_message_broadcast(update_type);

    if (update_type == RIPC_REGULAR_ROUTE_UPDATE) {
        // A regular update absorbs a pending triggered update, and the cancellation happens
        // AFTER the broadcast and before the next regular update is scheduled (spec 4.12).
        if (op_ev_pending(p.triggered_update_timer).value_or(false)) {
            event_delete(p.triggered_update_timer, p.triggered_state);
            ++st_->triggered_updates_cancelled;
        }
        regular_update_schedule();
    }
}

void RipV3::rte_message_broadcast(int update_code) {
    ProcessParams& p = params();
    // One traversal of the route table for the whole broadcast: every message of this update
    // walks the same entries in the same (network, length) order, and the pointers stay valid
    // because nothing in the send path inserts or erases an entry (spec 10.1).
    const std::vector<RteEntry*> all = p.rip_rte_table.entries();
    for (std::size_t k = 0; k < st_->ifaces.size(); ++k) {
        const auto i = static_cast<std::int32_t>(k);
        const IfaceRec& rec = st_->ifaces[k];
        if (rec.operational_mode != OperationalMode::Active) continue;  // silent or disabled
        const ip::Iface* f = iface_at(i);
        if (f == nullptr) continue;
        // A `Triggered Extension` interface is silent on regular updates after the first one
        // (spec 10.1).
        if (!(update_code == RIPC_TRIGGERED_UPDATE || !rec.triggered_mode || p.first_update)) continue;
        if (rec.send_version == VersionMode::None) continue;
        if (f->has_address) rte_message_send(update_code, f->primary, i, all);
        for (const ip::AddressRange& s : f->secondary) {
            // A secondary range in the same major network sources no second update in either
            // split-horizon mode (spec 10.1).
            if ((rec.advertise_mode == AdvertiseMode::SplitHorizon ||
                 rec.advertise_mode == AdvertiseMode::SplitHorizonWithPoisonReverse) &&
                rip_net_address(f->primary.addr) == rip_net_address(s.addr)) {
                continue;
            }
            rte_message_send(update_code, s, i, all);
        }
    }
    // The change flags are cleared after the broadcast over ALL interfaces, so one triggered
    // update serves every interface (spec 10.1).
    for (RteEntry* e : all) e->route_change_flag = false;
    p.first_update = false;
}

void RipV3::rte_message_send(int update_code, const ip::AddressRange& range, std::int32_t intf_index,
                             std::span<RteEntry* const> all) {
    ProcessParams& p = params();
    const IfaceRec& rec = st_->ifaces[static_cast<std::size_t>(intf_index)];
    const Ipv4Address dest =
        rec.send_version == VersionMode::RIPv2 ? ripc_mcast_address() : range.prefix.broadcast();
    const int update_version = rec.send_version == VersionMode::RIPv1_2
                                   ? static_cast<int>(VersionMode::RIPv2)
                                   : static_cast<int>(rec.send_version);
    const bool send_compatibility = rec.send_version == VersionMode::RIPv1_2 && p.compatibility == Compat::Both;

    RteUpdateSet set;
    set.reserve(RIPC_MAX_NUM_UPDATES);
    const auto flush = [&] {
        if (set.empty()) return;
        auto pk = make_response(set);
        if (!pk) {
            set.clear();
            return;
        }
        rip_send(std::move(*pk), range.addr, dest, intf_index, update_code, set);
        if (send_compatibility) {
            // The RIPv1 copy of the same entry set: version 1, mask IPC_ADDR_INVALID, tag 0, to
            // the subnet broadcast address (spec 10.5). The mask is the reference's sentinel
            // here, not the 0.0.0.0 the main RIPv1 path writes; a RIPv1 receiver never reads the
            // field, so the difference is wire content only.
            RteUpdateSet copy = set;
            for (RteUpdate& u : copy) {
                u.update_version = static_cast<int>(VersionMode::RIPv1);
                u.dest_net_smask = ipc_addr_invalid();
                u.route_tag = RIPC_INVAL_TAG;
            }
            if (auto pk2 = make_response(copy)) {
                rip_send(std::move(*pk2), range.addr, range.prefix.broadcast(), intf_index, update_code, copy);
            }
        }
        set.clear();
    };

    for (const RteEntry* e : all) {
        if (update_code == RIPC_TRIGGERED_UPDATE && !e->route_change_flag) continue;
        const AdvertiseAction action = advertise_decision(rec.advertise_mode, *e, intf_index);
        if (action == AdvertiseAction::Suppress) continue;
        SlotInput in;
        in.entry = e;
        in.out_range = range;
        in.send_version = rec.send_version;
        in.update_version = update_version;
        in.auto_summary = p.auto_summary;
        in.metric = action == AdvertiseAction::Poison ? RIPC_METRIC_INFINITY : e->metric;
        set.push_back(build_slot(in));
        if (set.size() == RIPC_MAX_NUM_UPDATES) flush();
    }
    flush();  // a message with no entries is never sent (spec 10.2, test 13)
}

void RipV3::rip_send(packet::Packet pk, Ipv4Address src, Ipv4Address dest, std::int32_t intf_index, int update_code,
                     const RteUpdateSet& set) {
    const std::uint64_t bits = op_pk_total_size_get(pk).value_or(0);
    if (stats_[0]) {
        (void)op_stat_write(*stats_[0], static_cast<double>(bits));
        (void)op_stat_write(*stats_[0], 0.0);
    }
    if (stats_[1]) {
        (void)op_stat_write(*stats_[1], 1.0);
        (void)op_stat_write(*stats_[1], 0.0);
    }
    if (global_stats_[0]) {
        (void)op_stat_write(*global_stats_[0], static_cast<double>(bits));
        (void)op_stat_write(*global_stats_[0], 0.0);
    }
    if (!command_ici_) {
        auto ici = udp::formats::create_ici(udp::formats::udp_command_v3_name);
        if (!ici) {
            (void)op_pk_destroy(pk);
            return;
        }
        command_ici_ = std::move(*ici);
    }
    (void)op_ici_attr_set_int64(*command_ici_, "local_port", RIPC_PORT_NUMBER);
    (void)op_ici_attr_set_int64(*command_ici_, "rem_port", RIPC_PORT_NUMBER);
    (void)op_ici_attr_set_int32(*command_ici_, "rem_addr", addr_to_int(dest));
    (void)op_ici_attr_set_int32(*command_ici_, "src_addr", addr_to_int(src));
    // `strm_index` is the outgoing IP interface index, which is how UDP tells IP which interface
    // a RIPv2 multicast leaves by (spec 5.4, 7.1).
    (void)op_ici_attr_set_int64(*command_ici_, "strm_index", intf_index);
    (void)op_ici_attr_set_int64(*command_ici_, "routing instance", -1);
    (void)op_ici_attr_set_int64(*command_ici_, "connection_class", CONNECTION_CLASS_1);
    if (st_->record_history) {
        if (st_->sent.size() < 65536) {
            SentRecord r;
            r.time = op_sim_time().value_or(SimTime{});
            r.iface = intf_index;
            r.dest = dest;
            r.src = src;
            r.update_code = update_code;
            r.bits = bits;
            r.updates = set;
            st_->sent.push_back(std::move(r));
        } else {
            st_->recorded_overflow = true;
        }
    }
    ++st_->messages_sent;
    if (odb_trace_active(odb::send)) {
        (void)op_prg_odb_print_major(std::format("{}: RIP sends {} entries to {} on interface {}",
                                                 st_->node_name, set.size(), dest.to_string(), intf_index));
    }
    (void)op_ici_install(*command_ici_);
    // A forced send: UDP (and through it IP) runs nested inside RIP's event, so the packet has
    // left the node before this returns (spec 10.4).
    (void)op_pk_send_forced(std::move(pk), st_->output_strm);
    (void)op_ici_install(std::nullopt);
}

// ---- input processing (spec 11) ----------------------------------------------------------------

std::optional<packet::Packet> RipV3::rip_receive(int& src_port, Ipv4Address& src_addr) {
    auto got = op_pk_get(st_->input_strm);
    if (!got) return std::nullopt;
    std::optional<packet::Packet> pk{std::move(*got)};
    src_port = -1;
    src_addr = Ipv4Address{};
    if (auto ici = op_intrpt_ici(); ici && *ici != nullptr) {
        src_port = static_cast<int>(op_ici_attr_get_int64(**ici, "rem_port").value_or(-1));
        if (src_port != RIPNGC_PORT_NUMBER) {
            src_addr = int_to_addr(op_ici_attr_get_int64(**ici, "rem_addr").value_or(0));
        }
    }
    const std::uint64_t bits = op_pk_total_size_get(*pk).value_or(0);
    // Every packet that reaches the module is counted, including Requests, packets the version
    // filter will reject and packets a non-gateway throws away (spec 11.1).
    if (stats_[2]) {
        (void)op_stat_write(*stats_[2], static_cast<double>(bits));
        (void)op_stat_write(*stats_[2], 0.0);
    }
    if (stats_[3]) {
        (void)op_stat_write(*stats_[3], 1.0);
        (void)op_stat_write(*stats_[3], 0.0);
    }
    if (global_stats_[1]) {
        (void)op_stat_write(*global_stats_[1], static_cast<double>(bits));
        (void)op_stat_write(*global_stats_[1], 0.0);
    }
    ++st_->messages_received;
    if (odb_trace_active(odb::receive)) {
        (void)op_prg_odb_print_major(std::format("{}: RIP received {} bits from {} port {}", st_->node_name, bits,
                                                 src_addr.to_string(), src_port));
    }
    return pk;
}

void RipV3::response_enter() {
    if (!pkptr_) return;
    packet::Packet pk = std::move(*pkptr_);
    pkptr_.reset();
    const auto drop = [&] {
        ++st_->responses_ignored;
        (void)op_pk_destroy(pk);
    };
    // The reference's `gateway_status == false` arm is unreachable (a non-gateway parks in
    // `idle`), but the test costs nothing and is the only thing between a mis-wired node and a
    // null route table (spec 11.2).
    if (!st_->gateway_status || !ip_.attached()) {
        drop();
        return;
    }
    const std::int32_t intf_index = ip_.interfaces().containing(src_addr_);
    if (intf_index < 0 || ip_.interfaces().is_local_address(src_addr_) || src_port_ != RIPC_PORT_NUMBER ||
        static_cast<std::size_t>(intf_index) >= st_->ifaces.size()) {
        drop();
        return;
    }
    current_routing_instance_ = static_cast<int>(st_->global_routing_instance_index);
    ProcessParams& p = params();
    if (!p.valid) {
        drop();
        return;
    }
    const IfaceRec& rec = st_->ifaces[static_cast<std::size_t>(intf_index)];
    const ip::Iface* iface = iface_at(intf_index);

    const RteUpdateSet set = read_updates(pk);
    const int update_ver = set.empty() ? 0 : set.front().update_version;
    const bool ignore = (rec.rec_version == VersionMode::RIPv2 &&
                         update_ver == static_cast<int>(VersionMode::RIPv1)) ||
                        (rec.rec_version == VersionMode::RIPv1 &&
                         update_ver == static_cast<int>(VersionMode::RIPv2)) ||
                        rec.rec_version == VersionMode::None;
    if (ignore) {
        drop();
        return;
    }
    ++st_->responses_accepted;
    bool trigger_update_signal = false;
    const bool v1_lookup = p.version == VersionMode::RIPv1;
    for (const RteUpdate& u : set) {
        // spec 11.4 note 9: the mask is owned explicitly - copied for a RIPv2 update - so nothing
        // frees an address that still belongs to the received set.
        const Ipv4Address dest_mask = u.update_version == static_cast<int>(VersionMode::RIPv1)
                                          ? rip_smask_select(iface, u.dest_net_addr)
                                          : u.dest_net_smask;
        if (!Ipv4Prefix::mask_length(dest_mask)) continue;  // a non-contiguous mask is unusable
        // A route learned from a neighbour is at least one hop away, so its metric is floored
        // at 1 even when the interface `Cost` is 0; a metric-0 entry with a live next hop is a
        // directly connected route and must not be forgeable from the wire (spec 8.2, 18.12o).
        const int metric = rip_metric_learned(u.metric, rec.cost);
        const Ipv4Address next_hop = u.next_hop == ipc_addr_invalid() ? src_addr_ : u.next_hop;
        RteEntry* entry = p.rip_rte_table.lookup(u.dest_net_addr, dest_mask, v1_lookup);

        // ---- case A: no such route -------------------------------------------------------
        if (entry == nullptr) {
            // Metric 16 for an unknown destination creates nothing (spec 11.4 note 4).
            if (metric != RIPC_METRIC_INFINITY) {
                (void)rte_new_entry_add(u.dest_net_addr, dest_mask, next_hop, metric, rec.triggered_mode,
                                        u.update_version, intf_index, iface, false);
                trigger_update_signal = true;
            }
            continue;
        }

        // ---- case B: the existing route is a redistributed one ---------------------------
        if (rte_entry_is_redistributed(*entry)) {
            // The comparison is against the RAW advertised metric, not the interface-adjusted
            // one; that is what the reference does (spec 11.4 note 7), so we keep it.
            if (entry->metric < u.metric) continue;
            // spec 18.12d: the reference computes this mask from an interface pointer that is
            // always nil, so it can only ever displace a redistributed route at its classful
            // prefix length. We use the receiving interface.
            const Ipv4Address mask2 = u.update_version == static_cast<int>(VersionMode::RIPv1)
                                          ? rip_smask_select(iface, entry->dest_net_addr)
                                          : entry->dest_net_smask;
            const auto len2 = Ipv4Prefix::mask_length(mask2);
            if (!len2) continue;
            const ip::RouteEntry* ip_entry = ip_.fib().find(Ipv4Prefix{entry->dest_net_addr, *len2});
            if (ip_entry == nullptr) continue;
            if (ip_entry->admin_distance < p.admin) continue;
            (void)rte_new_entry_add(u.dest_net_addr, mask2, next_hop, metric, rec.triggered_mode, u.update_version,
                                    intf_index, iface, false);
            trigger_update_signal = true;
            continue;
        }

        // ---- case C: an ordinary route ---------------------------------------------------
        const bool next_gateway_same = entry->next_addr == src_addr_;
        // The timer is refreshed BEFORE the metric comparison, and only for an update from the
        // current next hop (spec 11.4 note 1).
        if (next_gateway_same && entry->metric != RIPC_METRIC_INFINITY && !entry->garbage_collection_started) {
            rte_timer_initialize(*entry);
        }
        if ((next_gateway_same && entry->metric != metric) || metric < entry->metric) {
            const Ipv4Prefix key = entry->prefix();
            rte_entry_update(*entry, next_hop, metric, rec.triggered_mode, iface, u, intf_index);
            if (metric == RIPC_METRIC_INFINITY) {
                // `rte_entry_update` may have deleted and re-added the entry, so look it up again
                // before starting the deletion process.
                RteEntry* again = p.rip_rte_table.find(key);
                if (again == nullptr) {
                    again = p.rip_rte_table.lookup(u.dest_net_addr, dest_mask, v1_lookup);
                }
                if (again != nullptr) rte_deletion_process_start(*again);
            }
            trigger_update_signal = true;
        } else if (!next_gateway_same && entry->metric == metric && entry->metric != RIPC_METRIC_INFINITY &&
                   !entry->garbage_collection_started) {
            // The RFC 1058 optional heuristic: adopt the new gateway once more than half the
            // route-invalid timer has elapsed. It triggers no update (spec 11.4 notes 5, 6).
            const bool pending = op_ev_pending(entry->timer).value_or(false);
            if (pending) {
                const SimTime now = op_sim_time().value_or(SimTime{});
                const SimTime left = op_ev_time(entry->timer) - now;
                if (left < SimTime::from_seconds(p.timeout_val / 2)) {
                    rte_entry_update(*entry, next_hop, metric, rec.triggered_mode, iface, u, intf_index);
                }
            }
        }
    }
    (void)op_pk_destroy(pk);
    if (trigger_update_signal) (void)triggered_update_schedule();
}

// ---- redistribution (spec 12.2) ----------------------------------------------------------------

void RipV3::extroute_enter() {
    ip::RedistInfo* info = ip::RouteApi::redist_info_of_current_interrupt();
    if (info == nullptr) return;
    current_routing_instance_ = static_cast<int>(st_->global_routing_instance_index);
    ProcessParams& p = params();
    const ip::RouteEntry ip_route = info->rte_table_entry;
    const ip::RedistAction action = info->redist_type;
    ip::Fib::redist_info_destroy(info);
    if (!p.valid) return;

    const Ipv4Prefix prefix = ip_route.prefix;
    if (odb_trace_active(odb::ip_redist)) {
        (void)op_prg_odb_print_major(std::format("{}: RIP is told about {} of {} (protocol {})", st_->node_name,
                                                 static_cast<int>(action), prefix.to_string(),
                                                 static_cast<int>(ip_route.proto)));
    }
    const Ipv4Address dest = prefix.network();
    const Ipv4Address mask = prefix.mask();
    bool ignore_route = true;

    // `rip_redist_get_best_route` (spec 12.2): a withdrawal has no candidate; otherwise the
    // metric comes from the redistribution configuration for (RIP, source protocol).
    std::optional<RteEntry> best;
    if (action != ip::RedistAction::Withdraw) {
        const char* name = nullptr;
        switch (ip_route.proto) {
            case ip::RouteProto::DirectlyConnected:
            case ip::RouteProto::Local: name = "Directly Connected"; break;
            case ip::RouteProto::Static: name = "Static"; break;
            case ip::RouteProto::Bgp:
            case ip::RouteProto::Ibgp: name = "BGP"; break;
            case ip::RouteProto::Ospf: name = "OSPF"; break;
            case ip::RouteProto::Eigrp:
            case ip::RouteProto::ExternalEigrp: name = "EIGRP"; break;
            case ip::RouteProto::Igrp: name = "IGRP"; break;
            case ip::RouteProto::Isis: name = "IS-IS"; break;
            default: break;
        }
        const RedistRowConfig* row = nullptr;
        if (name != nullptr) {
            for (const RedistRowConfig& r : p.redist.rows) {
                if (r.protocol == name && r.enabled) row = &r;
            }
        }
        if (row != nullptr) {
            int metric = row->metric;
            if (metric < 0) metric = p.redist.default_metric;
            // Still not configured: the reference asks IP's support package for a vendor default,
            // whose matrix is empty in our port (sim/docs/rtesupport.md), so the row is skipped.
            if (metric >= 0) {
                RteEntry cand;
                cand.intf_rcvd = -1;  // so split horizon can never suppress a redistributed route
                cand.dest_net_addr = dest;
                cand.dest_net_smask = mask;
                cand.next_addr = ipc_addr_invalid();
                cand.metric = std::min(metric, RIPC_MAX_METRIC);
                cand.route_tag = RIPC_VAL_TAG;
                best = cand;
            }
        }
    }

    RteEntry* entry = p.rip_rte_table.lookup(dest, mask, p.version == VersionMode::RIPv1);
    if (entry == nullptr) {
        if (best && new_rte_entry_is_better(nullptr, &*best)) {
            (void)rte_new_entry_add(best->dest_net_addr, best->dest_net_smask, best->next_addr, best->metric, false,
                                    static_cast<int>(p.version), -1, nullptr, true);
            ignore_route = false;
        }
    } else if (!best && rte_entry_is_redistributed(*entry)) {
        // The withdrawal path. spec 18.12c: the reference sets the flag but schedules no flush
        // timer and leaves IP's entry alone, so the poisoned route is advertised for ever; we
        // start the deletion process unless the fidelity switch asks for the original.
        // Exactly one convergence-activity event for the withdrawal (spec 15.3 site 4): the
        // fixed branch gets it from `rte_deletion_process_start`, so only the fidelity branch
        // writes it here (spec 18.14.4).
        if (st_->deviations.opnet_rip_redist_withdraw) {
            convergence_event();
            entry->metric = RIPC_METRIC_INFINITY;
            entry->route_change_flag = true;
            entry->garbage_collection_started = true;
        } else {
            rte_deletion_process_start(*entry);
        }
        ignore_route = false;
    } else if (best) {
        if (new_rte_entry_is_better(entry, &*best)) {
            const Ipv4Prefix key = entry->prefix();
            event_delete(entry->timer, entry->timer_state);
            const RteEntry copy = *entry;
            fib_withdraw(copy);
            (void)p.rip_rte_table.erase(key);
            (void)rte_new_entry_add(best->dest_net_addr, best->dest_net_smask, best->next_addr, best->metric, false,
                                    static_cast<int>(p.version), -1, nullptr, true);
            ignore_route = false;
        }
    }

    if (!ignore_route) (void)triggered_update_schedule();
    if (st_->sim_eff_mode == SimEffMode::Enabled && !log_full(LogSite::Performance) &&
        op_sim_time().value_or(SimTime{}) > SimTime::from_seconds(st_->update_stop_time)) {
        log_write(LogSite::Performance,
                  std::format("{}: the redistributed route {} will not be propagated, because RIP has stopped "
                              "sending updates",
                              st_->node_name, prefix.to_string()));
    }
}

// ---- failure and recovery (spec 13) ------------------------------------------------------------

void RipV3::node_fail_rec_enter() {
    if (odb_trace_active(odb::failure_recovery)) {
        (void)op_prg_odb_print_major(
            std::format("{}: RIP handles a node {}", st_->node_name, fail_event_ ? "failure" : "recovery"));
    }
    if (fail_event_) {
        node_fail();
    } else {
        node_recover();
    }
}

void RipV3::link_fail_rec_enter() {
    const std::int32_t i = intf_index_;
    if (odb_trace_active(odb::failure_recovery)) {
        (void)op_prg_odb_print_major(std::format("{}: RIP handles a link {} on interface {}", st_->node_name,
                                                 fail_event_ ? "failure" : "recovery", i));
    }
    current_routing_instance_ = static_cast<int>(st_->global_routing_instance_index);
    const bool changed = fail_event_ ? link_fail(i) : link_recover(i);
    if (changed) (void)triggered_update_schedule();
}

void RipV3::node_fail() {
    for (std::size_t k = 0; k < st_->processes.size(); ++k) {
        ProcessParams& p = st_->processes[k];
        if (!p.valid) continue;
        current_routing_instance_ = static_cast<int>(k);
        if (p.clear_routes) {
            for (RteEntry* e : p.rip_rte_table.entries()) {
                fib_withdraw(*e);
                event_delete(e->timer, e->timer_state);
            }
            p.rip_rte_table.clear();
        } else {
            // In the retain mode the garbage-collection flags are cleared, so a route that was
            // dying when the node failed comes back as a live route (spec 13.1).
            for (RteEntry* e : p.rip_rte_table.entries()) {
                e->garbage_collection_started = false;
                event_delete(e->timer, e->timer_state);
            }
        }
        event_delete(p.triggered_update_timer, p.triggered_state);
        event_delete(p.regular_update_timer, p.regular_state);
    }
    current_routing_instance_ = -1000;
}

void RipV3::node_recover() {
    for (std::size_t k = 0; k < st_->processes.size(); ++k) {
        ProcessParams& p = st_->processes[k];
        if (!p.valid) continue;
        current_routing_instance_ = static_cast<int>(k);
        if (p.clear_routes) {
            for (std::size_t i = 0; i < st_->ifaces.size(); ++i) {
                IfaceRec& rec = st_->ifaces[i];
                if (rec.operational_mode == OperationalMode::Disabled) continue;
                const auto index = static_cast<std::int32_t>(i);
                const ip::Iface* f = iface_at(index);
                if (f == nullptr) continue;
                bool up = true;
                if (f->is_loopback() || f->out_strm == ip::kPortNumInvalid) {
                    rec.triggered_mode = false;
                } else {
                    up = f->link_up;
                }
                if (!up) continue;
                // Only the PRIMARY address range is restored (spec 13.2), and the update version
                // is the interface's receive version, which only affects the derived route tag.
                add_connected_route(index, f->primary, static_cast<int>(rec.rec_version), rec.triggered_mode);
            }
        } else {
            for (RteEntry* e : p.rip_rte_table.entries()) e->route_change_flag = true;
        }
        if (!triggered_update_schedule()) {
            log_write(LogSite::Performance,
                      std::format("{}: the RIP route table was cleared and no triggered update could be scheduled",
                                  st_->node_name));
        }
        regular_update_schedule();
    }
    current_routing_instance_ = -1000;
}

bool RipV3::link_fail(std::int32_t intf_index) {
    ProcessParams& p = params();
    for (RteEntry* e : p.rip_rte_table.entries()) {
        if (e->intf_rcvd != intf_index) continue;
        fib_withdraw(*e);
        event_delete(e->timer, e->timer_state);
        // A metric-0 (connected) route on the failed interface is poisoned but gets NO flush
        // timer, so it stays in the table until the link recovers (spec 13.3).
        if (e->metric != 0) rte_timeout_schedule(*e, p.gar_coll_val);
        e->metric = RIPC_METRIC_INFINITY;
        e->permanent = false;
        e->route_change_flag = true;
        e->garbage_collection_started = true;
    }
    return true;  // always, so link_fail_rec always schedules a triggered update
}

bool RipV3::link_recover(std::int32_t intf_index) {
    if (intf_index < 0 || static_cast<std::size_t>(intf_index) >= st_->ifaces.size()) return false;
    if (!st_->ifaces[static_cast<std::size_t>(intf_index)].rip_enabled) return false;
    // spec 13.4: a link that comes back while a node at the far end is still down produces no RIP
    // traffic and no route change. Our process engine has no link objects and cannot ask whether
    // another node is enabled, so the test is a hook (sim/docs/rip.md, open items).
    if (hooks_.peer_up && !hooks_.peer_up(intf_index)) return false;
    IfaceRec& rec = st_->ifaces[static_cast<std::size_t>(intf_index)];
    const ip::Iface* f = iface_at(intf_index);
    if (f == nullptr) return false;
    // A Disabled interface restores no connected route, but the recovery is still a status
    // change: the reference skips the interface inside its loop and returns "changed" anyway, so
    // the triggered update is scheduled either way (spec 13.4, 18.14.6).
    if (rec.operational_mode != OperationalMode::Disabled) {
        if (f->has_address) {
            add_connected_route(intf_index, f->primary, static_cast<int>(rec.rec_version), rec.triggered_mode);
        }
        for (const ip::AddressRange& r : f->secondary) {
            add_connected_route(intf_index, r, static_cast<int>(rec.rec_version), rec.triggered_mode);
        }
    }
    return true;
}

}  // namespace netlab::rip
