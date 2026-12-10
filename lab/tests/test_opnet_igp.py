"""OPNET IGP slice: config generation, validation, profiles, IGRP, stats parsing (no root/FRR needed)."""

import struct

import pytest

from lab.isis import frr_config as isis_frr
from lab.opnet.igp import eigrp_cfg, hooks, igrp, profiles, rip_cfg, stats
from lab.opnet.igp.validate import SUPPORT, validate_project
from lab.ospf import frr_config as ospf_frr

IFS = {"eth0": {"ip": "10.0.0.1/24"}, "eth1": {"ip": "10.0.1.1/30"}}


def dev(daemons, **cfg):
    return {"type": "router", "id": 1, "config": {"daemons": daemons, "interfaces": IFS, **cfg}}


# ───────────── profiles ─────────────

def test_profiles_opnet_defaults():
    p = profiles.get("ospf", "opnet-default")
    assert (p["hello_interval"], p["dead_interval"], p["retransmit_interval"]) == (10, 40, 5)
    assert p["spf_throttle"]["delay_ms"] == 5000
    assert profiles.get("rip", "opnet-default")["update"] == 30
    assert profiles.get("eigrp", "opnet-default")["hello_interval"] == 5
    assert profiles.get("eigrp", "opnet-default")["hold_time"] == 15
    assert set(profiles.protocols()) >= {"ospf", "isis", "rip", "ripng", "eigrp", "igrp"}


def test_profile_unknown_and_copy():
    with pytest.raises(KeyError):
        profiles.get("ospf", "nope")
    profiles.get("ospf", "lab-fast")["hello_interval"] = 99
    assert profiles.get("ospf", "lab-fast")["hello_interval"] == 1


# ───────────── OSPF ─────────────

def test_ospf_profile_overrides_p2p_fast_defaults():
    d = dev(["ospfd"], ospf={"profile": "opnet-default"})
    out = ospf_frr(d)
    body = out.split("interface eth1")[-1]
    # base emits 1/4 for the /30; extras re-emit 10/40 afterwards (last statement wins in FRR)
    assert body.rfind("hello-interval 10") > body.rfind("hello-interval 1\n")
    assert " timers throttle spf 5000 10000 10000" in out
    assert " timers lsa min-arrival 1000" in out
    assert " refresh timer 1800" in out
    assert " ip ospf retransmit-interval 5" in out and " ip ospf transmit-delay 1" in out


def test_ospf_areas_stub_nssa_vlink_range():
    d = dev(["ospfd"], ospf={"areas": {
        "1": {"type": "totally-stub", "default_cost": 5, "ranges": [{"prefix": "10.1.0.0/16", "cost": 20}]},
        "2": {"type": "nssa"}, "3": {"type": "totally-nssa"},
        "4": {"virtual_links": ["2.2.2.2"]},
        "0.0.0.9": {"ranges": [{"prefix": "10.9.0.0/16", "not_advertise": True}]}}})
    out = ospf_frr(d)
    for line in (" area 1 stub no-summary", " area 1 default-cost 5", " area 1 range 10.1.0.0/16 cost 20",
                 " area 2 nssa", " area 3 nssa no-summary", " area 4 virtual-link 2.2.2.2",
                 " area 0.0.0.9 range 10.9.0.0/16 not-advertise"):
        assert line in out


