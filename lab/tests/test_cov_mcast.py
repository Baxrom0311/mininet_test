"""Coverage tests for lab.mcast — IP multicast / IGMP + PIM-SM model.

Covers: receivers_of, validate_app, validate_project, pim_ifaces,
        frr_config_lines, branch (via demo_section helpers), demo_section.
"""

import ipaddress
import pytest
import lab.mcast as mcast
from lab.drivers.demo_driver import Net


# ─── helpers ─────────────────────────────────────────────────────────────────

def _proj_with_devices(*devs):
    """Create minimal project dict with given device (name, dict) pairs."""
    return {"devices": dict(devs), "links": {}}


def _router_with_pim(name, rp="10.0.0.1", interfaces=None, iface_ip="10.0.1.1/24"):
    """Return (name, dev_dict) for a PIM-enabled router."""
    cfg = {"daemons": ["pimd"], "pim": {"rp": rp},
           "interfaces": {f"{name}-eth1": {"ip": iface_ip}}}
    if interfaces is not None:
        cfg["pim"]["interfaces"] = interfaces
    return name, {"type": "router", "config": cfg}


def _host(name):
    return name, {"type": "host"}


# ─── receivers_of ────────────────────────────────────────────────────────────

class TestReceiversOf:
    def test_list_format(self):
        a = {"dst": ["pc1", "pc2"]}
        assert mcast.receivers_of(a) == ["pc1", "pc2"]

    def test_string_format(self):
        a = {"dst": "pc1,pc2 , pc3"}
        assert mcast.receivers_of(a) == ["pc1", "pc2", "pc3"]

    def test_receivers_key_fallback(self):
        a = {"receivers": ["pc1"]}
        assert mcast.receivers_of(a) == ["pc1"]

    def test_none_dst_returns_empty(self):
        a = {}
        assert mcast.receivers_of(a) == []

    def test_non_dict_raises(self):
        with pytest.raises(ValueError, match="obyekt"):
            mcast.receivers_of("not_a_dict")

    def test_invalid_list_element_raises(self):
        with pytest.raises(ValueError):
            mcast.receivers_of({"dst": [123, "pc1"]})

    def test_empty_string_element_raises(self):
        with pytest.raises(ValueError):
            mcast.receivers_of({"dst": ["", "pc1"]})


# ─── validate_app ────────────────────────────────────────────────────────────

class TestValidateApp:
    def _valid_app(self):
        return {"id": "tv", "type": "mcast", "src": "srv1",
                "group": "239.1.1.1", "dst": ["pc1", "pc2"],
                "rate": "4Mbps", "size": 1000}

    def _proj(self):
        return {"devices": {"srv1": {"type": "server"},
                             "pc1": {"type": "host"},
                             "pc2": {"type": "host"}}}

    def test_valid_app_no_errors(self):
        errs = mcast.validate_app(self._proj(), self._valid_app())
        assert errs == []

    def test_non_dict_app(self):
        errs = mcast.validate_app(self._proj(), "bad")
        assert any("obyekt" in e for e in errs)

    def test_invalid_group_unicast(self):
        a = dict(self._valid_app(), group="10.0.0.1")
        errs = mcast.validate_app(self._proj(), a)
        assert any("group" in e for e in errs)

    def test_invalid_group_link_local(self):
        a = dict(self._valid_app(), group="224.0.0.5")
        errs = mcast.validate_app(self._proj(), a)
        assert any("group" in e for e in errs)

    def test_missing_group(self):
        a = dict(self._valid_app())
        del a["group"]
        errs = mcast.validate_app(self._proj(), a)
        assert any("group" in e for e in errs)

    def test_empty_receivers(self):
        a = dict(self._valid_app(), dst=[])
        errs = mcast.validate_app(self._proj(), a)
        assert any("bo'sh" in e for e in errs)

    def test_missing_receiver_device(self):
        a = dict(self._valid_app(), dst=["pc_nonexistent"])
        errs = mcast.validate_app(self._proj(), a)
        assert any("yo'q" in e for e in errs)

    def test_receiver_not_host(self):
        p = {"devices": {"srv1": {"type": "server"},
                          "r1": {"type": "router"}}}
        a = dict(self._valid_app(), dst=["r1"])
        errs = mcast.validate_app(p, a)
        assert any("host" in e for e in errs)

    def test_src_in_receivers(self):
        a = dict(self._valid_app(), src="pc1")
        errs = mcast.validate_app(self._proj(), a)
        assert any("manba" in e or "src" in e for e in errs)

    def test_bad_rate(self):
        a = dict(self._valid_app(), rate="notarate")
        errs = mcast.validate_app(self._proj(), a)
        assert len(errs) > 0

    def test_size_too_small(self):
        a = dict(self._valid_app(), size=5)
        errs = mcast.validate_app(self._proj(), a)
        assert any("size" in e for e in errs)

    def test_size_too_large(self):
        a = dict(self._valid_app(), size=99999)
        errs = mcast.validate_app(self._proj(), a)
        assert any("size" in e for e in errs)

    def test_invalid_dst_format_raises_error(self):
        a = dict(self._valid_app(), dst="")  # empty after split
        errs = mcast.validate_app(self._proj(), a)
        assert len(errs) > 0


