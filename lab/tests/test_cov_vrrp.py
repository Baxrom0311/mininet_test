"""Coverage tests for lab.vrrp — VRRP RFC 5798 model.

Covers: entries, groups, has_vrrp, eligible, elect, masters, vip_ifaces,
        mdi, preempt_delay, masters_at, validate, frr_config, macvlan_name,
        vmac, model_rows.  timeline() is already exercised by smoke_vrrp.

Note: parse_ifname("r1-eth1") → ("r1", port=1, vlan=None).  Link records
      must use integer ``port`` values so that eligible() / elect() match.
"""

import pytest
import lab.vrrp as vrrp


# ─── Minimal project fixtures ────────────────────────────────────────────────

def _proj_int_ports(r1_prio=120, r2_prio=100, all_up=True, preempt=True, advert_ms=1000,
                    r1_vip="10.0.1.254/24", r2_vip="10.0.1.254/24",
                    r1_vrid=1, r2_vrid=1):
    """Two-router project where link ports are integers (parse_ifname-compatible)."""
    return {
        "devices": {
            "r1": {"id": 1, "type": "router",
                   "config": {"interfaces": {"r1-eth1": {"ip": "10.0.1.1/24"}},
                               "vrrp": [{"iface": "r1-eth1", "vrid": r1_vrid, "vip": r1_vip,
                                          "priority": r1_prio, "preempt": preempt,
                                          "advert_ms": advert_ms}]}},
            "r2": {"id": 2, "type": "router",
                   "config": {"interfaces": {"r2-eth1": {"ip": "10.0.1.2/24"}},
                               "vrrp": [{"iface": "r2-eth1", "vrid": r2_vrid, "vip": r2_vip,
                                          "priority": r2_prio, "preempt": preempt,
                                          "advert_ms": advert_ms}]}},
        },
        "links": {
            # port=1 because parse_ifname("r1-eth1") → ("r1", 1, None)
            "l1": {"a": {"dev": "r1", "port": 1}, "b": {"dev": "r2", "port": 1},
                   "up": all_up},
        },
    }


def _proj(r1_prio=120, r2_prio=100, r1_vrid=1, r2_vrid=1, vip="10.0.1.254/24",
          r1_vip=None, r2_vip=None, preempt=True, advert_ms=1000):
    """Lightweight project used only for entries/groups/has_vrrp/validate (no eligible calls)."""
    r1_vip = r1_vip or vip
    r2_vip = r2_vip or vip
    return {
        "devices": {
            "r1": {"id": 1, "type": "router",
                   "config": {"interfaces": {"r1-eth1": {"ip": "10.0.1.1/24"}},
                               "vrrp": [{"iface": "r1-eth1", "vrid": r1_vrid, "vip": r1_vip,
                                          "priority": r1_prio, "preempt": preempt,
                                          "advert_ms": advert_ms}]}},
            "r2": {"id": 2, "type": "router",
                   "config": {"interfaces": {"r2-eth1": {"ip": "10.0.1.2/24"}},
                               "vrrp": [{"iface": "r2-eth1", "vrid": r2_vrid, "vip": r2_vip,
                                          "priority": r2_prio, "preempt": preempt,
                                          "advert_ms": advert_ms}]}},
        },
        "links": {},
    }


def _no_vrrp_proj():
    return {"devices": {"h1": {"type": "host"}}, "links": {}}


# ─── entries / groups / has_vrrp ─────────────────────────────────────────────

class TestEntries:
    def test_returns_two_entries_for_two_routers(self):
        p = _proj()
        assert len(vrrp.entries(p)) == 2

    def test_entry_key_format(self):
        p = _proj()
        keys = {k for k, _r, _e in vrrp.entries(p)}
        assert "1/10.0.1.254" in keys

    def test_skips_non_router_devices(self):
        p = _proj()
        p["devices"]["sw1"] = {"type": "switch",
                                "config": {"vrrp": [{"iface": "sw1-eth1", "vrid": 1,
                                                      "vip": "10.0.1.254/24"}]}}
        routers = {r for _k, r, _e in vrrp.entries(p)}
        assert "sw1" not in routers

    def test_skips_invalid_vip(self):
        p = _proj()
        p["devices"]["r1"]["config"]["vrrp"][0]["vip"] = "not_an_ip"
        routers = [r for _k, r, _e in vrrp.entries(p)]
        assert "r1" not in routers
        assert "r2" in routers

    def test_groups_merges_same_vrid_vip(self):
        p = _proj()
        g = vrrp.groups(p)
        assert len(g) == 1
        assert len(list(g.values())[0]) == 2

    def test_has_vrrp_true(self):
        assert vrrp.has_vrrp(_proj()) is True

    def test_has_vrrp_false(self):
        assert vrrp.has_vrrp(_no_vrrp_proj()) is False


