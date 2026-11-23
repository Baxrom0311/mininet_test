"""Unit tests for backend support of new NetLab device types:
laptop, workstation, ipphone, smartphone (and host).
"""

import copy
import json
import os
import importlib.util
import unittest
from unittest.mock import MagicMock, patch

from lab.model import (
    DEVICE_TYPES,
    empty_project,
    validate_project,
    device_mac,
)
from lab.converters.utils import (
    classify_device_type,
    sanitize_device_name,
)
from lab.scenario_validation import validate_scenario
from lab.drivers.demo_driver import DemoDriver, FakeShell, Net
from lab.drivers.mininet_driver import MininetDriver
from lab.converters.cisco_pkt import export_cisco_pkt
from lab.converters.dot import export_graphviz_dot
from lab.converters.graphml import export_graphml
from lab.converters.gns3_cml import export_cml_yaml
from lab.firewall import validate_firewall
from lab.services import resolve_dhcp
from lab.ipam import suggest_subnets_for_project


HAS_MININET = importlib.util.find_spec("mininet") is not None


class TestDeviceTypesModel(unittest.TestCase):
    """Test model definition, schema validation, DHCP, and Wi-Fi link validation."""

    def test_device_types_spec(self):
        expected_specs = {
            "host": {"label": "Desktop PC", "ns": True, "l3": True, "prefix": "pc"},
            "laptop": {"label": "Laptop (Noutbuk)", "ns": True, "l3": True, "prefix": "lap"},
            "workstation": {"label": "Workstation (Ish stansiyasi)", "ns": True, "l3": True, "prefix": "ws"},
            "tablet": {"label": "Planshet", "ns": True, "l3": True, "prefix": "tab"},
            "ipphone": {"label": "IP Telefon (VoIP)", "ns": True, "l3": True, "prefix": "phone"},
            "smartphone": {"label": "Smartfon (Mobile)", "ns": True, "l3": True, "prefix": "sp"},
            "iot": {"label": "IoT Qurilma / Kamera", "ns": True, "l3": True, "prefix": "iot"},
        }
        for dtype, spec in expected_specs.items():
            self.assertIn(dtype, DEVICE_TYPES, f"{dtype} missing from DEVICE_TYPES")
            for k, v in spec.items():
                self.assertEqual(
                    DEVICE_TYPES[dtype][k], v,
                    f"{dtype}.{k} mismatch: expected {v!r}, got {DEVICE_TYPES[dtype][k]!r}"
                )

    def test_valid_project_with_all_device_types(self):
        p = empty_project("test_all_devs")
        p["devices"] = {
            "pc1": {"id": 1, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.10/24"}}, "gateway": "10.0.0.1"}},
            "lap1": {"id": 2, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.11/24"}}, "gateway": "10.0.0.1"}},
            "ws1": {"id": 3, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "10.0.0.12/24"}}, "gateway": "10.0.0.1"}},
            "phone1": {"id": 4, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "10.0.0.13/24"}}, "gateway": "10.0.0.1"}},
            "sp1": {"id": 5, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.14/24"}}, "gateway": "10.0.0.1"}},
            "s1": {"id": 6, "type": "switch", "config": {}},
        }
        p["links"] = {
            "l1": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "ws1", "port": 1}, "b": {"dev": "s1", "port": 3}},
            "l4": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 4}},
            "l5": {"a": {"dev": "sp1", "port": 1}, "b": {"dev": "s1", "port": 5}},
        }
        errors = validate_project(p)
        self.assertEqual(errors, [], f"Project validation failed: {errors}")

    def test_dhcp_allowed_on_new_device_types(self):
        p = empty_project("dhcp_test")
        p["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "dhcp"}}}},
            "ws1": {"id": 2, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "dhcp"}}}},
            "phone1": {"id": 3, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "dhcp"}}}},
            "sp1": {"id": 4, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "dhcp"}}}},
            "pc1": {"id": 5, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "dhcp"}}}},
            "s1": {"id": 6, "type": "switch", "config": {}},
        }
        p["links"] = {
            "l1": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "ws1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 3}},
            "l4": {"a": {"dev": "sp1", "port": 1}, "b": {"dev": "s1", "port": 4}},
            "l5": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 5}},
        }
        errors = validate_project(p)
        self.assertEqual(errors, [])

    def test_wifi_link_validation(self):
        p = empty_project("wifi_test")
        p["devices"] = {
            "ap1": {"id": 1, "type": "wifiap", "config": {"standard": "80211ax", "band": 5, "channel": 36}},
            "lap1": {"id": 2, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "192.168.1.10/24"}}}},
            "sp1": {"id": 3, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "192.168.1.11/24"}}}},
            "pc1": {"id": 4, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "192.168.1.12/24"}}}},
            "ws1": {"id": 5, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "192.168.1.13/24"}}}},
            "phone1": {"id": 6, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "192.168.1.14/24"}}}},
        }
        p["links"] = {
            "w1": {"a": {"dev": "ap1", "port": 1}, "b": {"dev": "lap1", "port": 1}, "params": {"medium": "wifi"}},
            "w2": {"a": {"dev": "ap1", "port": 2}, "b": {"dev": "sp1", "port": 1}, "params": {"medium": "wifi"}},
            "w3": {"a": {"dev": "ap1", "port": 3}, "b": {"dev": "pc1", "port": 1}, "params": {"medium": "wifi"}},
            "w4": {"a": {"dev": "ap1", "port": 4}, "b": {"dev": "ws1", "port": 1}, "params": {"medium": "wifi"}},
            "w5": {"a": {"dev": "ap1", "port": 5}, "b": {"dev": "phone1", "port": 1}, "params": {"medium": "wifi"}},
        }
        errors = validate_project(p)
        self.assertEqual(errors, [])

    def test_wifi_link_invalid_peers(self):
        p = empty_project("wifi_invalid")
        p["devices"] = {
            "ap1": {"id": 1, "type": "wifiap", "config": {}},
            "s1": {"id": 2, "type": "switch", "config": {}},
        }
        p["links"] = {
            "w1": {"a": {"dev": "ap1", "port": 1}, "b": {"dev": "s1", "port": 1}, "params": {"medium": "wifi"}},
        }
        errors = validate_project(p)
        self.assertTrue(any("Wi-Fi kabeli faqat Wi-Fi AP" in e for e in errors))


