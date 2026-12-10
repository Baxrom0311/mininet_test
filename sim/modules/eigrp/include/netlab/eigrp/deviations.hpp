#pragma once
// The switches of sim/docs/spec-eigrp.md section 19. Each one names a place where the reference
// model's behaviour is a defect or a deliberate simplification; the default is the behaviour the
// spec tells this port to ship, and the other setting reproduces the reference exactly so a test
// can assert both. Nothing here changes unless a test or a configuration sets it.
#include <cstdint>

namespace netlab::eigrp {

struct Deviations {
    // 19.1 The K5 != 0 branch puts K3*delay inside the denominator of the K2 term. Default: the
    // formula the attribute help and IGRP state. `true` reproduces the reference expression.
    bool opnet_k5_formula = false;
    // 19.2 The "all Ks are zero => metric 1" test omits K1. Default: K1 is part of the test.
    // `true` reproduces the reference, where K1 = 1 with every other K zero still yields 1.
    bool opnet_all_zero_k_test = false;
    // 19.3 The feasibility condition is `RD >= FD` on acceptance but `RD > FD` at two pruning
    // sites. Default: `RD >= FD` everywhere (the RFC's strict condition).
    bool opnet_tie_feasibility = false;
    // 19.4 The update handler does not re-sort the destination lists although it can insert.
    // Default: both handlers keep the lists sorted.
    bool sort_after_update = true;
    // 19.5 Going active keeps the infeasible successor installed in the FIB, updated to the new
    // metric. Default: reproduce that (it is the better behaviour). `true` withdraws instead.
    bool withdraw_fib_on_active = false;
    // 19.6 `port_info` is read uninitialised on three FIB-update paths. Always fixed; the flag
    // exists so the regression test can name it.
    static constexpr bool resolve_port_info = true;
    // 19.7 A query triggered by another query excludes only the sender, not its interface.
    // Default: match the reference code.
    bool query_excludes_sender_only = true;
    // 19.8 `successor_count` is not reset before the successor recount at DUAL completion.
    // Default: reset it to 1 first. `true` reproduces the reference.
    bool opnet_keep_successor_count_on_dual_complete = false;
    // 19.9 `query_neighbor` is left stale when the querier disappeared. Default: always cleared
    // once the reply is resolved, delivered or not.
    bool opnet_stale_query_neighbor = false;
    // 19.10 There is no stuck-in-active timer. Default: none, as the reference. `true` arms a
    // real SIA timer of `active_time` seconds when a destination goes active.
    bool sia_timer = false;
    double active_time = 180.0;  // seconds; only read when `sia_timer` is set
    // 19.11 Split horizon is applied on the update-triggered-by-update path only. Default:
    // reproduce that. `true` applies it to queries and to every triggered update, as Cisco does.
    bool split_horizon_all_paths = false;
    // 19.12 `Auto Summary` is a per-AS attribute stored in module-wide memory. Default: per AS.
    bool opnet_module_wide_auto_summary = false;
    // 19.13 A redistributed destination is inserted at the head of both lists. Default: sorted.
    bool opnet_head_insert_redistributed = false;
    // 19.16 External routes travel as the internal TLV type with the internal 224-bit length.
    // Default: reproduce that, so the traffic statistics match. `true` emits RFC 7868's 0x0103.
    bool rfc_external_tlv = false;
    // 19.17 Redistribution with explicitly configured metrics hard-codes reliability to 255.
    // Default: honour the configured value.
    bool opnet_redist_reliability_255 = false;
    // 19.18 Network recovery installs the FIB entry with metric 0. Default: the real cost.
    bool opnet_recovery_metric_zero = false;
    // 19.22 No RTP at all: one unicast datagram per neighbour, no sequence numbers, no acks, no
    // retransmissions. Default: reproduce that. `true` enables the reliable transport of
    // RFC 7868 section 5.3 (sequence numbers, acks, retransmissions, multicast flow control).
    bool reliable_transport = false;
    // RTP parameters, read only when `reliable_transport` is set.
    double rtp_retransmit_timeout = 5.0;  // seconds between retransmissions of an unacked packet
    std::uint32_t rtp_max_retries = 16;   // retries before the adjacency is reset
    // 19.25 Stub routing is configurable and inert. Default: inert. `true` implements RFC 7868
    // section 5.6: the Stub TLV in the Hello, no Query towards a stub neighbour, and the route
    // classes a stub advertises.
    bool stub_routing = false;
    // 19.28 The summary external-data test is inverted relative to its own comment. Default: a
    // summary is advertised as internal whatever its components are. `true` reproduces the
    // reference condition (manual summary loses the external data, auto summary keeps it).
    bool opnet_summary_ext_data = false;
    // 19.38 Link recovery inserts the recovered connected route at the HEAD of the cost-ordered
    // route list and overwrites `best_cost` and `fd` with its metric, whatever the other routes
    // cost. Default: insert in cost order and let `successors_update` recompute the rest, which
    // keeps the ascending-cost invariant every other DUAL step assumes. `true` reproduces the
    // reference's head insert.
    bool opnet_recovery_head_insert = false;
    // 19.36 `eigrp_summary_dest_route_replace`, the function the update path reaches, updates a
    // summary's own route only when a component got *cheaper*; the upward re-selection lives in
    // the separate `eigrp_summary_dest_route_update_entry_updated` that only the handlers'
    // `eigrp_summary_update` wrapper calls. Default: re-select in both places, so an aggregate is
    // never advertised with a metric its cheapest component cannot deliver. `true` reproduces the
    // reference's update path, which keeps the stale, too-good metric.
    bool opnet_summary_replace_no_upward = false;
    // 19.30 Three print and trace hooks are dead in the reference. Always wired up here.
    static constexpr bool wire_dead_hooks = true;
};

}  // namespace netlab::eigrp