# ─── validate_project ────────────────────────────────────────────────────────

class TestValidateProject:
    def test_no_pim_devices_no_errors(self):
        p = _proj_with_devices(*[_host("h1"), _host("h2")])
        assert mcast.validate_project(p) == []

    def test_valid_pim_router_no_errors(self):
        p = _proj_with_devices(_router_with_pim("r1"))
        assert mcast.validate_project(p) == []

    def test_non_router_with_pim(self):
        p = {"devices": {"h1": {"type": "host",
                                 "config": {"pim": {"rp": "10.0.0.1"}}}},
             "links": {}}
        errs = mcast.validate_project(p)
        assert any("router" in e for e in errs)

    def test_pim_without_pimd_daemon(self):
        p = {"devices": {"r1": {"type": "router",
                                 "config": {"pim": {"rp": "10.0.0.1"},
                                            "daemons": ["ospfd"]}}},
             "links": {}}
        errs = mcast.validate_project(p)
        assert any("pimd" in e for e in errs)

    def test_invalid_rp_ip(self):
        p = {"devices": {"r1": {"type": "router",
                                 "config": {"pim": {"rp": "not.an.ip"},
                                            "daemons": ["pimd"]}}},
             "links": {}}
        errs = mcast.validate_project(p)
        assert any("rp" in e for e in errs)

    def test_pim_iface_not_configured(self):
        p = {"devices": {"r1": {"type": "router",
                                 "config": {"pim": {"rp": "10.0.0.1",
                                                     "interfaces": ["r1-eth99"]},
                                            "daemons": ["pimd"],
                                            "interfaces": {"r1-eth1": {"ip": "10.0.1.1/24"}}}}},
             "links": {}}
        errs = mcast.validate_project(p)
        assert any("r1-eth99" in e for e in errs)


# ─── pim_ifaces ──────────────────────────────────────────────────────────────

class TestPimIfaces:
    def test_non_router_returns_empty_set(self):
        dev = {"type": "host", "config": {"daemons": ["pimd"]}}
        assert mcast.pim_ifaces(dev) == set()

    def test_no_pimd_daemon_returns_empty_set(self):
        dev = {"type": "router", "config": {"daemons": ["ospfd"], "pim": {}}}
        assert mcast.pim_ifaces(dev) == set()

    def test_pimd_no_interface_list_returns_none(self):
        dev = {"type": "router", "config": {"daemons": ["pimd"], "pim": {}}}
        assert mcast.pim_ifaces(dev) is None

    def test_pimd_with_interface_list(self):
        dev = {"type": "router",
               "config": {"daemons": ["pimd"],
                          "pim": {"interfaces": ["r1-eth1", "r1-eth2"]}}}
        result = mcast.pim_ifaces(dev)
        assert result == {"r1-eth1", "r1-eth2"}

    def test_no_config_returns_empty_set(self):
        dev = {"type": "router"}
        assert mcast.pim_ifaces(dev) == set()