class TestDeviceTypeConverters(unittest.TestCase):
    """Test device classification and sanitization across converters."""

    def test_classify_laptop_and_notebook(self):
        self.assertEqual(classify_device_type(raw_type="laptop"), "laptop")
        self.assertEqual(classify_device_type(raw_type="notebook"), "laptop")
        self.assertEqual(classify_device_type(raw_model="ThinkPad Laptop X1"), "laptop")
        self.assertEqual(classify_device_type(name="My-Notebook"), "laptop")
        self.assertEqual(classify_device_type("laptop", "", ""), "laptop")
        self.assertEqual(classify_device_type("", "MacBook-Notebook", ""), "laptop")

    def test_classify_workstation(self):
        self.assertEqual(classify_device_type(raw_type="workstation"), "workstation")
        self.assertEqual(classify_device_type(raw_model="HP Z-Workstation"), "workstation")
        self.assertEqual(classify_device_type(name="cad-workstation"), "workstation")

    def test_classify_ipphone(self):
        self.assertEqual(classify_device_type(raw_type="phone"), "ipphone")
        self.assertEqual(classify_device_type(raw_type="ipphone"), "ipphone")
        self.assertEqual(classify_device_type(raw_type="ip phone"), "ipphone")
        self.assertEqual(classify_device_type(raw_type="voip"), "ipphone")
        self.assertEqual(classify_device_type(raw_model="cisco-7960"), "ipphone")
        self.assertEqual(classify_device_type(raw_model="cisco-8800"), "ipphone")
        self.assertEqual(classify_device_type(name="desk-phone-7960"), "ipphone")
        self.assertEqual(classify_device_type(name="voip-terminal"), "ipphone")

    def test_classify_smartphone(self):
        self.assertEqual(classify_device_type(raw_type="smartphone"), "smartphone")
        self.assertEqual(classify_device_type(raw_type="smart phone"), "smartphone")
        self.assertEqual(classify_device_type(raw_type="mobile"), "smartphone")
        self.assertEqual(classify_device_type(raw_type="cellphone"), "smartphone")
        self.assertEqual(classify_device_type(raw_type="pda"), "smartphone")
        self.assertEqual(classify_device_type(raw_type="tablet"), "smartphone")
        self.assertEqual(classify_device_type(raw_model="iPad-Tablet"), "smartphone")
        self.assertEqual(classify_device_type(name="user-mobile"), "smartphone")
        self.assertEqual(classify_device_type(name="iphone-smartphone"), "smartphone")

    def test_classify_precedence_smartphone_over_phone(self):
        # 'smartphone' contains 'phone', ensure it classifies as smartphone
        self.assertEqual(classify_device_type(raw_type="smartphone"), "smartphone")
        self.assertEqual(classify_device_type(raw_type="smart phone"), "smartphone")
        self.assertEqual(classify_device_type(raw_model="Android Smart Phone"), "smartphone")

    def test_classify_host_and_others(self):
        self.assertEqual(classify_device_type(raw_type="pc"), "host")
        self.assertEqual(classify_device_type(raw_type="desktop"), "host")
        self.assertEqual(classify_device_type(raw_type="vpcs"), "host")
        self.assertEqual(classify_device_type(raw_type="client"), "host")
        self.assertEqual(classify_device_type(raw_type="server"), "server")
        self.assertEqual(classify_device_type(raw_type="switch"), "switch")
        self.assertEqual(classify_device_type(raw_type="router"), "router")

    def test_sanitize_device_name_prefixes(self):
        names = set()
        self.assertEqual(sanitize_device_name("", names, "laptop"), "lap1")
        self.assertEqual(sanitize_device_name("", names, "workstation"), "ws1")
        self.assertEqual(sanitize_device_name("", names, "ipphone"), "phone1")
        self.assertEqual(sanitize_device_name("", names, "smartphone"), "sp1")
        self.assertEqual(sanitize_device_name("", names, "host"), "pc1")

    def test_topology_exports_cisco_dot_graphml(self):
        p = empty_project("export_test")
        p["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "x": 100, "y": 100, "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.10/24"}}, "gateway": "10.0.0.1"}},
            "ws1": {"id": 2, "type": "workstation", "x": 200, "y": 100, "config": {"interfaces": {"ws1-eth1": {"ip": "10.0.0.11/24"}}, "gateway": "10.0.0.1"}},
            "phone1": {"id": 3, "type": "ipphone", "x": 300, "y": 100, "config": {"interfaces": {"phone1-eth1": {"ip": "10.0.0.12/24"}}, "gateway": "10.0.0.1"}},
            "sp1": {"id": 4, "type": "smartphone", "x": 400, "y": 100, "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.13/24"}}, "gateway": "10.0.0.1"}},
            "pc1": {"id": 5, "type": "host", "x": 500, "y": 100, "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.14/24"}}, "gateway": "10.0.0.1"}},
            "s1": {"id": 6, "type": "switch", "x": 300, "y": 250, "config": {}},
        }
        p["links"] = {
            "l1": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "ws1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 3}},
            "l4": {"a": {"dev": "sp1", "port": 1}, "b": {"dev": "s1", "port": 4}},
            "l5": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 5}},
        }

        # Cisco Packet Tracer export
        pkt_xml = export_cisco_pkt(p)
        self.assertIn("Laptop-PT", pkt_xml)
        self.assertIn("IP Phone", pkt_xml)
        self.assertIn("Smartphone", pkt_xml)
        self.assertIn("PC-PT", pkt_xml)

        # Graphviz DOT export
        dot_str = export_graphviz_dot(p)
        self.assertIn('"lap1"', dot_str)
        self.assertIn('"ws1"', dot_str)
        self.assertIn('"phone1"', dot_str)
        self.assertIn('"sp1"', dot_str)

        # GraphML export
        graphml_str = export_graphml(p)
        self.assertIn("lap1", graphml_str)
        self.assertIn("ws1", graphml_str)
        self.assertIn("phone1", graphml_str)
        self.assertIn("sp1", graphml_str)