# ─── eligible ────────────────────────────────────────────────────────────────

class TestEligible:
    def test_eligible_when_link_up(self):
        p = _proj_int_ports(all_up=True)
        e = p["devices"]["r1"]["config"]["vrrp"][0]
        assert vrrp.eligible(p, "r1", e) is True

    def test_not_eligible_when_link_down(self):
        p = _proj_int_ports(all_up=False)
        e = p["devices"]["r1"]["config"]["vrrp"][0]
        assert vrrp.eligible(p, "r1", e) is False

    def test_not_eligible_missing_link(self):
        p = {"devices": {"r1": {"id": 1, "type": "router",
                                "config": {"vrrp": [{"iface": "r1-eth9", "vrid": 1,
                                                      "vip": "10.0.1.254/24"}]}}},
             "links": {}}
        e = p["devices"]["r1"]["config"]["vrrp"][0]
        assert vrrp.eligible(p, "r1", e) is False


# ─── elect / masters ─────────────────────────────────────────────────────────

class TestElect:
    def test_higher_priority_wins(self):
        p = _proj_int_ports(r1_prio=120, r2_prio=100)
        g = vrrp.groups(p)
        key = list(g.keys())[0]
        assert vrrp.elect(p, g[key]) == "r1"

    def test_equal_priority_higher_ip_wins(self):
        """When priorities are equal, highest primary IP wins (r2 IP=10.0.1.2 > r1 IP=10.0.1.1)."""
        p = _proj_int_ports(r1_prio=100, r2_prio=100)
        g = vrrp.groups(p)
        key = list(g.keys())[0]
        assert vrrp.elect(p, g[key]) == "r2"

    def test_all_ineligible_returns_none(self):
        p = _proj_int_ports(all_up=False)
        g = vrrp.groups(p)
        key = list(g.keys())[0]
        assert vrrp.elect(p, g[key]) is None

    def test_masters_respects_override(self):
        p = _proj_int_ports()
        key = "1/10.0.1.254"
        p["_vrrp_master"] = {key: "r2"}
        m = vrrp.masters(p)
        assert m[key] == "r2"

    def test_masters_fallback_to_election(self):
        p = _proj_int_ports(r1_prio=120)
        m = vrrp.masters(p)
        assert list(m.values())[0] == "r1"


# ─── vip_ifaces ──────────────────────────────────────────────────────────────

class TestVipIfaces:
    def test_master_gets_vip_iface(self):
        p = _proj_int_ports(r1_prio=120)
        ifaces = vrrp.vip_ifaces(p, "r1")
        assert len(ifaces) == 1
        _port, _ifname, ipi = ifaces[0]
        assert str(ipi.ip) == "10.0.1.254"

    def test_backup_gets_no_vip_iface(self):
        p = _proj_int_ports(r1_prio=120)
        assert vrrp.vip_ifaces(p, "r2") == []


# ─── mdi / preempt_delay ─────────────────────────────────────────────────────

class TestTimings:
    def test_mdi_default(self):
        e = {"priority": 100, "advert_ms": 1000}
        # 3*1 + (256-100)/256*1 = 3.609375
        assert abs(vrrp.mdi(e) - 3.609375) < 1e-6

    def test_mdi_custom_advert(self):
        e = {"priority": 100, "advert_ms": 2000}
        # 3*2 + (256-100)/256*2 ≈ 7.218750
        assert abs(vrrp.mdi(e) - 7.21875) < 1e-6

    def test_mdi_scenario_override(self):
        e = {"priority": 100, "advert_ms": 1000}
        assert vrrp.mdi(e, {"vrrp_convergence_s": 5}) == 5.0

    def test_mdi_scenario_none_ignored(self):
        e = {"priority": 100, "advert_ms": 1000}
        result = vrrp.mdi(e, {"vrrp_convergence_s": None})
        assert abs(result - 3.609375) < 1e-6

    def test_preempt_delay_default_zero(self):
        assert vrrp.preempt_delay({}) == 0.0

    def test_preempt_delay_scenario(self):
        assert vrrp.preempt_delay({}, {"vrrp_preempt_s": 2.5}) == 2.5

    def test_preempt_delay_none_ignored(self):
        assert vrrp.preempt_delay({}, {"vrrp_preempt_s": None}) == 0.0


# ─── masters_at ──────────────────────────────────────────────────────────────

