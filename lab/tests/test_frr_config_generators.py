"""Unit tests for FRR 10.5 config generators (OSPF, BGP, IS-IS, VRRP, PIM/mcast).

Faqat matn generatsiyasi tekshiriladi — sudo, real tarmoq yoki Mininet kerak emas.

Qamrab olingan muammolar:
  * Bo'sh/noto'g'ri kirish (router_id, ASN, prefix, vrid, vip, rp)
  * Ikki marta qo'shiladigan buyruqlar (network, redistribute)
  * Area/ASN/prefix validatsiyasi
  * FRR 10.x PIM sintaksisi: 'router pim' / 'rp ...' (eski 'ip pim rp' emas)
  * IS-IS: dev["config"] yo'q bo'lsa crash emas; ic=None bo'lsa crash emas
  * VRRP: vrid/vip yo'q bo'lsa ValueError
"""

import ipaddress
import pytest


# ─────────────────────── OSPF ───────────────────────
from lab.ospf import frr_config as ospf_frr_config


def _ospf_dev(ospf=None, interfaces=None, did=1):
    """Minimal OSPF router device."""
    cfg = {}
    if ospf:
        cfg["ospf"] = ospf
    if interfaces:
        cfg["interfaces"] = interfaces
    cfg["daemons"] = ["zebra", "ospfd"]
    return {"type": "router", "id": did, "config": cfg}


