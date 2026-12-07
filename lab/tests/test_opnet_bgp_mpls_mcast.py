"""Tests for the OPNET bgp-mpls-mcast slice: config generation, validation and statistics parsing.

Statistics parsers are exercised against fixtures that follow the FRR/Linux output formats; no
numbers are fabricated by the code under test (values come only from the supplied text).
"""

import json

import pytest

from lab.bgp import frr_config, validate_bgp
from lab.mcast import frr_config_lines, validate_project as mcast_validate
from lab.opnet.bgp_mpls_mcast import bgp_policy, mcast_ext, mpls, stats


# ───────────────────────── BGP ─────────────────────────

def _bgp(**kw):
    b = {"asn": 65001, "router_id": "1.1.1.1",
         "neighbors": [{"ip": "10.0.0.2", "remote_as": 65001}, {"ip": "10.0.1.2", "remote_as": 65002}],
         "networks": ["10.1.0.0/24"]}
    b.update(kw)
    return b


def test_base_config_unchanged_without_extensions():
    out = frr_config(_bgp())
    assert out.startswith("router bgp 65001")
    assert "route-map" not in out and "confederation" not in out


def test_route_reflector_cluster_and_client():
    b = _bgp()
    b["cluster_id"] = "1.1.1.1"
    b["neighbors"][0]["route_reflector_client"] = True
    out = frr_config(b)
    assert " bgp cluster-id 1.1.1.1" in out
    assert "  neighbor 10.0.0.2 route-reflector-client" in out
    assert out.index("router bgp 65001") < out.index("route-reflector-client")


def test_confederation_precedes_neighbors():
    out = frr_config(_bgp(asn=65010, confederation={"identifier": 100, "peers": [65011, 65012]}))
    assert " bgp confederation identifier 100" in out
    assert " bgp confederation peers 65011 65012" in out
    assert out.index("confederation identifier") < out.index("neighbor 10.0.0.2 remote-as")


def test_policy_route_map_localpref_med_prepend_community():
    b = _bgp(
        prefix_lists={"PL-CUST": [{"seq": 5, "action": "permit", "prefix": "10.0.0.0/8", "ge": 16, "le": 24}]},
        as_path_lists={"AP-1": [{"action": "permit", "regex": "^65002_"}]},
        community_lists={"CL-1": [{"action": "permit", "communities": ["65002:100"]}]},
        route_maps={"IN": [{"seq": 10, "action": "permit", "match": {"prefix_list": "PL-CUST", "community": "CL-1"},
                            "set": {"local_pref": 200, "metric": 50, "as_path_prepend": [65001, 65001],
                                    "community": ["65001:7"], "community_additive": True, "origin": "igp"}},
                           {"seq": 20, "action": "deny"}]})
    b["neighbors"][1].update(route_map_in="IN", send_community="both", soft_reconfig_in=True,
                             maximum_prefix={"limit": 100, "warning_only": True},
                             timers={"keepalive": 10, "hold": 30}, advertisement_interval=5)
    out = frr_config(b)
    for line in ("ip prefix-list PL-CUST seq 5 permit 10.0.0.0/8 ge 16 le 24",
                 "bgp as-path access-list AP-1 permit ^65002_",
                 "bgp community-list standard CL-1 permit 65002:100",
                 "route-map IN permit 10", " match ip address prefix-list PL-CUST", " match community CL-1",
                 " set local-preference 200", " set metric 50", " set as-path prepend 65001 65001",
                 " set community 65001:7 additive", " set origin igp", "route-map IN deny 20",
                 "  neighbor 10.0.1.2 route-map IN in", "  neighbor 10.0.1.2 send-community both",
                 "  neighbor 10.0.1.2 soft-reconfiguration inbound",
                 "  neighbor 10.0.1.2 maximum-prefix 100 warning-only",
                 " neighbor 10.0.1.2 timers 10 30", " neighbor 10.0.1.2 advertisement-interval 5"):
        assert line in out, line
    assert out.index("route-map IN permit 10") < out.index("router bgp 65001")   # policy defined first