@pytest.mark.parametrize("ospf,msg", [
    ({"areas": {"0": {"type": "stub"}}}, "backbone"),
    ({"areas": {"0": {"virtual_links": ["1.1.1.1"]}}}, "virtual link"),
    ({"areas": {"1": {"type": "stub", "virtual_links": ["1.1.1.1"]}}}, "virtual link"),
    ({"areas": {"1": {"default_cost": 3}}}, "stub/NSSA"),
    ({"areas": {"1": {"type": "weird"}}}, "type"),
    ({"spf_throttle": {"initial_holdtime_ms": 500, "max_holdtime_ms": 100}}, "max_holdtime"),
    ({"abr_type": "x"}, "abr_type"),
    ({"profile": "zzz"}, "unknown profile"),
    ({"interfaces": {"eth0": {"hello_interval": 10, "dead_interval": 10}}}, "dead_interval"),
    ({"interfaces": {"eth0": {"authentication": "simple"}}}, "auth_key"),
    ({"interfaces": {"eth0": {"transmit_delay": 0}}}, "transmit_delay"),
])
def test_ospf_validation_errors(ospf, msg):
    errs = validate_project({"devices": {"r1": dev(["ospfd"], ospf=ospf)}})
    assert any(msg in e for e in errs), errs
    with pytest.raises((ValueError, KeyError)):
        ospf_frr(dev(["ospfd"], ospf=ospf))


def test_ospf_auth_and_interface_attrs():
    d = dev(["ospfd"], ospf={"interfaces": {
        "eth0": {"authentication": "message-digest", "md5_keys": {"1": "secret"}, "mtu_ignore": True,
                 "retransmit_interval": 7, "transmit_delay": 2},
        "eth1": {"authentication": "simple", "auth_key": "pw"}}})
    out = ospf_frr(d)
    assert " ip ospf message-digest-key 1 md5 secret" in out
    assert " ip ospf authentication message-digest" in out
    assert " ip ospf authentication-key pw" in out
    assert " ip ospf mtu-ignore" in out and " ip ospf retransmit-interval 7" in out


def test_ospf_default_information_and_misc():
    out = ospf_frr(dev(["ospfd"], ospf={"default_information": {"originate": True, "always": True, "metric": 10,
                                                                "metric_type": 1},
                                        "auto_cost_reference_bandwidth": 1000, "rfc1583_compat": False}))
    assert " default-information originate always metric 10 metric-type 1" in out
    assert " auto-cost reference-bandwidth 1000" in out and " no compatible rfc1583" in out


def test_ospf_no_extras_leaves_base_output_unchanged():
    out = ospf_frr(dev(["ospfd"], ospf={"router_id": "1.1.1.1"}))
    assert out.count("router ospf") == 1


# ───────────── IS-IS ─────────────

def _isis_project(isis):
    d = dev(["isisd"], isis=isis)
    return {"devices": {"r1": d}}, d


def test_isis_profile_and_interface_options():
    proj, _ = _isis_project({"profile": "opnet-default",
                             "interfaces": {"eth0": {"priority": 100, "circuit_type": "level-2-only",
                                                      "csnp_interval": 5}}})
    out = isis_frr(proj, "r1")
    for line in (" lsp-gen-interval 5", " lsp-refresh-interval 900", " max-lsp-lifetime 1200",
                 " isis priority 100", " isis circuit-type level-2-only", " isis csnp-interval 5",
                 " isis psnp-interval 2"):
        assert line in out
    assert out.rindex("lsp-gen-interval 5") > out.index("lsp-gen-interval 1")


@pytest.mark.parametrize("isis", [
    {"lsp_refresh_interval": 2000, "max_lsp_lifetime": 1200},
    {"interfaces": {"eth0": {"priority": 200}}},
    {"interfaces": {"eth0": {"circuit_type": "x"}}},
    {"profile": "nope"},
])
def test_isis_extra_validation(isis):
    proj, d = _isis_project(isis)
    assert any("IS-IS" in e or "profile" in e for e in validate_project(proj))
    with pytest.raises((ValueError, KeyError)):
        isis_frr(proj, "r1")


def test_isis_overload_bit():
    proj, _ = _isis_project({"set_overload_bit": True})
    assert " set-overload-bit" in isis_frr(proj, "r1")


# ───────────── RIP / RIPng ─────────────