# ─── frr_config_lines ────────────────────────────────────────────────────────

class TestFrrConfigLines:
    def test_basic_config(self):
        cfg = {"pim": {"rp": "10.0.0.1"}, "daemons": ["pimd"]}
        iface_names = ["r1-eth1", "r1-eth2"]
        lines = mcast.frr_config_lines("r1", cfg, iface_names)
        text = "\n".join(lines)
        assert "conf t" in text
        assert "ip pim rp 10.0.0.1 224.0.0.0/4" in text
        assert "interface r1-eth1" in text
        assert "ip pim" in text
        assert "ip igmp" in text

    def test_explicit_interfaces_override(self):
        cfg = {"pim": {"rp": "10.0.0.1", "interfaces": ["r1-eth1"]}, "daemons": ["pimd"]}
        lines = mcast.frr_config_lines("r1", cfg, ["r1-eth1", "r1-eth2"])
        text = "\n".join(lines)
        # Only r1-eth1 (explicit override), not r1-eth2
        # Count how many times "interface" appears
        assert text.count("interface r1-eth1") == 1

    def test_no_rp_no_rp_line(self):
        cfg = {"pim": {}, "daemons": ["pimd"]}
        lines = mcast.frr_config_lines("r1", cfg, ["r1-eth1"])
        text = "\n".join(lines)
        assert "ip pim rp" not in text

    def test_multiple_interfaces(self):
        cfg = {"pim": {"rp": "10.0.0.1"}, "daemons": ["pimd"]}
        ifaces = ["r1-eth1", "r1-eth2", "r1-eth3"]
        lines = mcast.frr_config_lines("r1", cfg, ifaces)
        text = "\n".join(lines)
        for ifn in ifaces:
            assert f"interface {ifn}" in text

    def test_invalid_rp_raises(self):
        cfg = {"pim": {"rp": "invalid-ip"}, "daemons": ["pimd"]}
        with pytest.raises(ValueError, match="rp"):
            mcast.frr_config_lines("r1", cfg, ["r1-eth1"])


# ─── branch / flood_keys / demo_section ──────────────────────────────────────

def _mcast_net_proj(r1_pimd=True, r1_pim_ifaces=None, igmp_snooping=False):
    r1_daemons = ["pimd"] if r1_pimd else []
    r1_pim = {"rp": "10.0.12.1"}
    if r1_pim_ifaces is not None:
        r1_pim["interfaces"] = r1_pim_ifaces
    return {
        "devices": {
            "srv1": {"id": 1, "type": "server", "config": {
                "interfaces": {"srv1-eth1": {"ip": "10.0.1.10/24"}},
                "routes": [{"prefix": "0.0.0.0/0", "via": "10.0.1.1"}],
            }},
            "r1": {"id": 2, "type": "router", "config": {
                "daemons": r1_daemons,
                "pim": r1_pim,
                "interfaces": {
                    "r1-eth1": {"ip": "10.0.1.1/24"},
                    "r1-eth2": {"ip": "10.0.12.1/24"},
                },
                "routes": [{"prefix": "10.0.2.0/24", "via": "10.0.12.2"}],
            }},
            "r2": {"id": 3, "type": "router", "config": {
                "daemons": ["pimd"],
                "pim": {"rp": "10.0.12.1"},
                "interfaces": {
                    "r2-eth1": {"ip": "10.0.12.2/24"},
                    "r2-eth2": {"ip": "10.0.2.1/24"},
                },
                "routes": [{"prefix": "10.0.1.0/24", "via": "10.0.12.1"}],
            }},
            "sw1": {"id": 4, "type": "switch", "config": {"igmp_snooping": igmp_snooping}},
            "h1": {"id": 5, "type": "host", "config": {
                "interfaces": {"h1-eth1": {"ip": "10.0.2.10/24"}},
                "routes": [{"prefix": "0.0.0.0/0", "via": "10.0.2.1"}],
            }},
            "h2": {"id": 6, "type": "host", "config": {
                "interfaces": {"h2-eth1": {"ip": "10.0.2.20/24"}},
                "routes": [{"prefix": "0.0.0.0/0", "via": "10.0.2.1"}],
            }},
        },
        "links": {
            "l1": {"a": {"dev": "srv1", "port": 1}, "b": {"dev": "r1", "port": 1}, "up": True},
            "l2": {"a": {"dev": "r1", "port": 2}, "b": {"dev": "r2", "port": 1}, "up": True},
            "l3": {"a": {"dev": "r2", "port": 2}, "b": {"dev": "sw1", "port": 1}, "up": True},
            "l4": {"a": {"dev": "sw1", "port": 2}, "b": {"dev": "h1", "port": 1}, "up": True},
            "l5": {"a": {"dev": "sw1", "port": 3}, "b": {"dev": "h2", "port": 1}, "up": True},
        },
    }