class TestOspfFrrConfig:
    # ── normal cases ────────────────────────────────

    def test_basic_generates_router_ospf_block(self):
        dev = _ospf_dev()
        out = ospf_frr_config(dev)
        assert "router ospf" in out
        assert "ospf router-id" in out
        assert out.strip().endswith("!")

    def test_explicit_router_id_appears(self):
        dev = _ospf_dev(ospf={"router_id": "10.255.0.1"})
        out = ospf_frr_config(dev)
        assert " ospf router-id 10.255.0.1" in out

    def test_auto_router_id_from_device_id(self):
        dev = _ospf_dev(did=5)
        out = ospf_frr_config(dev)
        assert " ospf router-id 1.1.0.5" in out

    def test_redistribute_connected(self):
        dev = _ospf_dev(ospf={"redistribute": ["connected"]})
        out = ospf_frr_config(dev)
        assert " redistribute connected" in out

    def test_passive_interface_default(self):
        dev = _ospf_dev(ospf={"passive_default": True})
        out = ospf_frr_config(dev)
        assert " passive-interface default" in out

    def test_passive_interface_named(self):
        dev = _ospf_dev(ospf={"passive_interfaces": ["r1-eth2"]})
        out = ospf_frr_config(dev)
        assert " passive-interface r1-eth2" in out

    def test_network_dict_entry(self):
        dev = _ospf_dev(ospf={"networks": [{"network": "10.0.1.0/24", "area": 0}]})
        out = ospf_frr_config(dev)
        assert " network 10.0.1.0/24 area 0" in out

    def test_network_list_entry(self):
        dev = _ospf_dev(ospf={"networks": [["10.0.2.0/24", 1]]})
        out = ospf_frr_config(dev)
        assert " network 10.0.2.0/24 area 1" in out

    def test_network_string_no_area_defaults_area0(self):
        dev = _ospf_dev(ospf={"networks": ["192.168.1.0/24"]})
        out = ospf_frr_config(dev)
        assert " network 192.168.1.0/24 area 0" in out

    def test_network_string_with_area(self):
        dev = _ospf_dev(ospf={"networks": ["10.0.3.0/24 area 2"]})
        out = ospf_frr_config(dev)
        assert " network 10.0.3.0/24 area 2" in out

    def test_no_duplicate_networks(self):
        """Bir prefiks ikki marta berilsa faqat bir marta chiqishi kerak."""
        dev = _ospf_dev(ospf={"networks": [
            {"network": "10.0.0.0/24", "area": 0},
            {"network": "10.0.0.0/24", "area": 0},
        ]})
        out = ospf_frr_config(dev)
        count = out.count(" network 10.0.0.0/24 area 0")
        assert count == 1, f"network qayta yozilgan: {count} marta"

    def test_interface_p2p_auto(self):
        """/30 interfeys uchun point-to-point avtomatik."""
        dev = _ospf_dev(interfaces={"r1-eth0": {"ip": "10.0.0.1/30"}},
                        ospf={})
        out = ospf_frr_config(dev)
        assert "ip ospf network point-to-point" in out

    def test_interface_cost(self):
        dev = _ospf_dev(
            interfaces={"r1-eth0": {"ip": "10.0.0.1/30"}},
            ospf={"interfaces": {"r1-eth0": {"cost": 100}}},
        )
        out = ospf_frr_config(dev)
        assert " ip ospf cost 100" in out

    def test_interface_area_per_interface(self):
        dev = _ospf_dev(
            interfaces={"r1-eth0": {"ip": "10.0.0.1/24"}},
            ospf={"interfaces": {"r1-eth0": {"area": 1}}},
        )
        out = ospf_frr_config(dev)
        assert " ip ospf area 1" in out

    def test_project_form(self):
        """ospf_frr_config(project, name) shakli."""
        project = {"devices": {"r1": _ospf_dev(ospf={"router_id": "2.2.2.2"})}}
        out = ospf_frr_config(project, "r1")
        assert "ospf router-id 2.2.2.2" in out

    def test_missing_device_returns_empty(self):
        project = {"devices": {}}
        out = ospf_frr_config(project, "r99")
        assert out == ""

    # ── error cases ─────────────────────────────────

    def test_invalid_router_id_raises(self):
        dev = _ospf_dev(ospf={"router_id": "not-an-ip"})
        with pytest.raises(ValueError, match="router_id"):
            ospf_frr_config(dev)

    def test_invalid_network_prefix_raises(self):
        dev = _ospf_dev(ospf={"networks": [{"network": "999.0.0.0/8", "area": 0}]})
        with pytest.raises(ValueError, match="prefiks"):
            ospf_frr_config(dev)

    def test_network_dict_missing_prefix_raises(self):
        dev = _ospf_dev(ospf={"networks": [{"area": 0}]})
        with pytest.raises(ValueError, match="network.*prefix"):
            ospf_frr_config(dev)

    def test_network_string_bad_prefix_raises(self):
        dev = _ospf_dev(ospf={"networks": ["bad_prefix"]})
        with pytest.raises(ValueError, match="prefiks"):
            ospf_frr_config(dev)

    def test_network_list_bad_prefix_raises(self):
        dev = _ospf_dev(ospf={"networks": [["not.valid/x", 0]]})
        with pytest.raises(ValueError, match="prefiks"):
            ospf_frr_config(dev)

    def test_unsupported_entry_type_raises(self):
        dev = _ospf_dev(ospf={"networks": [42]})
        with pytest.raises(ValueError):
            ospf_frr_config(dev)

    def test_dhcp_interfaces_skipped(self):
        """DHCP IP'li interfeys network buyrug'iga qo'shilmasin."""
        dev = _ospf_dev(interfaces={"r1-eth0": {"ip": "dhcp"}})
        out = ospf_frr_config(dev)
        assert "dhcp" not in out.lower()


# ─────────────────────── BGP ────────────────────────
from lab.bgp import frr_config as bgp_frr_config


def _bgp_cfg(asn=65001, router_id="1.1.1.1", neighbors=None, networks=None, redistribute=None):
    return {
        "asn": asn,
        "router_id": router_id,
        "neighbors": neighbors or [],
        "networks": networks or [],
        "redistribute": redistribute or [],
    }


