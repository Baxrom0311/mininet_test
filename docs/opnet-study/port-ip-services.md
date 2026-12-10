# Port: ip-services (OPNET IP layer and services -> NetLab)

Code: `lab/opnet/ip_services/` (qdisc, ip_stats, route_policy, nat, cpu_model, api), REST under `/api/opnet/ip/*`.
Tests: `lab/tests/test_opnet_ip_services.py` (21 tests). Live application goes through
`MininetDriver.apply_argvs` (only `tc`/`iptables`/`ip`, shell=False); the demo driver returns 409 for `apply`.
Every response is either `source: "measured"` (kernel/ping data), `analytic` (named formula), or plain generated
config (argv). Nothing is randomised.

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| IP forwarding, ICMP/ping | Real Linux kernel in router namespaces (`FRRRouter` sets ip_forward); pre-existing | done (pre-existing) | existing suite |
| ARP | Real kernel neighbour table; nothing OPNET-specific added (no ARP-cache-size/timeout model) | done by kernel, no OPNET parameters | - |
| IPv6 / ND | Kernel IPv6 forwarding enabled in `FRRRouter`; ND is kernel. `static_route_argv` handles v6 routes. No OPNET RA/ND parameter UI | partial | `test_static_default_and_floating` |
| DHCP | Pre-existing `_dhcp_sync` (dhclient) in mininet_driver | done (pre-existing) | - |
| DNS-like naming | Pre-existing DNS traffic apps; no OPNET "DNS server/resolver table" added | not added | - |
| NAT | Existing masquerade; new `nat.py`: SNAT (single/pool), DNAT port-forward argv, validated | done (argv + API; not yet in `config.nat` persistence/UI) | `test_nat_argv` |
| ACL / firewall | `lab/firewall.py`. Note: `iptables_argv` is NOT unused on origin/main: `MininetDriver._apply_firewall` already executes it (shell-free). Asserted by test | done (pre-existing) | `test_firewall_argv_shell_free` |
| Static / default routes | `route_policy.static_route_argv` (iproute2) and `frr_static_commands` (floating static with distance) | done | `test_static_default_and_floating` |
| Administrative distance | `route_policy.select_rib/lookup`, AD table reused from `routing_lpm.PROTOCOL_AD`, per-protocol override | done, `analytic` preview (real FRR chooses on the live net) | `test_admin_distance_selection_and_override` |
| Route redistribution | `redistribute_commands` (FRR lines ospf/rip/isis/bgp, metric, metric-type, route-map, validated) + `redistribute_preview` (analytic seed metrics) | done as config generation; not auto-injected into the FRR config renderer | `test_redistribution` |
| Policy routing | `policy_routing_argv` (`ip rule` + per-table default route) + `policy_decide` (analytic) | done | `test_policy_routing` |
| Queueing: FIFO / PQ / WFQ / CBWFQ / DiffServ / RED | `qdisc.build_tc` -> pfifo / prio+u32 DSCP filters / sfq / htb+sfq|fq_codel / htb+RED(ecn) / red; `fq_codel` too | done. WFQ->sfq is an approximation (hash fairness, no weights); DiffServ uses one RED per class, not multi-profile WRED | `test_pq_*`, `test_diffserv_and_cbwfq`, `test_qdisc_rejects` |
| IP.Traffic Dropped | `ip_stats.traffic_dropped` from `/proc/net/snmp` Ip: discards/hdr/addr/noroute (measured) | done as parser/API; caller must feed the snmp text (no scheduled collector yet) | `test_snmp_dropped_delta` |
| IP.Number of Hops | `ping_ip_stats` from reply TTL (initial TTL inferred 64/128/255) (measured) | done | `test_ping_stats_hops_delay` |
| IP.End-to-end Delay | `ping_ip_stats`: RTT/2 | estimate (symmetric-path assumption, flagged in output) | same |
| Queue-size statistics | `parse_tc_queue_stats` from `tc -s -j qdisc` (qlen/backlog/drops), named `IP.Queue Size (...)` | done as parser; the telemetry exporter already exposes queue depth/drops | `test_parse_tc_queue_stats` |
| Router CPU / memory (`cpu` module) | `cpu_model.router_view`: M/M/1 and M/M/1/K, `source: "analytic"`, formula and reference in output | analytic what-if only, does not measure the emulated CPU | `test_cpu_analytic` |

Not done / caveats
- Real-Mininet verification was not run (no Mininet here); the tc command sequences were not executed on a kernel. Treat the first live `apply` as integration testing (`tc` kernel modules `sch_prio/sfq/red/htb` required; the driver's `kernel_caps` check is not consulted by `apply_argvs`).
- No UI panel, no persistence of queueing/NAT/policy config in the project model (`config.*`), no scheduled collection of the IP statistics into result JSON.
- DNS naming, ARP parameters, IPv6 RA/ND tuning, ICMP-specific stats have no new OPNET-style implementation.
- `nat_argv` flushes the router's whole nat PREROUTING/POSTROUTING (same as the existing masquerade helper); combining with `config.nat.outside` masquerade needs the caller to include a masquerade rule.
- Full suite: 16 pre-existing-looking failures in unrelated files (adaptive_workers, light_installer, project_save, runtime_safety, scale_benchmark, studio_transport, telemetry_lifecycle); not verified against a clean origin/main.