def test_global_bestpath_timers_multipath_aggregate():
    out = frr_config(_bgp(timers={"keepalive": 20, "hold": 60}, default_local_pref=150, graceful_restart=True,
                          bestpath={"always_compare_med": True, "as_path_multipath_relax": True},
                          maximum_paths={"ebgp": 4, "ibgp": 2},
                          aggregates=[{"prefix": "10.1.0.0/16", "summary_only": True, "as_set": True}]))
    for line in (" timers bgp 20 60", " bgp default local-preference 150", " bgp graceful-restart",
                 " bgp always-compare-med", " bgp bestpath as-path multipath-relax", "  maximum-paths 4",
                 "  maximum-paths ibgp 2", "  aggregate-address 10.1.0.0/16 as-set summary-only"):
        assert line in out, line


@pytest.mark.parametrize("patch,msg", [
    ({"route_maps": {"X": [{"match": {"prefix_list": "nope"}}]}}, "aniqlanmagan"),
    ({"timers": {"keepalive": 100, "hold": 30}}, "keepalive"),
    ({"cluster_id": "not-an-id"}, "cluster_id"),
    ({"confederation": {"identifier": 0}}, "ASN"),
    ({"prefix_lists": {"P": [{"action": "permit", "prefix": "10.0.0.0/8", "ge": 30, "le": 20}]}}, "ge"),
    ({"community_lists": {"C": [{"action": "permit", "communities": ["bad"]}]}}, "community"),
])
def test_bad_policy_rejected(patch, msg):
    with pytest.raises(ValueError, match=msg):
        frr_config(_bgp(**patch))


def test_unknown_policy_name_on_neighbor_rejected():
    b = _bgp(route_maps={"OTHER": [{"seq": 10, "action": "permit"}]})
    b["neighbors"][0]["route_map_out"] = "MISSING"
    with pytest.raises(ValueError, match="aniqlanmagan"):
        frr_config(b)


def test_legacy_descriptive_route_map_names_are_not_rendered():
    """Existing city topologies name route-maps without defining them; they must keep validating."""
    b = _bgp()
    b["neighbors"][0].update(route_map_in="RM-X", description="peer", send_community="both")
    out = frr_config(b)
    assert "RM-X" not in out and "send-community both" in out
    assert validate_bgp({"devices": {"r1": {"type": "router", "config": {"daemons": ["bgpd"], "bgp": b}}}}) == []


def test_validate_bgp_hook_reports_extension_errors():
    proj = {"devices": {"r1": {"type": "router", "config": {"daemons": ["bgpd"], "bgp": _bgp(timers={"keepalive": 100, "hold": 30})}}}}
    errs = validate_bgp(proj)
    assert any("keepalive" in e for e in errs)
    proj["devices"]["r1"]["config"]["bgp"] = _bgp(cluster_id="9.9.9.9")
    assert validate_bgp(proj) == []


def test_bgp_stats_use_only_supplied_json():
    summary = {"ipv4Unicast": {"ribCount": 7, "peers": {
        "10.0.0.2": {"state": "Established", "pfxRcd": 3}, "10.0.1.2": {"state": "Active", "pfxRcd": 0}}}}
    neigh = {"10.0.0.2": {"connectionsDropped": 2, "messageStats": {"updatesSent": 4, "updatesRecv": 5,
             "keepalivesSent": 9, "notificationsSent": 1, "opensSent": 2},
             "addressFamilyInfo": {"ipv4Unicast": {"acceptedPrefixCounter": 3}}}}
    recv = {"totalRoutes": 5, "routes": {}}
    answers = {"show bgp summary json": json.dumps(summary), "show bgp neighbors json": json.dumps(neigh),
               "show bgp ipv4 unicast neighbors 10.0.0.2 received-routes json": json.dumps(recv)}
    out = {s["name"]: s for s in stats.collect_bgp(lambda c: answers.get(c, ""), "r1")}
    assert out["BGP.Established Sessions (sessions)"]["value"] == 1
    assert out["BGP.Routing Table Size (routes)"]["value"] == 7
    assert out["bgp.Updates Sent"]["value"] == 4
    assert out["BGP.Session Flaps (count)"]["value"] == 2
    assert out["BGP.Policy Discards"]["value"] == 2          # 5 received - 3 accepted
    assert all(s["source"] == "measured" for s in out.values())