class TestBgpFrrConfig:
    # ── normal cases ────────────────────────────────

    def test_basic_router_bgp_block(self):
        out = bgp_frr_config(_bgp_cfg())
        assert "router bgp 65001" in out
        assert "bgp router-id 1.1.1.1" in out
        assert "no bgp ebgp-requires-policy" in out
        assert "no bgp default ipv4-unicast" in out
        assert "exit-address-family" in out
        assert out.rstrip().endswith("exit")

    def test_neighbor_remote_as_and_activate(self):
        cfg = _bgp_cfg(neighbors=[{"ip": "10.0.0.2", "remote_as": 65002}])
        out = bgp_frr_config(cfg)
        assert " neighbor 10.0.0.2 remote-as 65002" in out
        assert "  neighbor 10.0.0.2 activate" in out

    def test_neighbor_next_hop_self(self):
        cfg = _bgp_cfg(neighbors=[{"ip": "10.0.0.2", "remote_as": 65001, "next_hop_self": True}])
        out = bgp_frr_config(cfg)
        assert "  neighbor 10.0.0.2 next-hop-self" in out

    def test_no_next_hop_self_when_false(self):
        cfg = _bgp_cfg(neighbors=[{"ip": "10.0.0.2", "remote_as": 65001, "next_hop_self": False}])
        out = bgp_frr_config(cfg)
        assert "next-hop-self" not in out

    def test_network_prefix_appears(self):
        cfg = _bgp_cfg(networks=["10.1.0.0/24"])
        out = bgp_frr_config(cfg)
        assert "  network 10.1.0.0/24" in out

    def test_redistribute_appears(self):
        cfg = _bgp_cfg(redistribute=["connected", "ospf"])
        out = bgp_frr_config(cfg)
        assert "  redistribute connected" in out
        assert "  redistribute ospf" in out

    def test_no_router_id_when_not_set(self):
        cfg = {"asn": 65001, "neighbors": [], "networks": []}
        out = bgp_frr_config(cfg)
        assert "router-id" not in out

    def test_timers_connect_added(self):
        cfg = _bgp_cfg(neighbors=[{"ip": "192.0.2.1", "remote_as": 65002}])
        out = bgp_frr_config(cfg)
        assert " neighbor 192.0.2.1 timers connect 5" in out

    def test_no_duplicate_neighbor_lines(self):
        """Har qo'shni uchun 'remote-as' va 'activate' faqat bir marta."""
        cfg = _bgp_cfg(neighbors=[{"ip": "10.0.0.2", "remote_as": 65002}])
        out = bgp_frr_config(cfg)
        assert out.count("neighbor 10.0.0.2 remote-as") == 1
        assert out.count("neighbor 10.0.0.2 activate") == 1

    # ── error cases ─────────────────────────────────

    def test_missing_asn_raises(self):
        with pytest.raises((KeyError, ValueError, TypeError)):
            bgp_frr_config({})

    def test_none_asn_raises(self):
        with pytest.raises((KeyError, ValueError, TypeError)):
            bgp_frr_config({"asn": None})

    def test_empty_asn_raises(self):
        with pytest.raises((KeyError, ValueError, TypeError)):
            bgp_frr_config({"asn": ""})

    def test_asn_zero_raises(self):
        with pytest.raises(ValueError, match="ASN"):
            bgp_frr_config({"asn": 0})

    def test_asn_too_large_raises(self):
        with pytest.raises(ValueError, match="ASN"):
            bgp_frr_config({"asn": 4294967296})

    def test_invalid_router_id_raises(self):
        with pytest.raises(ValueError, match="router_id"):
            bgp_frr_config(_bgp_cfg(router_id="not-an-ip"))

    def test_invalid_neighbor_ip_raises(self):
        cfg = _bgp_cfg(neighbors=[{"ip": "999.0.0.1", "remote_as": 65002}])
        with pytest.raises(ValueError, match="neighbor IP"):
            bgp_frr_config(cfg)

    def test_missing_neighbor_ip_raises(self):
        cfg = _bgp_cfg(neighbors=[{"remote_as": 65002}])
        with pytest.raises((KeyError, ValueError)):
            bgp_frr_config(cfg)

    def test_invalid_remote_as_raises(self):
        cfg = _bgp_cfg(neighbors=[{"ip": "10.0.0.2", "remote_as": 0}])
        with pytest.raises(ValueError, match="remote_as"):
            bgp_frr_config(cfg)

    def test_invalid_network_prefix_raises(self):
        cfg = _bgp_cfg(networks=["bad_prefix"])
        with pytest.raises(ValueError, match="prefiks"):
            bgp_frr_config(cfg)

    def test_valid_asn_boundaries(self):
        """ASN chegaralari to'g'ri."""
        out1 = bgp_frr_config({"asn": 1})
        assert "router bgp 1" in out1
        out2 = bgp_frr_config({"asn": 4294967295})
        assert "router bgp 4294967295" in out2


# ─────────────────────── IS-IS ──────────────────────
from lab.isis import frr_config as isis_frr_config, config as isis_config