def test_rip_extras():
    from lab.drivers.mininet_driver import rip_frr_config
    d = dev(["ripd"], rip={"profile": "opnet-default", "default_information_originate": True,
                           "default_metric": 3, "distance": 100,
                           "interfaces": {"eth0": {"send_version": "1 2", "receive_version": "2"}}})
    out = rip_frr_config(d)
    for line in (" timers basic 30 180 60", " default-information originate", " default-metric 3",
                 " distance 100", " ip rip send version 1 2", " ip rip receive version 2",
                 " ip split-horizon poisoned-reverse"):
        assert line in out
    assert "no validate-source" not in out


def test_rip_validation():
    for bad in ({"version": 3}, {"default_metric": 99}, {"split_horizon": "x"},
                {"interfaces": {"eth0": {"send_version": "9"}}}):
        assert rip_cfg.validate_rip(bad), bad


def test_ripng_block():
    d = dev(["ripngd"], ripng={"profile": "lab-fast", "interfaces": ["eth0"], "redistribute": ["connected"]})
    out = rip_cfg.ripng_config(d)
    assert "router ripng" in out and " timers basic 5 15 10" in out and " network eth0" in out
    assert " redistribute connected" in out
    assert rip_cfg.ripng_config(dev(["zebra"], ripng={})) == ""
    assert rip_cfg.validate_ripng({"redistribute": ["bogus"]})


# ───────────── EIGRP ─────────────

def test_eigrp_config():
    d = dev(["eigrpd"], eigrp={"asn": 100, "profile": "opnet-default", "router_id": "1.1.1.1",
                               "passive_interfaces": ["eth1"], "variance": 2,
                               "interfaces": {"eth0": {"bandwidth_kbps": 1544, "delay_usec": 20000,
                                                        "summary_addresses": ["10.0.0.0/16"]}}})
    out = eigrp_cfg.frr_config(d)
    for line in ("router eigrp 100", " eigrp router-id 1.1.1.1", " metric weights 0 1 0 1 0 0",
                 " variance 2", " network 10.0.0.0/24", " passive-interface eth1",
                 " ip hello-interval eigrp 100 5", " ip hold-time eigrp 100 15", " bandwidth 1544",
                 " delay 2000", " ip summary-address eigrp 100 10.0.0.0/16"):
        assert line in out, line


@pytest.mark.parametrize("eigrp", [{}, {"asn": 0}, {"asn": 1, "k_values": [1, 2]},
                                   {"asn": 1, "hello_interval": 10, "hold_time": 5},
                                   {"asn": 1, "redistribute": ["bogus"]}, {"asn": 1, "profile": "x"}])
def test_eigrp_validation(eigrp):
    assert eigrp_cfg.validate(eigrp)


def test_eigrp_requires_daemon():
    assert eigrp_cfg.frr_config(dev(["zebra"], eigrp={"asn": 1})) == ""


# ───────────── IGRP ─────────────

def test_igrp_not_possible_and_labelled():
    assert SUPPORT["igrp"]["status"] == "not-possible"
    m = igrp.igrp_metric(1544, 20000)
    assert m["source"] == "analytic"
    assert m["value"] == round(10_000_000 / 1544 + 2000)  # default K: BW + delay (10 us units)
    assert igrp.eigrp_metric(1544, 20000)["value"] == 256 * m["value"]
    emu = igrp.emulate_with_eigrp({"k_values": [1, 0, 1, 0, 0]})
    assert emu["source"] == "emulated-by-eigrp" and emu["eigrp"]["asn"] == 100
    assert eigrp_cfg.validate(emu["eigrp"]) == []
    errs = validate_project({"devices": {"r": dev(["zebra"], igrp={"asn": 1})}})
    assert any("IGRP" in e for e in errs)
    with pytest.raises(ValueError):
        igrp.igrp_metric(0, 1)


# ───────────── stats from real packet bytes ─────────────

def eth(payload, ethertype=0x0800, src=b"\xaa" * 6):
    return b"\x01\x00\x5e\x00\x00\x05" + src + struct.pack("!H", ethertype) + payload