def test_policy_discards_none_when_received_routes_missing():
    neigh = {"10.0.0.2": {"messageStats": {}, "addressFamilyInfo": {"ipv4Unicast": {"acceptedPrefixCounter": 3}}}}
    ans = {"show bgp summary json": json.dumps({"ipv4Unicast": {"peers": {}}}), "show bgp neighbors json": json.dumps(neigh)}
    out = {s["name"]: s for s in stats.collect_bgp(lambda c: ans.get(c, ""), "r1")}
    assert out["BGP.Policy Discards"]["value"] is None
    assert "soft_reconfig_in" in out["BGP.Policy Discards"]["note"]


def test_no_bgpd_reports_none_not_zero():
    out = stats.collect_bgp(lambda c: "", "r1")
    assert out[0]["value"] is None and out[0]["note"]


def test_tcpdump_bgp_parser_both_formats():
    txt = "\n".join([
        "100.0 IP 10.0.0.1.179 > 10.0.0.2.50000: tcp 19",           # -q, sent
        "100.5 IP 10.0.0.2.50000 > 10.0.0.1.179: tcp 57",           # received
        "101.0 IP 10.0.0.2.50000 > 10.0.0.1.179: Flags [.], ack 1, win 1, length 0",   # pure ACK, ignored
        "102.0 IP 10.0.0.1.179 > 10.0.0.2.50000: Flags [P.], seq 1:24, ack 1, win 1, length 23",
        "103.0 IP 10.0.0.1.80 > 10.0.0.2.50000: tcp 999",           # not BGP
    ])
    r = stats.parse_tcpdump_bgp(txt, {"10.0.0.1"})
    assert (r["sent_bytes"], r["sent_pkts"], r["received_bytes"], r["received_pkts"]) == (42, 2, 57, 1)


def test_rates_between_snapshots_and_counter_reset():
    mk = lambda v: [{"name": "bgp.Updates Sent", "value": v, "scope": "r1", "kind": "counter", "unit": "messages"}]
    r = stats.rates(mk(10), mk(30), 5)
    assert r[0]["value"] == 4 and r[0]["kind"] == "rate"
    assert stats.rates(mk(30), mk(10), 5) == []       # daemon restarted -> no negative rate
    with pytest.raises(ValueError):
        stats.rates(mk(1), mk(2), 0)


def test_catalog_documented_names_match_doc03():
    for n in ("BGP.Traffic Received (bits/sec)", "BGP.Policy Discards", "bgp.Updates Sent",
              "IP.Multicast Traffic Dropped (bits)"):
        assert stats.CATALOG[n]["documented"]
    assert all(set(v) >= {"unit", "kind", "measure", "documented"} for v in stats.CATALOG.values())


# ───────────────────────── MPLS ─────────────────────────

def test_ldp_config_lines():
    m = {"ldp": {"router_id": "1.1.1.1", "transport_address": "1.1.1.1", "hello_holdtime": 15, "hello_interval": 5,
                 "session_holdtime": 180, "label_allocate": "host-routes", "explicit_null": True,
                 "targeted_neighbors": ["3.3.3.3"], "passwords": {"2.2.2.2": "pw"}}}
    lines = mpls.ldp_frr_lines(m, ["r1-eth1"])
    for l in ("mpls ldp", " router-id 1.1.1.1", " neighbor 2.2.2.2 password pw", " address-family ipv4",
              "  discovery transport-address 1.1.1.1", "  discovery hello holdtime 15", "  discovery hello interval 5",
              "  session holdtime 180", "  label local allocate host-routes", "  label local advertise explicit-null",
              "  neighbor 3.3.3.3 targeted", "  interface r1-eth1"):
        assert l in lines, l