def _isis_dev(isis=None, interfaces=None, did=1):
    cfg = {"daemons": ["zebra", "isisd"]}
    if isis:
        cfg["isis"] = isis
    if interfaces:
        cfg["interfaces"] = interfaces
    return {"type": "router", "id": did, "config": cfg}


class TestIsisFrrConfig:
    # ── normal cases ────────────────────────────────

    def test_basic_generates_router_isis(self):
        project = {"devices": {"r1": _isis_dev()}}
        out = isis_frr_config(project, "r1")
        assert "router isis CORE" in out
        assert "net " in out
        assert "is-type level-2-only" in out
        assert "metric-style wide" in out

    def test_custom_tag(self):
        project = {"devices": {"r1": _isis_dev(isis={"tag": "LAB"})}}
        out = isis_frr_config(project, "r1")
        assert "router isis LAB" in out

    def test_custom_net(self):
        project = {"devices": {"r1": _isis_dev(isis={"net": "49.0001.0000.0000.0001.00"})}}
        out = isis_frr_config(project, "r1")
        assert " net 49.0001.0000.0000.0001.00" in out

    def test_interface_with_ip(self):
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": {"ip": "10.0.0.1/30"}}
        )}}
        out = isis_frr_config(project, "r1")
        assert "interface r1-eth0" in out
        assert "ip router isis CORE" in out
        assert "isis metric" in out

    def test_ipv6_interface(self):
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": {"ip": "2001:db8::1/64"}}
        )}}
        out = isis_frr_config(project, "r1")
        assert "ipv6 router isis CORE" in out

    def test_passive_interface(self):
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": {"ip": "10.0.0.1/30"}},
            isis={"interfaces": {"r1-eth0": {"passive": True}}},
        )}}
        out = isis_frr_config(project, "r1")
        assert "isis passive" in out

    def test_non_passive_interface_uses_p2p(self):
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": {"ip": "10.0.0.1/30"}},
        )}}
        out = isis_frr_config(project, "r1")
        assert "isis network point-to-point" in out

    def test_spf_lsp_intervals(self):
        project = {"devices": {"r1": _isis_dev(isis={"lsp_gen_interval": 2, "spf_interval": 3})}}
        out = isis_frr_config(project, "r1")
        assert "lsp-gen-interval 2" in out
        assert "spf-interval 3" in out

    # ── robustness (crash guards) ────────────────────

    def test_interface_value_none_no_crash(self):
        """ic=None bo'lsa frr_config crash bo'lmasin."""
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": None},
        )}}
        out = isis_frr_config(project, "r1")
        assert "interface r1-eth0" not in out  # IP yo'q — o'tkazib yuborilsin

    def test_interface_no_ip_skipped(self):
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": {}},
        )}}
        out = isis_frr_config(project, "r1")
        assert "interface r1-eth0" not in out

    def test_no_config_key_no_crash(self):
        """dev['config'] yo'q bo'lsa frr_config crash bo'lmasin."""
        dev = {"type": "router", "id": 1}  # config yo'q
        # config() None qaytaradi — frr_config "" qaytarsin
        project = {"devices": {"r1": dev}}
        out = isis_frr_config(project, "r1")
        assert out == ""

    def test_interface_dhcp_skipped(self):
        project = {"devices": {"r1": _isis_dev(
            interfaces={"r1-eth0": {"ip": "dhcp"}},
        )}}
        # dhcp string — ip_interface xatosi; guard bilan o'tkazib yuborilsin
        out = isis_frr_config(project, "r1")
        assert "interface r1-eth0" not in out


# ─────────────────────── VRRP ───────────────────────
from lab.vrrp import frr_config as vrrp_frr_config


def _vrrp_dev(entries=None):
    cfg = {}
    if entries is not None:
        cfg["vrrp"] = entries
    cfg["interfaces"] = {"r1-eth0": {"ip": "10.0.1.1/24"}}
    return {"type": "router", "id": 1, "config": cfg}