class TestDeviceTypesScenarioValidation(unittest.TestCase):
    """Test scenario traffic endpoints, apps, and mobility validation."""

    def setUp(self):
        self.project = empty_project("scenario_test")
        self.project["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.1/24"}}}},
            "ws1": {"id": 2, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "10.0.0.2/24"}}}},
            "phone1": {"id": 3, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "10.0.0.3/24"}}}},
            "sp1": {"id": 4, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.4/24"}}}},
            "pc1": {"id": 5, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.5/24"}}}},
            "s1": {"id": 6, "type": "switch", "config": {}},
        }
        self.project["links"] = {
            "l1": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "ws1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 3}},
            "l4": {"a": {"dev": "sp1", "port": 1}, "b": {"dev": "s1", "port": 4}},
            "l5": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 5}},
        }

    def test_new_types_as_scenario_endpoints(self):
        sc = {
            "duration": 10,
            "sample": 1,
            "apps": [
                {"id": "a1", "type": "ping", "src": "lap1", "dst": "phone1", "start": 1, "stop": 5},
                {"id": "a2", "type": "udp", "src": "sp1", "dst": "ws1", "rate": "1Mbps", "start": 2, "stop": 8},
                {"id": "a3", "type": "tcp", "src": "pc1", "dst": "lap1", "start": 1, "stop": 9},
            ],
            "events": [
                {"action": "move", "device": "lap1", "x": 150, "y": 200, "t": 3, "duration": 2},
                {"action": "move", "device": "sp1", "x": 250, "y": 300, "t": 4, "duration": 1},
            ],
        }
        errors = validate_scenario(self.project, sc)
        self.assertEqual(errors, [], f"Scenario validation failed: {errors}")

    def test_l2_switch_rejected_as_endpoint(self):
        sc = {
            "duration": 10,
            "apps": [
                {"id": "a1", "type": "ping", "src": "s1", "dst": "lap1", "start": 1, "stop": 5},
            ]
        }
        errors = validate_scenario(self.project, sc)
        self.assertTrue(any("trafik manbai/qabul qiluvchisi host/server/router bo'lsin" in e for e in errors))