def test_sysctl_cmds_include_vrf_and_ifaces():
    c = mpls.sysctl_cmds({"platform_labels": 5000}, ["r1-eth1"], ["red"])
    assert "sysctl -qw net.mpls.platform_labels=5000" in c
    assert "sysctl -qw net.mpls.conf.r1-eth1.input=1" in c and "sysctl -qw net.mpls.conf.red.input=1" in c


def test_te_tunnel_plan_four_hops_with_php():
    hops = [{"router": "r1", "dev": "r1-eth1", "via": "10.0.12.2"}, {"router": "r2", "dev": "r2-eth2", "via": "10.0.23.3"},
            {"router": "r3", "dev": "r3-eth2", "via": "10.0.34.4"}, {"router": "r4"}]
    plan = mpls.plan_te_tunnel("t1", hops, "10.9.9.0/24")
    r1, r2, r3 = (mpls.static_lsp_cmds(plan[k]) for k in ("r1", "r2", "r3"))
    lbl = plan["r2"][0]["in_label"]
    assert r1 == [f"ip route replace 10.9.9.0/24 encap mpls {lbl} via inet 10.0.12.2 dev r1-eth1"]
    assert r2 == [f"ip -f mpls route replace {lbl} as {lbl + 1} via inet 10.0.23.3 dev r2-eth2"]
    assert r3 == [f"ip -f mpls route replace {lbl + 1} via inet 10.0.34.4 dev r3-eth2"]    # PHP pop
    assert mpls.static_lsp_cmds(plan["r4"]) == []


def test_te_tunnel_rejects_bad_input():
    with pytest.raises(ValueError):
        mpls.plan_te_tunnel("t", [{"router": "r1"}], "10.0.0.0/8")
    with pytest.raises(ValueError):
        mpls.plan_te_tunnel("t", [{"router": "r1", "dev": "e", "via": "x"}, {"router": "r2"}], "10.0.0.0/8")


def test_l3vpn_generation():
    l3 = {"vrfs": [{"name": "red", "table": 10, "interfaces": ["r1-eth2"], "rd": "65000:1",
                    "rt_import": ["65000:1"], "rt_export": ["65000:1"]}], "vpnv4_neighbors": ["3.3.3.3"]}
    assert "ip link add red type vrf table 10" in mpls.vrf_linux_cmds(l3)
    assert "ip link set r1-eth2 master red" in mpls.vrf_linux_cmds(l3)
    lines = mpls.l3vpn_frr_lines(65000, l3)
    for l in ("router bgp 65000 vrf red", "  label vpn export auto", "  rd vpn export 65000:1",
              "  rt vpn import 65000:1", "  rt vpn export 65000:1", "  export vpn", "  import vpn",
              " address-family ipv4 vpn", "  neighbor 3.3.3.3 activate"):
        assert l in lines, l


@pytest.mark.parametrize("l3,msg", [
    ({"vrfs": [{"name": "r", "table": 254, "rd": "1:1", "rt_import": ["1:1"]}]}, "band"),
    ({"vrfs": [{"name": "r", "table": 5, "rd": "bad", "rt_import": ["1:1"]}]}, "rd"),
    ({"vrfs": [{"name": "r", "table": 5, "rd": "1:1"}]}, "route-target"),
])
def test_l3vpn_validation(l3, msg):
    with pytest.raises(ValueError, match=msg):
        mpls.vrf_linux_cmds(l3)
        mpls.l3vpn_frr_lines(1, l3)


def test_mpls_project_validation():
    dev = {"type": "router", "config": {"daemons": ["ldpd"], "mpls": {"ldp": {"router_id": "1.1.1.1"}}}}
    assert mpls.validate_project({"devices": {"r1": dev}}) == []
    dev["config"]["daemons"] = []
    assert any("ldpd" in e for e in mpls.validate_project({"devices": {"r1": dev}}))
    host = {"type": "host", "config": {"mpls": {"ldp": {}}}}
    assert mpls.validate_project({"devices": {"h": host}})