class TestMastersAt:
    _KEY = "1/10.0.1.254"

    def test_at_time_zero(self):
        tl = [(0.0, self._KEY, "r1"), (10.0, self._KEY, None)]
        assert vrrp.masters_at(tl, 0.0)[self._KEY] == "r1"

    def test_after_failover(self):
        tl = [(0.0, self._KEY, "r1"), (10.0, self._KEY, None), (13.6, self._KEY, "r2")]
        assert vrrp.masters_at(tl, 15.0)[self._KEY] == "r2"

    def test_before_event(self):
        tl = [(0.0, self._KEY, "r1"), (10.0, self._KEY, None)]
        assert vrrp.masters_at(tl, 5.0)[self._KEY] == "r1"


# ─── validate ────────────────────────────────────────────────────────────────

class TestValidate:
    def test_valid_project_no_errors(self):
        p = _proj()
        assert vrrp.validate(p) == []

    def test_invalid_vrid_too_high(self):
        p = _proj()
        p["devices"]["r1"]["config"]["vrrp"][0]["vrid"] = 300
        assert any("vrid" in e for e in vrrp.validate(p))

    def test_invalid_priority(self):
        p = _proj()
        p["devices"]["r1"]["config"]["vrrp"][0]["priority"] = 255
        assert any("priority" in e for e in vrrp.validate(p))

    def test_invalid_advert_ms(self):
        p = _proj()
        p["devices"]["r1"]["config"]["vrrp"][0]["advert_ms"] = 5
        assert any("advert_ms" in e for e in vrrp.validate(p))

    def test_vip_outside_subnet(self):
        p = _proj(r1_vip="10.9.9.1/24")
        assert any("subnet" in e or "VIP" in e or "subnetida" in e for e in vrrp.validate(p))

    def test_vip_equals_interface_ip(self):
        p = _proj(r1_vip="10.0.1.1/24")
        assert any("owner" in e or "bir xil" in e for e in vrrp.validate(p))

    def test_non_router_device_rejected(self):
        p = {"devices": {"h1": {"type": "host",
                                "config": {"vrrp": [{"iface": "h1-eth0", "vrid": 1,
                                                      "vip": "10.0.1.254/24"}]}}},
             "links": {}}
        assert any("router" in e for e in vrrp.validate(p))

    def test_duplicate_vrid_rejected(self):
        p = _proj()
        p["devices"]["r1"]["config"]["vrrp"].append(
            {"iface": "r1-eth1", "vrid": 1, "vip": "10.0.1.253/24"})
        assert any("takrorlangan" in e for e in vrrp.validate(p))

    def test_mismatched_prefix_in_group(self):
        p = _proj(r1_vip="10.0.1.254/24", r2_vip="10.0.1.254/16")
        assert any("prefiks" in e for e in vrrp.validate(p))


# ─── frr_config ──────────────────────────────────────────────────────────────

class TestFrrConfig:
    def test_basic_frr_config(self):
        dev = {"config": {"vrrp": [{"iface": "r1-eth1", "vrid": 1,
                                     "vip": "10.0.1.254/24", "priority": 120,
                                     "advert_ms": 1000, "preempt": True}]}}
        cfg = vrrp.frr_config(dev)
        assert "interface r1-eth1" in cfg
        assert "vrrp 1 version 3" in cfg
        assert "vrrp 1 priority 120" in cfg
        assert "vrrp 1 advertisement-interval 1000" in cfg
        assert "vrrp 1 ip 10.0.1.254" in cfg
        assert "vrrp 1 preempt" in cfg

    def test_no_preempt(self):
        dev = {"config": {"vrrp": [{"iface": "r1-eth1", "vrid": 2,
                                     "vip": "10.0.2.254/24", "priority": 100,
                                     "preempt": False}]}}
        assert "no vrrp 2 preempt" in vrrp.frr_config(dev)

    def test_empty_config(self):
        assert vrrp.frr_config({}) == "\n"


# ─── macvlan_name / vmac ─────────────────────────────────────────────────────

class TestMacHelpers:
    def test_macvlan_name_uses_port_number(self):
        # parse_ifname("r1-eth1") → port=1, so macvlan uses "1" not "eth1"
        e = {"iface": "r1-eth1", "vrid": 1}
        name = vrrp.macvlan_name(e)
        assert name == "vrrp4-1-1"
        assert len(name) <= 15

    def test_macvlan_name_vlan(self):
        e = {"iface": "r1-eth1.10", "vrid": 1}
        assert len(vrrp.macvlan_name(e)) <= 15

    def test_macvlan_name_high_vrid(self):
        e = {"iface": "r1-eth2", "vrid": 10}
        name = vrrp.macvlan_name(e)
        assert len(name) <= 15

    def test_vmac_format(self):
        assert vrrp.vmac(1) == "00:00:5e:00:01:01"
        assert vrrp.vmac(255) == "00:00:5e:00:01:ff"


# ─── model_rows ──────────────────────────────────────────────────────────────