class TestBranchAndFlood:
    def test_branch_succeeds_with_pimd_on_all_routers(self):
        net = Net(_mcast_net_proj())
        dst_ip = ipaddress.ip_address("10.0.2.10")
        ok, _w, hops, _l, _d = net.forward("srv1", dst_ip)
        assert ok
        bok, reason, tx = mcast.branch(net, "srv1", dst_ip, hops)
        assert bok is True
        assert reason == "ok"
        assert ("srv1", "srv1-eth1") in tx
        assert ("r1", "r1-eth2") in tx
        assert ("r2", "r2-eth2") in tx

    def test_branch_fails_without_pimd(self):
        net = Net(_mcast_net_proj(r1_pimd=False))
        dst_ip = ipaddress.ip_address("10.0.2.10")
        ok, _w, hops, _l, _d = net.forward("srv1", dst_ip)
        assert ok
        bok, reason, _tx = mcast.branch(net, "srv1", dst_ip, hops)
        assert bok is False
        assert "pimd" in reason

    def test_branch_fails_when_pim_disabled_on_egress(self):
        net = Net(_mcast_net_proj(r1_pim_ifaces=["r1-eth1"]))
        dst_ip = ipaddress.ip_address("10.0.2.10")
        ok, _w, hops, _l, _d = net.forward("srv1", dst_ip)
        assert ok
        bok, reason, _tx = mcast.branch(net, "srv1", dst_ip, hops)
        assert bok is False
        assert "r1-eth2" in reason

    def test_branch_fails_when_no_route(self):
        net = Net(_mcast_net_proj())
        dst_ip = ipaddress.ip_address("192.168.99.1")
        bok, reason, tx = mcast.branch(net, "r1", dst_ip, [("r2", "10.0.12.2")])
        assert bok is False
        assert "marshrut" in reason
        assert tx == []

    def test_flood_keys_without_snooping_includes_non_tree_host_link(self):
        net = Net(_mcast_net_proj(igmp_snooping=False))
        dst_ip = ipaddress.ip_address("10.0.2.10")
        _ok, _w, hops, links, _d = net.forward("srv1", dst_ip)
        _bok, _r, tx = mcast.branch(net, "srv1", dst_ip, hops)
        tree_keys = set(tuple(x) for x in links)
        extra = mcast.flood_keys(net, tx, tree_keys)
        assert ("l5", "ab") in extra

    def test_flood_keys_with_snooping_enabled_is_empty(self):
        net = Net(_mcast_net_proj(igmp_snooping=True))
        dst_ip = ipaddress.ip_address("10.0.2.10")
        _ok, _w, hops, links, _d = net.forward("srv1", dst_ip)
        _bok, _r, tx = mcast.branch(net, "srv1", dst_ip, hops)
        tree_keys = set(tuple(x) for x in links)
        extra = mcast.flood_keys(net, tx, tree_keys)
        assert extra == set()

    def test_demo_section_lists_pim_ifaces_and_neighbors(self):
        net = Net(_mcast_net_proj())
        sec = mcast.demo_section(net, "r1")
        assert sec["kind"] == "table"
        assert len(sec["rows"]) == 2
        r1_eth2_row = next(row for row in sec["rows"] if row[0] == "r1-eth2")
        assert r1_eth2_row[1] == "10.0.12.1"
        assert "r2" in r1_eth2_row[2]
        assert r1_eth2_row[4] == "10.0.12.1"