def test_not_possible_documented():
    assert "rsvp_te_signalling" in mpls.NOT_POSSIBLE and mpls.NOT_POSSIBLE["rsvp_te_signalling"]["alternative"]


def test_mpls_stats_parsers():
    a = mpls.__name__ and stats.parse_mpls_afstats([{"stats64": {"rx_packets": 5, "tx_packets": 4, "rx_bytes": 500,
                                                                 "tx_bytes": 400, "rx_dropped": 1}}])
    assert a["found"] and a["rx_packets"] == 5 and a["rx_dropped"] == 1
    assert stats.parse_ldp_neighbors({"neighbors": [{"state": "OPERATIONAL"}, {"state": "NON EXISTENT"}]}) == \
        {"total": 2, "operational": 1}
    assert stats.parse_mpls_table({"16": {"installed": True}, "17": {"installed": False}}) == {"entries": 2, "installed": 1}
    ans = {"ip -j stats show group afstats subgroup mpls 2>/dev/null": "[]"}
    out = {s["name"]: s for s in stats.collect_mpls(lambda c: "", lambda c: ans.get(c, ""), "r1")}
    assert out["MPLS.Traffic Received (packets)"]["value"] is None            # no kernel stats -> None, not 0
    assert out["MPLS.Traffic Received (packets)"]["note"]


# ───────────────────────── multicast ─────────────────────────

def test_pim_extension_lines_and_global_rp_syntax():
    pim = {"rp": "10.0.0.1", "rps": [{"rp": "10.0.0.9", "group_range": "239.0.0.0/8"}],
           "igmp": {"version": 3, "query_interval": 30, "query_max_response_time": 50},
           "hello": {"interval": 10, "holdtime": 35}, "dr_priority": 5, "join_prune_interval": 30,
           "keep_alive_timer": 100, "spt_switchover": "never", "ssm_ranges": ["232.0.0.0/8"],
           "static_joins": [{"interface": "r1-eth2", "group": "239.1.1.1", "source": "10.1.1.1"}],
           "msdp_peers": [{"peer": "10.9.9.2", "source": "10.9.9.1"}]}
    lines = frr_config_lines("r1", {"pim": pim}, ["r1-eth1", "r1-eth2"])
    for l in ("ip pim rp 10.0.0.1 224.0.0.0/4", "ip pim rp 10.0.0.9 239.0.0.0/8", "ip pim join-prune-interval 30",
              "ip pim keep-alive-timer 100", "ip pim spt-switchover infinity-and-beyond",
              "ip prefix-list netlab-ssm seq 5 permit 232.0.0.0/8 le 32", "ip pim ssm prefix-list netlab-ssm",
              "ip msdp peer 10.9.9.2 source 10.9.9.1", "ip igmp version 3", "ip igmp query-interval 30",
              "ip igmp query-max-response-time 50", "ip pim hello 10 35", "ip pim drpriority 5",
              "ip igmp join 239.1.1.1 10.1.1.1"):
        assert l in lines, l
    i = lines.index("interface r1-eth1")
    assert "ip igmp join 239.1.1.1 10.1.1.1" not in lines[i:lines.index("exit", i)]     # only on r1-eth2
    assert not any(l.startswith("router pim") or " ip pim rp " in l for l in lines)      # global rp syntax only


def test_pim_join_group_syntax_option():
    lines = frr_config_lines("r1", {"pim": {"join_syntax": "join-group", "static_joins": [{"interface": "e1", "group": "239.1.1.1"}]}}, ["e1"])
    assert "ip igmp join-group 239.1.1.1" in lines


def test_pim_dm_and_mospf_rejected_with_alternative():
    for mode in ("dm", "dvmrp", "mospf"):
        with pytest.raises(ValueError, match="Alternativ"):
            frr_config_lines("r1", {"pim": {"mode": mode}}, ["e1"])
    assert "pim_dm" in mcast_ext.NOT_POSSIBLE and "mospf" in mcast_ext.NOT_POSSIBLE