class TestModelRows:
    def test_master_state(self):
        p = _proj_int_ports(r1_prio=120)
        rows = vrrp.model_rows(p, "r1")
        assert len(rows) == 1
        assert rows[0][4] == "Master"

    def test_backup_state(self):
        p = _proj_int_ports(r1_prio=120)
        rows = vrrp.model_rows(p, "r2")
        assert len(rows) == 1
        assert rows[0][4] == "Backup"

    def test_initialize_state_when_ineligible(self):
        p = _proj_int_ports(all_up=False)
        # all links down → nobody eligible → Initialize
        rows = vrrp.model_rows(p, "r1")
        assert rows[0][4] == "Initialize"

    def test_row_fields(self):
        p = _proj_int_ports(r1_prio=120)
        rows = vrrp.model_rows(p, "r1")
        # [vrid, iface, vip, priority, state, master]
        assert rows[0][0] == 1          # vrid
        assert rows[0][1] == "r1-eth1"  # iface
        assert rows[0][3] == 120        # priority


# ─── timeline & extra validate ───────────────────────────────────────────────

def _proj_via_switch(r1_prio=120, r2_prio=100, preempt=True):
    return {
        "devices": {
            "r1": {"id": 1, "type": "router",
                   "config": {"interfaces": {"r1-eth1": {"ip": "10.0.1.1/24"}},
                               "vrrp": [{"iface": "r1-eth1", "vrid": 1, "vip": "10.0.1.254/24",
                                          "priority": r1_prio, "preempt": preempt, "advert_ms": 1000}]}},
            "r2": {"id": 2, "type": "router",
                   "config": {"interfaces": {"r2-eth1": {"ip": "10.0.1.2/24"}},
                               "vrrp": [{"iface": "r2-eth1", "vrid": 1, "vip": "10.0.1.254/24",
                                          "priority": r2_prio, "preempt": preempt, "advert_ms": 1000}]}},
            "sw1": {"id": 3, "type": "switch"},
        },
        "links": {
            "l1": {"a": {"dev": "r1", "port": 1}, "b": {"dev": "sw1", "port": 1}, "up": True},
            "l2": {"a": {"dev": "r2", "port": 1}, "b": {"dev": "sw1", "port": 2}, "up": True},
        },
    }


class TestTimeline:
    _KEY = "1/10.0.1.254"

    def test_no_vrrp_returns_empty(self):
        assert vrrp.timeline(_no_vrrp_proj(), {"duration": 10}) == []

    def test_failover_and_preempt_recovery(self):
        p = _proj_via_switch(r1_prio=120, r2_prio=100, preempt=True)
        sc = {
            "duration": 30,
            "vrrp_convergence_s": 3.0,
            "vrrp_preempt_s": 0.5,
            "events": [
                {"t": 5, "action": "link_down", "link": "l1"},
                {"t": 15, "action": "link_up", "link": "l1"},
            ],
        }
        tl = vrrp.timeline(p, sc)
        assert vrrp.masters_at(tl, 0.0)[self._KEY] == "r1"
        assert vrrp.masters_at(tl, 6.0)[self._KEY] is None
        assert vrrp.masters_at(tl, 9.0)[self._KEY] == "r2"
        assert vrrp.masters_at(tl, 16.0)[self._KEY] == "r1"

    def test_no_preempt_keeps_backup_as_master(self):
        p = _proj_via_switch(r1_prio=120, r2_prio=100, preempt=False)
        sc = {
            "duration": 30,
            "vrrp_convergence_s": 2.0,
            "events": [
                {"t": 5, "action": "link_down", "link": "l1"},
                {"t": 15, "action": "link_up", "link": "l1"},
            ],
        }
        tl = vrrp.timeline(p, sc)
        assert vrrp.masters_at(tl, 8.0)[self._KEY] == "r2"
        assert vrrp.masters_at(tl, 25.0)[self._KEY] == "r2"

    def test_all_links_down_leaves_no_master(self):
        p = _proj_via_switch()
        sc = {
            "duration": 20,
            "events": [
                {"t": 2, "action": "link_down", "link": "l1"},
                {"t": 3, "action": "link_down", "link": "l2"},
                {"t": 4, "action": "link_down", "link": "missing_link"},
            ],
        }
        tl = vrrp.timeline(p, sc)
        assert vrrp.masters_at(tl, 15.0)[self._KEY] is None

    def test_validate_missing_iface_ip_and_invalid_primary_ip(self):
        p2 = _proj()
        del p2["devices"]["r1"]["config"]["interfaces"]["r1-eth1"]["ip"]
        assert any("statik IP" in e for e in vrrp.validate(p2))

        p3 = _proj()
        p3["devices"]["r1"]["config"]["interfaces"]["r1-eth1"]["ip"] = "not-an-ip"
        assert vrrp._primary_ip(p3, "r1", "r1-eth1") == 0