class TestDemoDriverCompatibility(unittest.TestCase):
    """Test DemoDriver routing, forwarding, gateway, and terminal banner."""

    def setUp(self):
        self.p = empty_project("demo_test")
        self.p["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.10/24"}}, "gateway": "10.0.0.1"}},
            "ws1": {"id": 2, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "10.0.0.11/24"}}, "gateway": "10.0.0.1"}},
            "phone1": {"id": 3, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "10.0.0.12/24"}}, "gateway": "10.0.0.1"}},
            "sp1": {"id": 4, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.13/24"}}, "gateway": "10.0.0.1"}},
            "pc1": {"id": 5, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.14/24"}}, "gateway": "10.0.0.1"}},
            "r1": {"id": 6, "type": "router", "config": {"interfaces": {
                "r1-eth1": {"ip": "10.0.0.1/24"},
                "r1-eth2": {"ip": "172.16.0.1/24"}
            }}},
            "s1": {"id": 7, "type": "switch", "config": {}},
            "s2": {"id": 8, "type": "switch", "config": {}},
        }
        self.p["links"] = {
            "l1": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "ws1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 3}},
            "l4": {"a": {"dev": "sp1", "port": 1}, "b": {"dev": "s1", "port": 4}},
            "l5": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 5}},
            "l6": {"a": {"dev": "r1", "port": 1}, "b": {"dev": "s1", "port": 6}},
            "l7": {"a": {"dev": "r1", "port": 2}, "b": {"dev": "s2", "port": 1}},
        }

    def test_gateway_route_installed(self):
        net = Net(self.p)
        for dev_name in ("lap1", "ws1", "phone1", "sp1", "pc1"):
            routes = net.routes(dev_name)
            default_route = next((r for r in routes if str(r[0]) == "0.0.0.0/0"), None)
            self.assertIsNotNone(default_route, f"Default gateway route missing on {dev_name}")
            self.assertEqual(str(default_route[1]), "10.0.0.1")

    def test_terminal_banner_and_prompt(self):
        drv = DemoDriver(MagicMock())
        drv.start(self.p)

        expected_labels = {
            "lap1": "Laptop (Noutbuk)",
            "ws1": "Workstation (Ish stansiyasi)",
            "phone1": "IP Telefon (VoIP)",
            "sp1": "Smartfon (Mobile)",
            "pc1": "Desktop PC",
        }

        for dev_name, expected_label in expected_labels.items():
            sh = FakeShell(drv, dev_name, "default")
            output_chunks = []
            sh.on_output = lambda b: output_chunks.append(b.decode(errors="ignore"))
            sh.start()
            full_out = "".join(output_chunks)
            self.assertIn(dev_name, full_out)
            self.assertIn(expected_label, full_out)
            self.assertIn("NetLab demo terminali", full_out)
            self.assertIn(f"{dev_name}\x1b[0m:~#", full_out)

    def test_demo_ping_and_forwarding(self):
        import ipaddress
        net = Net(self.p)
        # Direct forwarding to phone1 from lap1 through switch
        ok, why, hops, links, delay = net.forward("lap1", ipaddress.ip_address("10.0.0.12"))
        self.assertTrue(ok, f"Forwarding lap1 -> phone1 failed: {why}")
        self.assertEqual(why, "ok")

        # Forwarding to router gateway from lap1
        ok_gw, why_gw, _, _, _ = net.forward("lap1", ipaddress.ip_address("10.0.0.1"))
        self.assertTrue(ok_gw, f"lap1 -> router failed: {why_gw}")

        # Endpoint should not act as transit router
        for dt in ("laptop", "workstation", "ipphone", "smartphone"):
            p_tr = empty_project(f"transit_{dt}")
            p_tr["devices"] = {
                "pc1": {"id": 1, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.1/24"}}, "routes": [{"prefix": "192.168.1.0/24", "via": "10.0.0.2"}]}},
                "end1": {"id": 2, "type": dt, "config": {"interfaces": {"end1-eth1": {"ip": "10.0.0.2/24"}}}},
                "s1": {"id": 3, "type": "switch", "config": {}},
            }
            p_tr["links"] = {
                "l1": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 1}},
                "l2": {"a": {"dev": "end1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            }
            net_tr = Net(p_tr)
            ok_tr, why_tr, _, _, _ = net_tr.forward("pc1", ipaddress.ip_address("192.168.1.100"))
            self.assertFalse(ok_tr)
            self.assertIn("host paketni uzatmaydi", why_tr)

    def test_demo_wifi_links(self):
        p = empty_project("wifi_demo")
        p["devices"] = {
            "ap1": {"id": 1, "type": "wifiap", "x": 0, "y": 0, "config": {"standard": "80211ax", "band": 5, "tx_power": 20.0}},
            "lap1": {"id": 2, "type": "laptop", "x": 5, "y": 0, "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.2/24"}}}},
            "sp1": {"id": 3, "type": "smartphone", "x": 1000, "y": 0, "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.3/24"}}}},
        }
        p["links"] = {
            "w_close": {"a": {"dev": "ap1", "port": 1}, "b": {"dev": "lap1", "port": 1}, "params": {"medium": "wifi"}},
            "w_far": {"a": {"dev": "ap1", "port": 2}, "b": {"dev": "sp1", "port": 1}, "params": {"medium": "wifi"}},
        }
        net = Net(p)
        self.assertTrue(net.link_ok("w_close"))
        self.assertFalse(net.link_ok("w_far"))  # 1000 meters away, out of range