def test_pim_validate_project_reports_errors():
    proj = {"devices": {"r1": {"type": "router", "config": {"daemons": ["pimd"], "interfaces": {"e1": {"ip": "10.0.0.1/24"}},
                                                           "pim": {"mode": "dm"}}}}}
    assert any("dm" in e for e in mcast_validate(proj))
    proj["devices"]["r1"]["config"]["pim"] = {"static_joins": [{"interface": "e1", "group": "10.0.0.1"}]}
    assert any("multicast" in e for e in mcast_validate(proj))


def test_multicast_stats_from_proc_text():
    snmp = ("Igmp: InMsgs InErrors InQueries InReports OutMsgs\n"
            "Igmp: 10 0 4 6 12\n")
    mr = ("Group    Origin   Iif     Pkts    Bytes    Wrong Oifs\n"
          "010101EF 0A010101 1       100     100000   4     2:1\n"
          "020101EF 0A010102 1       50      50000    0     2:1\n")
    ans = {"cat /proc/net/snmp 2>/dev/null": snmp, "cat /proc/net/ip_mr_cache 2>/dev/null": mr}
    vty = {"show ip igmp groups json": json.dumps({"r1-eth2": {"239.1.1.1": {}, "239.2.2.2": {}}}),
           "show ip pim neighbor json": json.dumps({"r1-eth1": {"10.0.0.2": {}}}),
           "show ip pim interface traffic json": json.dumps({"r1-eth1": {"helloTx": 7, "helloRx": 6, "joinTx": 2, "joinRx": 1}})}
    out = {s["name"]: s for s in stats.collect_multicast(lambda c: vty.get(c, ""), lambda c: ans.get(c, ""), "r1")}
    assert out["IGMP.Messages Received (messages)"]["value"] == 10
    assert out["IGMP.Queries Received (messages)"]["value"] == 4
    assert out["IGMP.Groups Joined (groups)"]["value"] == 2
    assert out["PIM-SM.Neighbors (neighbors)"]["value"] == 1
    assert out["PIM-SM.Hello Traffic Sent (packets)"]["value"] == 7
    assert out["PIM-SM.Join/Prune Traffic Sent (packets)"]["value"] == 2
    assert out["IP.Multicast Routes (entries)"]["value"] == 2
    assert out["IP.Multicast Traffic Forwarded (bits)"]["value"] == 150000 * 8
    assert out["IP.Multicast Traffic Dropped (bits)"]["value"] == int(4 * (150000 / 150) * 8)
    assert "not queue drops" in out["IP.Multicast Traffic Dropped (bits)"]["note"]


def test_collect_all_dispatches_by_daemon():
    out = stats.collect_all(lambda c: "", lambda c: "", "r1", ["pimd"])
    assert out and all(s["name"].startswith(("IGMP", "PIM", "IP.Multicast")) for s in out)
    assert stats.collect_all(lambda c: "", lambda c: "", "r1", ["ospfd"]) == []


# ───────────────────────── API ─────────────────────────

def test_api_catalog_preview_and_stats():
    from fastapi import FastAPI
    from fastapi.testclient import TestClient
    from lab.opnet.bgp_mpls_mcast.api import build_router

    class NoStats:
        pass

    app = FastAPI()
    app.include_router(build_router(lambda: NoStats()))
    c = TestClient(app)
    cat = c.get("/api/opnet/bgp-mpls-mcast/catalog").json()
    assert "BGP.Policy Discards" in cat["statistics"] and "rsvp_te_signalling" in cat["not_possible"]
    r = c.post("/api/opnet/bgp-mpls-mcast/preview", json={"bgp": _bgp(cluster_id="1.1.1.1")})
    assert r.status_code == 200 and "bgp cluster-id" in r.json()["bgp"]
    r = c.post("/api/opnet/bgp-mpls-mcast/preview", json={"pim": {"mode": "dm"}})
    assert r.status_code == 400
    assert c.get("/api/opnet/bgp-mpls-mcast/stats/r1").status_code == 501
