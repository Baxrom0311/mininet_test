"""OPNET ip-services slice: qdisc->tc, IP stats, route policy, NAT, analytic CPU, API."""
import pytest
from fastapi.testclient import TestClient

from lab.opnet.ip_services import cpu_model, ip_stats, nat, qdisc, route_policy
from lab.firewall import iptables_argv


# ---- qdisc ----
def test_fifo_wfq_fqcodel_red_roots():
    assert qdisc.build_tc("r1-eth0", "fifo", {"limit": 50}) == [
        ["tc", "qdisc", "replace", "dev", "r1-eth0", "root", "pfifo", "limit", "50"]]
    assert "sfq" in qdisc.build_tc("e0", "wfq")[0]
    assert "fq_codel" in qdisc.build_tc("e0", "fq_codel")[0]
    red = qdisc.build_tc("e0", "red", {"rate_mbit": 10})[0]
    assert red[red.index("root") + 1] == "red" and "ecn" in red and "min" in red


def test_pq_maps_ef_to_band1():
    cmds = qdisc.build_tc("e0", "pq")
    assert cmds[0][:8] == ["tc", "qdisc", "replace", "dev", "e0", "root", "handle", "1:"]
    ef = [c for c in cmds if c[:3] == ["tc", "filter", "add"] and "0xb8" in c]
    assert ef and ef[0][-1] == "1:1"
    be = [c for c in cmds if "0x48" in c]            # af21 = 18 -> 0x48 -> band 3
    assert be and be[0][-1] == "1:3"


def test_diffserv_and_cbwfq():
    d = qdisc.build_tc("e0", "diffserv", {"rate_mbit": 100})
    assert d[0][-3:] == ["htb", "default", "99"]
    assert any("red" in c and "ecn" in c for c in d)
    rates = [float(c[c.index("rate") + 1][:-4]) for c in d if c[:3] == ["tc", "class", "replace"] and "1:1" not in c[7:8]
             and c[c.index("classid") + 1] in ("1:10", "1:11", "1:12")]
    assert abs(sum(rates) - 100) < 0.01
    cb = qdisc.build_tc("e0", "cbwfq", {"rate_mbit": 10, "classes": [
        {"name": "v", "dscp": ["ef"], "weight": 3}, {"name": "d", "dscp": [0], "weight": 1, "leaf": "fq_codel"}]})
    assert any(c[c.index("classid") + 1:c.index("classid") + 2] == ["1:10"] and "7.500mbit" in c for c in cb if "classid" in c)


@pytest.mark.parametrize("dev,scheme,spec", [
    ("bad name;", "fifo", {}), ("e0", "nope", {}), ("e0", "cbwfq", {"rate_mbit": 10}),
    ("e0", "diffserv", {}), ("e0", "fifo", {"limit": 0}), ("e0", "pq", {"high": ["zz"]}),
    ("e0", "red", {"probability": 5}),
])
def test_qdisc_rejects(dev, scheme, spec):
    with pytest.raises(ValueError):
        qdisc.build_tc(dev, scheme, spec)


def test_parse_tc_queue_stats():
    r = qdisc.parse_tc_queue_stats([{"kind": "htb", "handle": "1:", "qlen": 2, "backlog": 3000, "drops": 4,
                                     "packets": 10, "bytes": 15000}])
    assert r["source"] == "measured" and r["opnet"]["IP.Queue Size (packets)"] == 2


# ---- ip stats ----
PING = """64 bytes from 10.0.2.10: icmp_seq=1 ttl=62 time=4.0 ms
64 bytes from 10.0.2.10: icmp_seq=2 ttl=62 time=6.0 ms"""


def test_ping_stats_hops_delay():
    r = ip_stats.ping_ip_stats(PING)
    assert r["IP.Number of Hops"]["value"] == 3          # 64-62+1
    assert r["IP.End-to-end Delay"]["value"] == pytest.approx(0.0025)
    assert "RTT/2" in r["IP.End-to-end Delay"]["estimate"]
    assert ip_stats.ping_ip_stats("nothing")["IP.Number of Hops"] is None


def test_snmp_dropped_delta():
    a = "Ip: Forwarding InDiscards OutDiscards InNoRoutes\nIp: 1 1 2 3\n"
    b = "Ip: Forwarding InDiscards OutDiscards InNoRoutes\nIp: 1 4 2 10\n"
    r = ip_stats.traffic_dropped(ip_stats.parse_snmp_ip(a), ip_stats.parse_snmp_ip(b))
    assert r["value"] == 10 and r["source"] == "measured"


# ---- routes ----
def test_admin_distance_selection_and_override():
    c = [{"prefix": "10.0.0.0/24", "proto": "ospf", "metric": 10},
         {"prefix": "10.0.0.0/24", "proto": "rip", "metric": 1},
         {"prefix": "10.0.0.0/24", "proto": "static", "metric": 0, "ad": 0}]
    r = route_policy.select_rib(c)
    assert r["source"] == "analytic" and r["rib"][0]["proto"] == "static"
    r2 = route_policy.select_rib(c, {"static": 130})          # floating static loses to ospf (110)
    assert r2["rib"][0]["proto"] == "ospf" and len(r2["rejected"]) == 2
    assert route_policy.lookup([{"prefix": "10.0.0.0/8", "proto": "ospf"}, {"prefix": "10.1.0.0/16", "proto": "rip"}],
                               "10.1.2.3")["proto"] == "rip"