class TestMininetDriverCompatibility(unittest.TestCase):
    """Test MininetDriver node creation, rc generation, gateway, and inspection."""

    def setUp(self):
        self.p = empty_project("mn_compat_test")
        self.p["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.10/24"}}, "gateway": "10.0.0.1"}},
            "ws1": {"id": 2, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "10.0.0.11/24"}}, "gateway": "10.0.0.1"}},
            "phone1": {"id": 3, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "10.0.0.12/24"}}, "gateway": "10.0.0.1"}},
            "sp1": {"id": 4, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.13/24"}}, "gateway": "10.0.0.1"}},
            "pc1": {"id": 5, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.14/24"}}, "gateway": "10.0.0.1"}},
            "s1": {"id": 6, "type": "switch", "config": {}},
        }
        self.p["links"] = {
            "l1": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "ws1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 3}},
            "l4": {"a": {"dev": "sp1", "port": 1}, "b": {"dev": "s1", "port": 4}},
            "l5": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "s1", "port": 5}},
        }

    def test_mininet_write_rc_banners(self):
        drv = MininetDriver.__new__(MininetDriver)
        expected_banners = {
            "lap1": "NetLab lap1 (Laptop (Noutbuk))",
            "ws1": "NetLab ws1 (Workstation (Ish stansiyasi))",
            "phone1": "NetLab phone1 (IP Telefon (VoIP))",
            "sp1": "NetLab sp1 (Smartfon (Mobile))",
            "pc1": "NetLab pc1 (Desktop PC)",
        }
        for dev_name, expected_banner in expected_banners.items():
            d = self.p["devices"][dev_name]
            rc_file = drv._write_rc(dev_name, d["type"], d)
            self.assertTrue(os.path.exists(rc_file))
            with open(rc_file) as f:
                content = f.read()
            self.assertIn(expected_banner, content)
            self.assertIn("iperf3", content)

    @unittest.skipUnless(HAS_MININET, "Mininet o'rnatilmagan")
    def test_mininet_add_node_mapping(self):
        drv = MininetDriver.__new__(MininetDriver)
        drv.net = MagicMock()
        mock_host_cls = MagicMock()

        with patch("lab.drivers.mininet_driver._mn_classes", return_value=(mock_host_cls, MagicMock(), MagicMock())):
            for dev_name in ("lap1", "ws1", "phone1", "sp1", "pc1"):
                d = self.p["devices"][dev_name]
                drv._add_node(dev_name, d)
                drv.net.addHost.assert_called_with(dev_name, cls=mock_host_cls, ip=None)

    def test_mininet_config_ns_node_gateway_and_firewall(self):
        drv = MininetDriver.__new__(MininetDriver)
        drv.project = self.p
        drv._datapath = "kernel"
        mock_node = MagicMock()
        mock_node.nameToIntf = {"lap1-eth1": MagicMock()}
        mock_node.cmd.return_value = ""
        drv.net = MagicMock()
        drv.net.get.return_value = mock_node
        drv._apply_firewall = MagicMock()

        drv._config_ns_node("lap1")
        # Check command executed on node contains default route
        cmd_call = mock_node.cmd.call_args[0][0]
        self.assertIn("ip route replace default via 10.0.0.1", cmd_call)
        self.assertIn("disable_ipv6=1", cmd_call)
        drv._apply_firewall.assert_called_with("lap1", self.p["devices"]["lap1"])

    def test_mininet_inspect_sections(self):
        drv = MininetDriver.__new__(MininetDriver)
        drv.project = self.p
        drv._running = True
        drv.lock = MagicMock()
        mock_node = MagicMock()
        mock_node.pid = 1234
        drv.net = MagicMock()
        drv.net.get.return_value = mock_node
        drv._ns_json = MagicMock(return_value=[])

        with patch("lab.drivers.mininet_driver._read_net_dev", return_value={}):
            with patch("lab.drivers.mininet_driver._run", return_value=""):
                for dev_name in ("lap1", "ws1", "phone1", "sp1"):
                    res = drv.inspect(dev_name)
                    self.assertEqual(res["device"], dev_name)
                    self.assertEqual(res["type"], self.p["devices"][dev_name]["type"])
                    titles = [s["title"] for s in res["sections"]]
                    self.assertTrue(any("Interfeyslar" in t for t in titles))
                    self.assertTrue(any("Routing jadvali" in t for t in titles))
                    self.assertTrue(any("ARP jadvali" in t for t in titles))

    def test_mininet_apply_device_config(self):
        drv = MininetDriver.__new__(MininetDriver)
        drv.project = copy.deepcopy(self.p)
        drv._require_running = MagicMock()
        drv._set_project = MagicMock()
        drv._config_ns_node = MagicMock()
        drv.lock = MagicMock()
        drv.bus = MagicMock()

        for dev_name in ("lap1", "ws1", "phone1", "sp1"):
            drv.apply_device_config(self.p, dev_name)
            drv._config_ns_node.assert_called_with(dev_name)