def ipv4(proto, payload, src="10.0.0.1", dst="224.0.0.5"):
    s = bytes(map(int, src.split("."))); d = bytes(map(int, dst.split(".")))
    return struct.pack("!BBHHHBBH", 0x45, 0, 20 + len(payload), 0, 0, 1, proto, 0) + s + d + payload


def pcap(frames, linktype=1):
    out = struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, linktype)
    for ts, f in frames:
        out += struct.pack("<IIII", int(ts), int((ts % 1) * 1e6), len(f), len(f)) + f
    return out


def ospf_pkt(typ, n=44):
    return bytes([2, typ]) + b"\0" * (n - 2)


def test_ospf_stats_from_pcap():
    frames = [
        (0.0, eth(ipv4(89, ospf_pkt(1, 44)))),                       # hello sent
        (1.0, eth(ipv4(89, ospf_pkt(1, 44), src="10.0.0.2"))),       # hello received
        (2.0, eth(ipv4(89, ospf_pkt(4, 100), dst="224.0.0.5"))),     # LSU multicast sent
        (4.0, eth(ipv4(89, ospf_pkt(4, 100), dst="10.0.0.2"))),      # LSU unicast sent
    ]
    summ = stats.summarize(pcap(frames), local_ips={"10.0.0.1"})
    assert summ["capture_window_s"] == pytest.approx(4.0)
    rows = {r["name"]: r for r in stats.opnet_statistics(summ, "OSPF")}
    assert rows["OSPF Advanced.Hello Traffic Sent (packets)"]["value"] == 1
    assert rows["OSPF Advanced.Hello Traffic Sent (bits)"]["value"] == 44 * 8
    assert rows["OSPF Advanced.Link State Update (Multicast) Traffic Sent (packets)"]["value"] == 1
    assert rows["OSPF Advanced.Link State Update (Unicast) Traffic Sent (packets)"]["value"] == 1
    assert rows["OSPF.Traffic Sent (bits/sec)"]["value"] == pytest.approx((44 + 100 + 100) * 8 / 4.0)
    assert rows["OSPF.Traffic Received (packets)"]["value"] == 1
    assert all(r["source"] == "measured" for r in rows.values())
    assert rows["OSPF.Traffic Sent (bits)"]["opnet_name_verified"] is True


def test_no_rate_when_window_zero():
    summ = stats.summarize(pcap([(0.0, eth(ipv4(89, ospf_pkt(1))))]), local_ips={"10.0.0.1"})
    names = {r["name"] for r in stats.opnet_statistics(summ, "OSPF")}
    assert "OSPF.Traffic Sent (packets)" in names
    assert not any("bits/sec" in n for n in names)


def test_eigrp_rip_isis_classification():
    eig_hello = bytes([2, 5]) + b"\0" * 10 + b"\0\0\0\0\0\0\0\0" + b"\0" * 8     # len 28, ack 0
    eig_ack = bytes([2, 5]) + b"\0" * 10 + b"\0\0\0\1" + b"\0" * 4                # len 20, ack set
    udp = lambda port, body: struct.pack("!HHHH", port, port, 8 + len(body), 0) + body  # noqa: E731
    isis_llc = b"\xfe\xfe\x03" + bytes([0x83, 27, 1, 0, 17, 1, 0, 0]) + b"\0" * 10
    frames = [
        eth(ipv4(88, eig_hello, dst="224.0.0.10")), eth(ipv4(88, eig_ack, dst="10.0.0.2")),
        eth(ipv4(17, udp(520, bytes([2, 2, 0, 0]) + b"\0" * 20), dst="224.0.0.9")),
        eth(isis_llc, ethertype=len(isis_llc)),
    ]
    got = [stats.classify(f) for f in frames]
    assert (got[0]["proto"], got[0]["kind"]) == ("EIGRP", "Hello")
    assert got[1]["kind"] == "Acknowledgement"
    assert (got[2]["proto"], got[2]["kind"], got[2]["bits"]) == ("RIP", "Response", 24 * 8)
    assert (got[3]["proto"], got[3]["kind"]) == ("ISIS", "P2P Hello")
    assert stats.classify(eth(b"\x45" + b"\0" * 30, ethertype=0x0806)) is None
    rows = stats.opnet_statistics(stats.summarize(pcap([(0, f) for f in frames])), "RIP")
    assert any(r["name"].startswith("RIP.Traffic Observed") for r in rows)