def test_static_default_and_floating():
    assert route_policy.static_route_argv({"via": "10.0.0.1"}) == ["ip", "route", "replace", "default", "via", "10.0.0.1"]
    assert route_policy.static_route_argv({"dst": "2001:db8::/32", "via": "fe80::1", "dev": "e0"})[:2] == ["ip", "-6"]
    assert route_policy.frr_static_commands({"dst": "10.9.0.0/16", "via": "10.0.0.2", "distance": 200}) == \
        ["ip route 10.9.0.0/16 10.0.0.2 200"]
    with pytest.raises(ValueError):
        route_policy.static_route_argv({"dst": "10.0.0.0/8"})
    with pytest.raises(ValueError):
        route_policy.static_route_argv({"via": "10.0.0.1; rm -rf /"})


def test_redistribution():
    cmds = route_policy.redistribute_commands("ospf", [{"from": "static", "metric": 50, "metric_type": 1,
                                                        "route_map": "RM1"}, {"from": "rip"}])
    assert cmds == ["redistribute static metric 50 metric-type 1 route-map RM1", "redistribute rip"]
    for bad in ([{"from": "ospf"}], [{"from": "x"}], [{"from": "rip", "route_map": "a b;"}],
                [{"from": "static", "metric_type": 1}]):
        with pytest.raises(ValueError):
            route_policy.redistribute_commands("ospf" if bad[0].get("metric_type") is None else "rip", bad)
    pv = route_policy.redistribute_preview({"static": [{"prefix": "1.1.1.0/24"}]}, [{"from": "static"}], "ospf")
    assert pv["imported"][0]["metric"] == 20 and pv["source"] == "analytic"


def test_policy_routing():
    pol = [{"priority": 100, "from": "10.0.1.0/24", "table": 100, "via": "10.0.9.1"}]
    cmds = route_policy.policy_routing_argv(pol)
    assert cmds[-1] == ["ip", "rule", "add", "from", "10.0.1.0/24", "priority", "100", "lookup", "100"]
    assert route_policy.policy_decide(pol, {"src": "10.0.1.5", "dst": "8.8.8.8"})["table"] == 100
    assert route_policy.policy_decide(pol, {"src": "10.0.2.5", "dst": "8.8.8.8"})["table"] == 254
    with pytest.raises(ValueError):
        route_policy.policy_routing_argv([{"priority": 1, "table": 254, "from": "10.0.0.0/8"}])


# ---- nat ----
def test_nat_argv():
    a = nat.nat_argv([{"type": "snat", "src": "10.0.0.0/24", "out": "r1-eth2", "to": "203.0.113.1-203.0.113.9"},
                      {"type": "dnat", "in": "r1-eth2", "proto": "tcp", "dport": 80, "to": "10.0.0.10:8080"}])
    assert a[2][-2:] == ["--to-source", "203.0.113.1-203.0.113.9"]
    assert a[3][-3:] == ["DNAT", "--to-destination", "10.0.0.10:8080"]
    for bad in ({"type": "snat", "to": "1.1.1.1; ls"}, {"type": "dnat", "to": "10.0.0.1:99999"},
                {"type": "dnat", "dport": 80, "to": "10.0.0.1"}, {"type": "x", "to": "1.1.1.1"}):
        with pytest.raises(ValueError):
            nat.nat_argv([bad])


# ---- cpu ----
def test_cpu_analytic():
    r = cpu_model.router_view(500, 1000)
    assert r["source"] == "analytic" and r["cpu_utilization"] == 0.5
    assert r["mean_delay_s"] == pytest.approx(1 / 500)
    r = cpu_model.router_view(1000, 1000, memory_bytes=10_000, avg_pkt_bytes=1000)   # K=10, rho=1
    assert r["blocking_probability"] == pytest.approx(1 / 11)
    assert cpu_model.mm1k(2000, 1000)["stable"] is False
    with pytest.raises(ValueError):
        cpu_model.mm1k(1, 0)


# ---- firewall argv is what the driver executes ----
def test_firewall_argv_shell_free():
    dev = {"config": {"firewall": {"default": "drop", "rules": [
        {"chain": "forward", "action": "accept", "proto": "tcp", "dport": 80, "state": "new"}]}}}
    argv = iptables_argv(dev)
    assert all(isinstance(a, list) and a[0] == "iptables" for a in argv)
    assert ["iptables", "-A", "NETLAB-FWD", "-p", "tcp", "--dport", "80", "-m", "conntrack", "--ctstate", "NEW",
            "-j", "ACCEPT"] in argv


# ---- API ----
@pytest.fixture(scope="module")
def client():
    from lab.server import create_app
    return TestClient(create_app("demo"))


def test_api_endpoints(client):
    H = {"Origin": "http://testserver"}
    assert len(client.get("/api/opnet/ip/qdisc/schemes").json()["schemes"]) == 7
    r = client.post("/api/opnet/ip/qdisc/plan", json={"dev": "e0", "scheme": "wfq"}, headers=H)
    assert r.status_code == 200 and not r.json()["applied"]
    assert client.post("/api/opnet/ip/qdisc/plan", json={"dev": "e0", "scheme": "zzz"}, headers=H).status_code == 400
    r = client.post("/api/opnet/ip/qdisc/plan", json={"dev": "e0", "node": "r1", "apply": True}, headers=H)
    assert r.status_code == 409                                   # demo driver cannot apply
    r = client.post("/api/opnet/ip/cpu", json={"offered_pps": 10, "forwarding_rate_pps": 100})
    assert r.json()["source"] == "analytic"
    r = client.post("/api/opnet/ip/stats/ping", json={"text": PING})
    assert r.json()["IP.Number of Hops"]["value"] == 3
    r = client.post("/api/opnet/ip/routes/select", json={"candidates": [
        {"prefix": "10.0.0.0/24", "proto": "ospf", "metric": 1}], "lookup": "10.0.0.5"})
    assert r.json()["lookup"]["proto"] == "ospf"