class TestServicesAndIPAM(unittest.TestCase):
    """Test DHCP server assignment, Firewall validation, IPAM, and CML export."""

    def test_services_resolve_dhcp_for_new_types(self):
        p = empty_project("dhcp_res")
        p["devices"] = {
            "srv1": {"id": 1, "type": "server", "config": {
                "interfaces": {"srv1-eth1": {"ip": "192.168.1.1/24"}},
                "dhcp_server": {"pools": [{"iface": "srv1-eth1", "start": "192.168.1.50", "end": "192.168.1.100"}]}
            }},
            "lap1": {"id": 2, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "dhcp"}}}},
            "phone1": {"id": 3, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "dhcp"}}}},
            "s1": {"id": 4, "type": "switch", "config": {}},
        }
        p["links"] = {
            "l1": {"a": {"dev": "srv1", "port": 1}, "b": {"dev": "s1", "port": 1}},
            "l2": {"a": {"dev": "lap1", "port": 1}, "b": {"dev": "s1", "port": 2}},
            "l3": {"a": {"dev": "phone1", "port": 1}, "b": {"dev": "s1", "port": 3}},
        }
        p_out, leases = resolve_dhcp(p)
        self.assertEqual(len(leases), 2)
        self.assertEqual(p_out["devices"]["lap1"]["config"].get("gateway"), "192.168.1.1")
        self.assertEqual(p_out["devices"]["phone1"]["config"].get("gateway"), "192.168.1.1")
        self.assertTrue(p_out["devices"]["lap1"]["config"]["interfaces"]["lap1-eth1"]["ip"].startswith("192.168.1."))

    def test_firewall_validation_on_new_types(self):
        p = empty_project("fw_test")
        for idx, dtype in enumerate(["laptop", "workstation", "ipphone", "smartphone"], 1):
            p["devices"][f"dev{idx}"] = {
                "id": idx,
                "type": dtype,
                "config": {
                    "interfaces": {f"dev{idx}-eth1": {"ip": f"10.0.{idx}.1/24"}},
                    "firewall": {
                        "default": "drop",
                        "policy": {"input": "drop", "output": "accept", "forward": "drop"},
                        "rules": [{"chain": "input", "action": "accept", "proto": "tcp", "dport": 80}]
                    }
                }
            }
        errors = validate_firewall(p)
        self.assertEqual(errors, [])

    def test_ipam_suggest_subnets(self):
        p = empty_project("ipam_test")
        p["devices"] = {
            "r1": {"id": 1, "type": "router", "config": {}},
            "lap1": {"id": 2, "type": "laptop", "config": {}},
            "ws1": {"id": 3, "type": "workstation", "config": {}},
        }
        p["links"] = {
            "l1": {"a": {"dev": "r1", "port": 1}, "b": {"dev": "lap1", "port": 1}},
            "l2": {"a": {"dev": "r1", "port": 2}, "b": {"dev": "ws1", "port": 1}},
        }
        sug = suggest_subnets_for_project(p)
        self.assertEqual(len(sug), 2)
        self.assertEqual(sug[0]["hosts"], 14)
        self.assertEqual(sug[1]["hosts"], 14)

    def test_cml_export(self):
        p = empty_project("cml_test")
        p["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "config": {}},
            "ws1": {"id": 2, "type": "workstation", "config": {}},
            "phone1": {"id": 3, "type": "ipphone", "config": {}},
            "sp1": {"id": 4, "type": "smartphone", "config": {}},
        }
        yaml_out = export_cml_yaml(p)
        self.assertIn("node_definition: desktop", yaml_out)
        self.assertIn("label: lap1", yaml_out)
        self.assertIn("label: ws1", yaml_out)
        self.assertIn("label: phone1", yaml_out)
        self.assertIn("label: sp1", yaml_out)


