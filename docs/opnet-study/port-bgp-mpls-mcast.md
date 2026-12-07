# Port: OPNET BGP / MPLS / Multicast -> NetLab (slice `bgp-mpls-mcast`)

Code: `lab/opnet/bgp_mpls_mcast/` (`bgp_policy.py`, `mpls.py`, `mcast_ext.py`, `stats.py`, `api.py`).
Existing generators were extended, not duplicated: `lab/bgp.py::frr_config` calls `bgp_policy.wrap`,
`lab/mcast.py::frr_config_lines` calls `mcast_ext`, `lab/model.py` project validation calls `mpls.validate_project`,
`lab/drivers/mininet_driver.py` gained `_opnet_mpls_apply` and `opnet_stats`, `lab/server.py` registers the router.
All extension keys are optional; with none set the output is byte-identical to before.

## Verification level (read this first)

* Config generation + validation + statistics parsing are unit-tested (`lab/tests/test_opnet_bgp_mpls_mcast.py`, 38 tests).
* The generated vtysh text uses FRR 8.x/10.x syntax from the FRR docs, but it has **not been replayed against a live
  FRR** in this session (no server credentials were available). Syntax risks are listed per row below.
* Statistics parsers are tested against fixtures shaped like FRR/Linux output, not against live captures. JSON key
  names (`messageStats.*`, `acceptedPrefixCounter`, `pim interface traffic` keys, `ip stats ... mpls`) come from FRR/iproute2
  documentation/source knowledge; where a key is absent the sample is `value: null` with a `note`, never `0`.
* The BGP demo/analytic engine (`lab/bgp.py::compute`) does NOT model the new policy (local-pref/MED/RR/confederation);
  policy only takes effect in real FRR (Mininet driver). The demo driver therefore reports nothing for these features.