class TestVrrpFrrConfig:
    # ── normal cases ────────────────────────────────

    def test_basic_vrrp_block(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1, "vip": "10.0.1.254/24",
                          "priority": 120, "advert_ms": 1000}])
        out = vrrp_frr_config(dev)
        assert "interface r1-eth0" in out
        assert " vrrp 1 version 3" in out
        assert " vrrp 1 priority 120" in out
        assert " vrrp 1 advertisement-interval 1000" in out
        assert " vrrp 1 ip 10.0.1.254" in out
        assert " vrrp 1 preempt" in out
        assert "exit" in out

    def test_preempt_false(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1, "vip": "10.0.1.254/24",
                          "preempt": False}])
        out = vrrp_frr_config(dev)
        assert " no vrrp 1 preempt" in out

    def test_preempt_true_default(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1, "vip": "10.0.1.254/24"}])
        out = vrrp_frr_config(dev)
        assert " vrrp 1 preempt" in out
        assert "no vrrp" not in out

    def test_default_priority_100(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 2, "vip": "10.0.1.254/24"}])
        out = vrrp_frr_config(dev)
        assert " vrrp 2 priority 100" in out

    def test_default_advert_1000ms(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1, "vip": "10.0.1.254/24"}])
        out = vrrp_frr_config(dev)
        assert " vrrp 1 advertisement-interval 1000" in out

    def test_no_vrrp_entries_empty_output(self):
        dev = _vrrp_dev([])
        out = vrrp_frr_config(dev)
        assert out.strip() == ""

    def test_multiple_vrid_entries(self):
        dev = _vrrp_dev([
            {"iface": "r1-eth0", "vrid": 1, "vip": "10.0.1.254/24"},
            {"iface": "r1-eth0", "vrid": 2, "vip": "10.0.2.254/24"},
        ])
        out = vrrp_frr_config(dev)
        assert "vrrp 1 version 3" in out
        assert "vrrp 2 version 3" in out

    # ── error cases ─────────────────────────────────

    def test_missing_vrid_raises(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vip": "10.0.1.254/24"}])
        with pytest.raises((KeyError, ValueError)):
            vrrp_frr_config(dev)

    def test_invalid_vrid_type_raises(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": "abc", "vip": "10.0.1.254/24"}])
        with pytest.raises((ValueError, TypeError)):
            vrrp_frr_config(dev)

    def test_vrid_out_of_range_raises(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 0, "vip": "10.0.1.254/24"}])
        with pytest.raises(ValueError):
            vrrp_frr_config(dev)

    def test_vrid_256_out_of_range_raises(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 256, "vip": "10.0.1.254/24"}])
        with pytest.raises(ValueError):
            vrrp_frr_config(dev)

    def test_missing_vip_raises(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1}])
        with pytest.raises((KeyError, ValueError)):
            vrrp_frr_config(dev)

    def test_invalid_vip_raises(self):
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1, "vip": "not-an-ip"}])
        with pytest.raises((KeyError, ValueError)):
            vrrp_frr_config(dev)

    def test_vip_only_ip_in_output(self):
        """VIP manzilidagi prefiks uzunligi chiqmaydi (faqat IP)."""
        dev = _vrrp_dev([{"iface": "r1-eth0", "vrid": 1, "vip": "10.0.1.254/24"}])
        out = vrrp_frr_config(dev)
        assert " vrrp 1 ip 10.0.1.254" in out
        assert "/24" not in out


# ─────────────────────── PIM (mcast) ────────────────
from lab.mcast import frr_config_lines


def _pim_cfg(rp=None, interfaces=None):
    pim = {}
    if rp:
        pim["rp"] = rp
    if interfaces:
        pim["interfaces"] = interfaces
    return {"pim": pim, "daemons": ["zebra", "pimd"]}


