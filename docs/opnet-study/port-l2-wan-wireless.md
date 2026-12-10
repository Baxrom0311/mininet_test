# Port: link layer / WAN / wireless (slice `l2-wan-wireless`)

Labels used in all API output: `native` (real Linux), `emulated-technology` (tc/netem stand-in),
`analytic` (closed form, deterministic, no `random`). Code: `lab/opnet/l2_wan_wireless/`,
tests: `lab/tests/test_opnet_l2_wan_wireless.py`. API: `/api/opnet/l2wan/*` (GET, stateless).

Hook into existing code (additive): `model.normalize_link_params` accepts `link_type` (+ optional
`distance_km`, `mtu`, `framing_overhead`, `ber`, `duplex`) and fills `bw/delay/loss` unless given
explicitly; stored as `link_type/technology/label`. The Mininet driver already consumes `bw/delay/loss`.

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| Link catalog 10BaseT/100BaseT/1000BaseX/10Gbps, PPP_DS0/DS1/DS3/E1/E3/28K/33K/56K, T1/T3, PPP_SONET_OC1..OC192 (exact rates, OC-n = n*51.84) | `catalog.py`, `emulation.resolve` | done (rates exact; OPNET `_int` variants not duplicated) | test_catalog_exact_rates |
| Framing overhead (Ethernet 38B, PPP/HDLC 8B, SLIP, FR, ATM AAL5 cells 48/53, FDDI, TR, SONET payload 260/270) | `framing.py`; bw = IP-layer capacity (Mininet), or `netem rate R packetoverhead cellsize celloverhead` (`netem_command`) | done, analytic; byte stuffing ignored | test_framing_values, test_netem_command_atm_cells |
| BER -> frame loss | `frame_loss_pct` | done, analytic | test_ber_to_loss |
| Propagation delay from distance | `distance_km` / 2e8 m/s | done | test_resolve_labels_and_rates |
| Ethernet speeds/duplex | `native` link types; veth is always full duplex | done (full duplex only on the wire) | |
| Half-duplex CSMA/CD collision stats | `ethernet.csma_cd` (Metcalfe-Boggs / Tanenbaum) | partial: analytic only, saturated, no 16-attempt abort; the real wire never collides | test_csma_cd_analytic |
| Bridging / STP / RSTP / VLAN trunk / LACP | already in `lab/stp.py`, `model.py` (VLAN), `lag.py` on OVS | done before this slice, unchanged | existing smoke_stp/smoke_lag |
| PPP/HDLC, SLIP, ISDN BRI/PRI, PSTN modem rates | emulated-technology link types (rate+framing+delay) | partial: no LCP/NCP/IPCP negotiation, no dial-up setup | resolve tests |
| Frame Relay | `FrameRelay_*` link types (access rate + Q.922 framing) | partial: no DLCI/PVC, CIR, DE/FECN/BECN, LMI | |
| ATM | `ATM_DS3/OC3/OC12` (cell tax via netem cellsize) | partial: no VC/QoS classes, signalling, LANE | test_netem_command_atm_cells |
| FDDI, Token Ring 4/16 | point-to-point link types with MAC framing | partial: no token/ring access, no multi-station ring | |
| xDSL/ADSL, DOCSIS 3.0, LTE Cat3/4, WiMAX | `parameterised-profile` link types, nominal published peak rates + typical delay | partial: single bw (downstream), no PHY/scheduler/MAC model; WiMAX figure is order-of-magnitude | |
| WLAN 802.11 range / rate | existing `lab/wifi.py` (log-distance + ns-3-calibrated MCS); `wlan_range` wraps it | done (pre-existing) | test_wlan_range_reuses_wifi |
| WLAN contention | `wireless.wlan_dcf` Bianchi 2000 (exact for 11a/g OFDM timing) | partial: saturated, ideal channel, no hidden node/rate adaptation; n/ac/ax without A-MPDU underestimates | test_dcf_bianchi |
| Satellite / long delay | `wireless.satellite_link` slant-range geometry (GEO ~238.7 ms one way at zenith) | done for propagation; no PEP/DAMA/rain fade | test_satellite_delays |
| Mobile IP | `wireless.mobile_ip` RFC 5944 handoff latency, RFC 2003 tunnel MTU, triangle penalty | partial: analytic model only; no real HA/FA daemons | test_mobile_ip |
| MANET AODV/OLSR/DSR | `wireless.manet_daemons` probes installed daemons; none is shipped. FRR babeld (already in driver daemon list) works on ad-hoc links | not-possible here: no AODV/OLSR/DSR daemon in the environment (measured probe reports missing) | test_manet_probe_honest |

Deferred: UI link-type picker (catalog is served at `/api/opnet/l2wan/link-types`; the React app was not
rebuilt to avoid touching `lab/web-react`), asymmetric up/down rates, real-Mininet verification of
generated `tc netem rate ... cellsize` commands (kernel must support netem packet overhead options; not run here).
Test note: run pytest from the repo root (`python -m pytest lab/tests`); 16 pre-existing macOS-only failures
(`os.sched_getaffinity`, `/private` tmp paths) are unrelated to this slice.