def test_pcap_rejects_garbage_and_unknown_protocol():
    with pytest.raises(ValueError):
        list(stats.read_pcap(b"x" * 30))
    with pytest.raises(ValueError):
        stats.opnet_statistics({"counts": {}, "capture_window_s": 0}, "BGP")


def test_tcpdump_cmd():
    cmd = stats.tcpdump_cmd("eth0", 10, "/tmp/x.pcap")
    assert "ip proto 89" in cmd and "udp port 520" in cmd and cmd.startswith("timeout 10 tcpdump")


# ───────────── vtysh parsers ─────────────

def test_vtysh_parsers():
    nb = '{"neighbors":{"2.2.2.2":[{"nbrState":"Full/DR","ifaceName":"eth0:10.0.0.1","ifaceAddress":"10.0.0.2"}]}}'
    assert stats.ospf_neighbors("junk\n" + nb)[0]["state"] == "Full"
    it = ('{"interfaces":{"eth0":{"timerMsecs":10000,"timerDeadSecs":40,"timerRetransmitSecs":5,'
          '"transmitDelaySecs":1,"cost":10,"priority":1}}}')
    actual = stats.ospf_interface_timers(it)
    assert actual["eth0"]["hello_interval"] == 10
    assert stats.verify_applied({"eth0": {"hello_interval": 10, "dead_interval": 40}}, actual) == []
    assert stats.verify_applied({"eth0": {"dead_interval": 4}, "eth9": {}}, actual)
    isis = '{"areas":[{"area":"CORE","circuits":[{"adj":"r2","interface":"eth0","level":2,"state":"Up"}]}]}'
    assert stats.isis_neighbors(isis)[0]["state"] == "Up"
    rip = 'Sending updates every 30 seconds with +/-50%, next due in 5 seconds\n Timeout after 180 seconds, garbage collect after 120 seconds'
    assert stats.rip_timers(rip) == {"update": 30, "timeout": 180, "garbage": 120}
    assert stats.eigrp_neighbors("H   Address   Interface  Hold\n0   10.0.0.2   eth0   14 00:00:10\n")[0]["interface"] == "eth0"


# ───────────── hooks ─────────────

def test_hooks_snapshot_and_isolation():
    seen = []
    hooks.subscribe("stats_sample", lambda e, p: seen.append(p["protocol"]))
    hooks.subscribe("stats_sample", lambda e, p: 1 / 0)  # failing observer must not break the emitter
    snap = hooks.snapshot(lambda c: "out:" + c, "r1", "ospf")
    assert seen == ["ospf"] and "show ip ospf neighbor json" in snap["neighbors"]
    with pytest.raises(ValueError):
        hooks.subscribe("nope", print)


def test_legacy_descriptive_areas_are_ignored():
    d = dev(["ospfd"], ospf={"areas": {"0.0.0.0": ["10.0.0.0/16"]}})
    assert validate_project({"devices": {"r1": d}}) == []
    assert "area 0.0.0.0" not in ospf_frr(d)


def test_api_router_functions():
    from lab.opnet.igp import api
    assert "ospf" in api.get_profiles() and api.get_support()["igrp"]["status"] == "not-possible"
    proj = {"devices": {"r1": dev(["ospfd"], ospf={"areas": {"1": {"type": "stub"}}})}}
    assert api.post_validate(proj)["ok"] is True
    assert "area 1 stub" in api.post_preview({"project": proj, "device": "r1", "protocol": "ospf"})["config"]
    assert api.post_preview({"protocol": "igrp"})["ok"] is False