## Feature table

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| BGP iBGP/eBGP sessions, networks, redistribute | existing `lab/bgp.py` | done (pre-existing) | test_frr_config_generators |
| Route reflector (cluster-id, RR client) | `bgp_policy.py` -> `bgp cluster-id`, `neighbor X route-reflector-client` | done (config) | test_route_reflector_cluster_and_client |
| Confederations | `bgp confederation identifier/peers`, emitted before neighbors | done (config); sub-AS peer-type handling relies on FRR | test_confederation_precedes_neighbors |
| Communities (send, set, match lists) | `send_community`, `community_lists`, route-map `set community [additive]`, `comm_delete` | done (config) | test_policy_route_map_... |
| Local-pref / MED / weight / AS-path prepend / origin / next-hop policy | route-map `match`/`set` blocks | done (config) | test_policy_route_map_... |
| Route maps, prefix lists, AS-path ACLs | `route_maps`, `prefix_lists`, `as_path_lists`, neighbor `*_in/_out` | done (config); references validated (strict when policy objects are defined, legacy dangling names ignored) | test_bad_policy_rejected, test_unknown_policy_name..., test_legacy_... |
| BGP timers (keepalive/hold/connect/advertisement-interval) | global `timers bgp`, per-neighbor `timers`, `advertisement_interval` | done (config) | test_global_..., test_policy_... |
| Best-path knobs (always-compare-med, deterministic-med, multipath-relax, compare-routerid), maximum-paths, aggregation, default-originate, allowas-in, remove-private-AS, max-prefix, soft-reconfig, graceful-restart | `bgp_policy.py` | done (config) | test_global_bestpath_... |
| `BGP.Traffic Sent/Received (bits/sec)` | `stats.parse_tcpdump_bgp` + `collect_bgp(tcpdump_seconds=N)`; BGP TCP payload bytes on port 179 | partial: needs a capture window, payload bytes (not IP/TCP headers) | test_tcpdump_bgp_parser_both_formats |
| `BGP.Policy Discards` | `show bgp ... received-routes json` minus `acceptedPrefixCounter` | partial: requires `soft_reconfig_in`; otherwise `null` + note | test_bgp_stats_..., test_policy_discards_none_... |
| `bgp.Updates Sent` and Updates/Keepalives/Notifications/Opens counters, sessions, flaps, RIB size | `show bgp summary json`, `show bgp neighbors json` | done (counters, cumulative); `rates()` converts to /sec | test_bgp_stats_use_only_supplied_json, test_rates_... |
| MPLS LDP (discovery, sessions, targeted LDP, label allocation, timers, explicit-null, MD5) | `mpls.ldp_frr_lines` (FRR `mpls ldp`) + kernel sysctls | done (config). Risk: `label local allocate for all` / `session holdtime` spelling differs slightly between FRR releases | test_ldp_config_lines |
| FEC/LSP statistics | `MPLS LDP.FEC Bindings`, `.Installed LSPs`, `MPLS.LSP Count`, kernel `MPLS.Traffic *` via `ip stats ... mpls` | done where kernel/iproute2 expose them; else `null` + note | test_mpls_stats_parsers |
| MPLS TE tunnels with explicit path | `mpls.plan_te_tunnel` + `static_lsp_cmds` (Linux `ip route ... encap mpls`, `ip -f mpls route`, PHP) | partial: statically signalled, no RSVP, no reroute, no bandwidth admission | test_te_tunnel_plan_four_hops_with_php |
| RSVP-TE signalling, FRR/make-before-break, CSPF with bandwidth, CR-LDP | none | **not possible**: FRR has no RSVP-TE/rsvpd; closest honest alternatives = static explicit LSPs, SR-TE (`lab/routing/segment_routing.py`), tc rate limits on links | `NOT_POSSIBLE` asserted in test_not_possible_documented |
| MPLS L3VPN / VRF | Linux VRFs (`vrf_linux_cmds`) + FRR `router bgp ASN vrf X` (rd/rt/label vpn export, import/export vpn) + `address-family ipv4 vpn` | partial: generated + validated, **not run on a live FRR**; requires kernel `vrf`, `mpls_router`, `mpls_iptunnel` and FRR with MPLS-VPN support | test_l3vpn_generation, test_l3vpn_validation |
| IGMP (versions, query timers, static joins) | `mcast_ext.iface_lines` (`ip igmp version/query-interval/query-max-response-time/last-member-*`, `ip igmp join`) | done (config). Risk: FRR >= 10 prefers `ip igmp join-group`; set `join_syntax: "join-group"` | test_pim_extension_lines_..., test_pim_join_group_syntax_option |
| PIM-SM, static RP / multiple RPs (global `ip pim rp`, 8.x and 10.x compatible), SPT switchover, timers, DR priority, MSDP/anycast RP, SSM ranges | `mcast_ext.global_lines/iface_lines` | done (config). `spt_switchover: never` = RP tree only | test_pim_extension_lines_and_global_rp_syntax |
| PIM-DM / DVMRP | rejected at validation with the reason and alternative | **not possible**: FRR pimd has no dense mode, no DVMRP. Alternative: PIM-SM with immediate SPT switchover | test_pim_dm_and_mospf_rejected_with_alternative |
| MOSPF | rejected; note | **not possible**: never implemented in FRR ospfd. Alternative: OSPF unicast + PIM-SM; `lab/mcast.py` keeps its shortest-path-tree model (analytic, flagged in its docstring) | same |
| Bidirectional PIM | none | not possible (pimd has no BIDIR data plane) | `NOT_POSSIBLE` entry |
| `IGMP.*` / `PIM-SM.*` / `IP.Multicast Traffic *` statistics | `/proc/net/snmp` Igmp, `show ip igmp groups json`, `show ip pim neighbor json`, `show ip pim interface traffic json`, `/proc/net/ip_mr_cache` | done; `IP.Multicast Traffic Dropped` is the RPF "wrong iif" counter x mean packet size, **not** queue drops (labelled in `note`) | test_multicast_stats_from_proc_text |

## API

* `GET /api/opnet/bgp-mpls-mcast/catalog` - statistic catalog (name, unit, kind, how measured, whether the name is in doc 03) and the not-possible list.
* `POST /api/opnet/bgp-mpls-mcast/preview` - body `{bgp?, pim?, mpls?, interfaces?}` returns generated config (400 on invalid input).
* `GET /api/opnet/bgp-mpls-mcast/stats/{router}?tcpdump_seconds=N` - every sample has `source: "measured"` and `origin`; 501 on the demo driver.

## Not done / deferred

* Live replay on a Mininet+FRR host and capture of real JSON fixtures (blocked: no server credentials in this session).
* Demo/analytic engines do not model RR/confederation/local-pref/MED/LDP/VPN.
* UI forms for the new `config.bgp`/`config.mpls`/`config.pim` keys; statistics are API-only (no Studio panel).
* Exact OPNET spellings of statistics other than those listed in doc 03 (`documented: true`) are unverified.