class TestSerializationAndIntegrity(unittest.TestCase):
    """Test serialization, JSON roundtrip, and deterministic MAC address assignment."""

    def test_json_roundtrip_and_deep_copy(self):
        p = empty_project("roundtrip")
        p["devices"] = {
            "lap1": {"id": 1, "type": "laptop", "config": {"interfaces": {"lap1-eth1": {"ip": "10.0.0.10/24"}}}},
            "ws1": {"id": 2, "type": "workstation", "config": {"interfaces": {"ws1-eth1": {"ip": "10.0.0.11/24"}}}},
            "phone1": {"id": 3, "type": "ipphone", "config": {"interfaces": {"phone1-eth1": {"ip": "10.0.0.12/24"}}}},
            "sp1": {"id": 4, "type": "smartphone", "config": {"interfaces": {"sp1-eth1": {"ip": "10.0.0.13/24"}}}},
            "pc1": {"id": 5, "type": "host", "config": {"interfaces": {"pc1-eth1": {"ip": "10.0.0.14/24"}}}},
        }
        dumped = json.dumps(p)
        loaded = json.loads(dumped)
        self.assertEqual(loaded["devices"]["lap1"]["type"], "laptop")
        self.assertEqual(loaded["devices"]["ws1"]["type"], "workstation")
        self.assertEqual(loaded["devices"]["phone1"]["type"], "ipphone")
        self.assertEqual(loaded["devices"]["sp1"]["type"], "smartphone")
        self.assertEqual(loaded["devices"]["pc1"]["type"], "host")

    def test_deterministic_mac_generation(self):
        self.assertEqual(device_mac(1, 1), "00:00:00:00:01:01")
        self.assertEqual(device_mac(2, 1), "00:00:00:00:02:01")
        self.assertEqual(device_mac(258, 2), "00:00:00:01:02:02")


if __name__ == "__main__":
    unittest.main()