class TestPimFrrConfigLines:
    # ── FRR 10.x syntax ─────────────────────────────

    def test_rp_uses_router_pim_context(self):
        """FRR 10.x: 'ip pim rp' o'rniga 'router pim' / 'rp ...' ishlatiladi."""
        lines = frr_config_lines("r1", _pim_cfg(rp="10.0.0.1"), [])
        combined = " ".join(lines)
        assert "router pim" in combined, "FRR 10.x: 'router pim' konteksti bo'lishi kerak"
        assert "ip pim rp" not in combined, "FRR 10.x: 'ip pim rp' global buyruq ishlatilmasin"

    def test_rp_command_format(self):
        lines = frr_config_lines("r1", _pim_cfg(rp="10.0.0.1"), [])
        # Expect: router pim, then 'rp 10.0.0.1 224.0.0.0/4', then exit
        rp_idx = next((i for i, l in enumerate(lines) if l == "router pim"), None)
        assert rp_idx is not None, "'router pim' topilmadi"
        assert any("rp 10.0.0.1 224.0.0.0/4" in l for l in lines[rp_idx:]), \
            "RP yozuvi to'g'ri emas"
        exit_after = lines[rp_idx + 2] if rp_idx + 2 < len(lines) else ""
        assert exit_after == "exit", "router pim bloki 'exit' bilan yopilishi kerak"

    def test_no_rp_no_router_pim(self):
        lines = frr_config_lines("r1", _pim_cfg(), ["r1-eth0"])
        assert "router pim" not in lines
        assert "ip pim rp" not in lines

    def test_interface_pim_igmp_commands(self):
        lines = frr_config_lines("r1", _pim_cfg(), ["r1-eth0", "r1-eth1"])
        assert "interface r1-eth0" in lines
        assert "ip pim" in lines
        assert "ip igmp" in lines
        assert "exit" in lines

    def test_starts_with_conf_t(self):
        lines = frr_config_lines("r1", _pim_cfg(), [])
        assert lines[0] == "conf t"

    def test_explicit_interfaces_override(self):
        """pim.interfaces mavjud bo'lsa iface_names e'tiborga olinmasin."""
        cfg = _pim_cfg(interfaces=["r1-eth0"])
        lines = frr_config_lines("r1", cfg, ["r1-eth1", "r1-eth2"])
        assert "interface r1-eth0" in lines
        assert "interface r1-eth1" not in lines

    def test_all_iface_names_used_when_no_explicit(self):
        lines = frr_config_lines("r1", _pim_cfg(), ["r1-eth0", "r1-eth1"])
        assert "interface r1-eth0" in lines
        assert "interface r1-eth1" in lines

    # ── error cases ─────────────────────────────────

    def test_invalid_rp_ip_raises(self):
        with pytest.raises(ValueError, match="rp"):
            frr_config_lines("r1", _pim_cfg(rp="not-an-ip"), [])


# ─────────────────────── OSPF parse (area/policy) ───
from lab.ospf import parse as ospf_parse, _area


class TestOspfAreaHelper:
    def test_area_zero_int(self):
        assert _area(0) == 0

    def test_area_max_int(self):
        assert _area(4294967295) == 4294967295

    def test_area_dotted(self):
        assert _area("0.0.0.1") == 1

    def test_area_negative_raises(self):
        with pytest.raises(ValueError):
            _area(-1)

    def test_area_too_large_raises(self):
        with pytest.raises(ValueError):
            _area(4294967296)

    def test_area_garbage_raises(self):
        with pytest.raises(ValueError):
            _area("not-valid")


class TestOspfParsePolicy:
    def test_empty_startup_explicit_false(self):
        policy = ospf_parse({"config": {}})
        assert policy.explicit is False

    def test_router_ospf_sets_explicit(self):
        dev = {"config": {"startup": "router ospf\n network 10.0.0.0/8 area 0\n"}}
        policy = ospf_parse(dev)
        assert policy.explicit is True

    def test_network_parsed(self):
        dev = {"config": {"startup": "router ospf\n network 10.0.0.0/8 area 0\n"}}
        policy = ospf_parse(dev)
        net = ipaddress.ip_network("10.0.0.0/8")
        assert policy.networks.get(net) == 0

    def test_passive_interface(self):
        dev = {"config": {"startup": "router ospf\n passive-interface eth0\n"}}
        policy = ospf_parse(dev)
        assert policy.is_passive("eth0") is True

    def test_passive_interface_default(self):
        dev = {"config": {"startup": "router ospf\n passive-interface default\n"}}
        policy = ospf_parse(dev)
        assert policy.passive_default is True

    def test_bad_network_command_raises(self):
        dev = {"config": {"startup": "router ospf\n network 10.0.0.0/8\n"}}
        with pytest.raises(ValueError):
            ospf_parse(dev)

    def test_no_startup_ok(self):
        dev = {"config": {}}
        policy = ospf_parse(dev)
        assert policy.explicit is False
