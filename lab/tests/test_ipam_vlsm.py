"""Unit tests for NetLab Subnet & VLSM Addressing Studio (IPAM).

Tests:
- lab.ipam:
  - calculate_vlsm: optimal block allocation, descending host order, capacity calculation
  - boundary alignment and zero fragmentation
  - waste and utilization percentages
  - free blocks summary
  - error handling for capacity overflow and invalid CIDRs
  - apply_ip_plan: binding IP allocations to router and host interfaces, default gateways
  - export_cisco_ios: Cisco IOS configuration syntax generation
  - export_csv: RFC 4180 CSV export
  - suggest_subnets_for_project: topology analysis
- FastAPI endpoints:
  - POST /api/ipam/vlsm/calculate
  - POST /api/ipam/vlsm/apply
  - POST /api/ipam/export/cisco
  - POST /api/ipam/export/csv
  - GET /api/ipam/suggest
"""

from __future__ import annotations

import csv
import io
import ipaddress
import unittest

from lab.ipam import (
    apply_ip_plan,
    calculate_host_bits,
    calculate_vlsm,
    export_cisco_ios,
    export_csv,
    int_to_ip,
    ip_to_int,
    suggest_subnets_for_project,
)


class TestIPAMEngine(unittest.TestCase):
    """Core IPAM & VLSM algorithmic tests."""

    def test_ip_integer_conversions(self):
        self.assertEqual(ip_to_int("0.0.0.0"), 0)
        self.assertEqual(ip_to_int("255.255.255.255"), 0xFFFFFFFF)
        self.assertEqual(ip_to_int("192.168.1.1"), (192 << 24) + (168 << 16) + (1 << 8) + 1)
        self.assertEqual(int_to_ip(0), "0.0.0.0")
        self.assertEqual(int_to_ip(0xFFFFFFFF), "255.255.255.255")

    def test_calculate_host_bits(self):
        # 2 hosts (WAN): 2 bits (4 size, 2 usable)
        self.assertEqual(calculate_host_bits(2), 2)
        # 1 host: minimum 2 bits (/30)
        self.assertEqual(calculate_host_bits(1), 2)
        # 50 hosts: 6 bits (64 size, 62 usable)
        self.assertEqual(calculate_host_bits(50), 6)
        # 120 hosts: 7 bits (128 size, 126 usable)
        self.assertEqual(calculate_host_bits(120), 7)
        # 254 hosts: 8 bits (256 size, 254 usable)
        self.assertEqual(calculate_host_bits(254), 8)
        # 255 hosts: 9 bits (512 size, 510 usable)
        self.assertEqual(calculate_host_bits(255), 9)

    def test_calculate_vlsm_standard_campus(self):
        """Standard VLSM scenario: 10.0.0.0/16 with IT(120), HR(50), WAN(2)."""
        root = "10.0.0.0/16"
        specs = [
            {"name": "WAN", "hosts": 2},
            {"name": "IT", "hosts": 120},
            {"name": "HR", "hosts": 50},
        ]
        res = calculate_vlsm(root, specs)

        self.assertEqual(res["root_cidr"], "10.0.0.0/16")
        self.assertEqual(res["total_addresses"], 65536)
        self.assertEqual(len(res["subnets"]), 3)

        subnets = res["subnets"]
        # Must be ordered largest requirement first: IT (120) -> HR (50) -> WAN (2)
        self.assertEqual(subnets[0]["name"], "IT")
        self.assertEqual(subnets[0]["cidr"], "10.0.0.0/25")
        self.assertEqual(subnets[0]["network_address"], "10.0.0.0")
        self.assertEqual(subnets[0]["netmask"], "255.255.255.128")
        self.assertEqual(subnets[0]["wildcard"], "0.0.0.127")
        self.assertEqual(subnets[0]["first_usable"], "10.0.0.1")
        self.assertEqual(subnets[0]["last_usable"], "10.0.0.126")
        self.assertEqual(subnets[0]["broadcast_address"], "10.0.0.127")
        self.assertEqual(subnets[0]["usable_hosts"], 126)
        self.assertEqual(subnets[0]["waste_hosts"], 6)

        self.assertEqual(subnets[1]["name"], "HR")
        self.assertEqual(subnets[1]["cidr"], "10.0.0.128/26")
        self.assertEqual(subnets[1]["network_address"], "10.0.0.128")
        self.assertEqual(subnets[1]["netmask"], "255.255.255.192")
        self.assertEqual(subnets[1]["wildcard"], "0.0.0.63")
        self.assertEqual(subnets[1]["first_usable"], "10.0.0.129")
        self.assertEqual(subnets[1]["last_usable"], "10.0.0.190")
        self.assertEqual(subnets[1]["broadcast_address"], "10.0.0.191")
        self.assertEqual(subnets[1]["usable_hosts"], 62)
        self.assertEqual(subnets[1]["waste_hosts"], 12)

        self.assertEqual(subnets[2]["name"], "WAN")
        self.assertEqual(subnets[2]["cidr"], "10.0.0.192/30")
        self.assertEqual(subnets[2]["network_address"], "10.0.0.192")
        self.assertEqual(subnets[2]["netmask"], "255.255.255.252")
        self.assertEqual(subnets[2]["wildcard"], "0.0.0.3")
        self.assertEqual(subnets[2]["first_usable"], "10.0.0.193")
        self.assertEqual(subnets[2]["last_usable"], "10.0.0.194")
        self.assertEqual(subnets[2]["broadcast_address"], "10.0.0.195")
        self.assertEqual(subnets[2]["usable_hosts"], 2)
        self.assertEqual(subnets[2]["waste_hosts"], 0)
        self.assertEqual(subnets[2]["utilization_pct"], 100.0)

        # Free blocks should cover 10.0.0.196 - 10.0.255.255
        self.assertTrue(len(res["free_blocks"]) > 0)
        self.assertEqual(res["allocated_addresses"], 128 + 64 + 4)
        self.assertEqual(res["free_addresses"], 65536 - (128 + 64 + 4))

    def test_calculate_vlsm_tight_capacity(self):
        """Fit exact subnets in a /24 network."""
        root = "192.168.1.0/24"
        specs = [
            {"name": "SubnetA", "hosts": 120},  # /25 = 128
            {"name": "SubnetB", "hosts": 60},   # /26 = 64
            {"name": "SubnetC", "hosts": 28},   # /27 = 32
            {"name": "SubnetD", "hosts": 12},   # /28 = 16
            {"name": "SubnetE", "hosts": 6},    # /29 = 8
            {"name": "SubnetF", "hosts": 2},    # /30 = 4
            {"name": "SubnetG", "hosts": 2},    # /30 = 4
        ]
        # Total size: 128 + 64 + 32 + 16 + 8 + 4 + 4 = 256 (100% of /24)
        res = calculate_vlsm(root, specs)
        self.assertEqual(res["allocated_addresses"], 256)
        self.assertEqual(res["free_addresses"], 0)
        self.assertEqual(res["overall_utilization_pct"], 100.0)
        self.assertEqual(len(res["free_blocks"]), 0)
        self.assertEqual(len(res["subnets"]), 7)

    def test_calculate_vlsm_overflow_error(self):
        """Requesting more hosts than root network capacity raises ValueError."""
        root = "192.168.1.0/24"
        specs = [
            {"name": "Big1", "hosts": 150},  # needs /24 (256)
            {"name": "Big2", "hosts": 150},  # cannot fit another /24
        ]
        with self.assertRaises(ValueError) as ctx:
            calculate_vlsm(root, specs)
        self.assertIn("sig'imi yetarli emas", str(ctx.exception))

    def test_calculate_vlsm_invalid_cidr(self):
        with self.assertRaises(ValueError):
            calculate_vlsm("invalid-cidr", [{"name": "A", "hosts": 10}])
        with self.assertRaises(ValueError):
            calculate_vlsm("", [{"name": "A", "hosts": 10}])

    def test_calculate_vlsm_empty_specs(self):
        res = calculate_vlsm("10.0.0.0/24", [])
        self.assertEqual(res["allocated_addresses"], 0)
        self.assertEqual(res["free_addresses"], 256)
        self.assertEqual(len(res["subnets"]), 0)
        self.assertEqual(len(res["free_blocks"]), 1)


class TestIPAMApplication(unittest.TestCase):
    """Tests for applying IP plans to project devices and interfaces."""

    def setUp(self):
        self.project = {
            "name": "enterprise_test",
            "devices": {
                "r1": {
                    "id": 1,
                    "type": "router",
                    "config": {
                        "interfaces": {
                            "r1-eth1": {},
                            "r1-eth2": {},
                        }
                    }
                },
                "pc1": {
                    "id": 2,
                    "type": "host",
                    "config": {
                        "interfaces": {
                            "pc1-eth1": {}
                        }
                    }
                },
                "pc2": {
                    "id": 3,
                    "type": "host",
                    "config": {
                        "interfaces": {
                            "pc2-eth1": {}
                        }
                    }
                }
            },
            "links": {
                "link1": {
                    "a": {"dev": "r1", "port": 1},
                    "b": {"dev": "pc1", "port": 1}
                }
            }
        }

    def test_apply_ip_plan_with_connected_links(self):
        plan = calculate_vlsm("10.1.0.0/24", [
            {"name": "LAN_HQ", "hosts": 50, "device": "r1", "interface": "r1-eth1"}
        ])
        result = apply_ip_plan(self.project, plan)
        self.assertEqual(result["status"], "ok")
        self.assertGreater(result["applied_count"], 0)

        updated = result["project"]
        # Router should have first usable IP as gateway: 10.1.0.1/26
        r1_ip = updated["devices"]["r1"]["config"]["interfaces"]["r1-eth1"]["ip"]
        self.assertEqual(r1_ip, "10.1.0.1/26")

        # pc1 is connected to r1-eth1, so it should receive next IP 10.1.0.2/26 and gateway 10.1.0.1
        pc1_ip = updated["devices"]["pc1"]["config"]["interfaces"]["pc1-eth1"]["ip"]
        pc1_gw = updated["devices"]["pc1"]["config"]["gateway"]
        self.assertEqual(pc1_ip, "10.1.0.2/26")
        self.assertEqual(pc1_gw, "10.1.0.1")

    def test_apply_ip_plan_member_devices(self):
        plan = calculate_vlsm("172.16.0.0/24", [
            {
                "name": "Servers",
                "hosts": 30,
                "device": "r1",
                "interface": "r1-eth2",
                "member_devices": ["pc2"]
            }
        ])
        result = apply_ip_plan(self.project, plan)
        updated = result["project"]

        # pc2 should get assigned IP and gateway
        pc2_ip = updated["devices"]["pc2"]["config"]["interfaces"]["pc2-eth1"]["ip"]
        pc2_gw = updated["devices"]["pc2"]["config"]["gateway"]
        self.assertTrue(pc2_ip.startswith("172.16.0."))
        self.assertEqual(pc2_gw, "172.16.0.1")


class TestIPAMExports(unittest.TestCase):
    """Tests for Cisco IOS CLI and CSV export formatters."""

    def setUp(self):
        self.plan = calculate_vlsm("192.168.10.0/24", [
            {"name": "Management", "hosts": 14, "device": "r1", "interface": "r1-eth1"},
            {"name": "VLAN20_Voice", "hosts": 6, "device": "r1", "interface": "r1-eth1", "vlan": 20},
        ])

    def test_export_cisco_ios(self):
        ios_text = export_cisco_ios(self.plan)
        self.assertIn("configure terminal", ios_text)
        self.assertIn("interface GigabitEthernet0/1", ios_text)
        self.assertIn("ip address 192.168.10.1 255.255.255.240", ios_text)
        self.assertIn("interface GigabitEthernet0/1.20", ios_text)
        self.assertIn("encapsulation dot1Q 20", ios_text)
        self.assertIn("no shutdown", ios_text)
        self.assertIn("write memory", ios_text)

    def test_export_csv(self):
        csv_text = export_csv(self.plan)
        reader = csv.reader(io.StringIO(csv_text))
        rows = list(reader)
        # Header + 2 subnets
        self.assertEqual(len(rows), 3)
        self.assertEqual(rows[0][0], "Subnet Name")
        self.assertEqual(rows[0][4], "Prefix")
        self.assertEqual(rows[1][0], "Management")
        self.assertEqual(rows[1][5], "192.168.10.0/28")
        self.assertEqual(rows[2][0], "VLAN20_Voice")


class TestIPAMTopologySuggestions(unittest.TestCase):
    """Tests for auto-detecting subnet requirements from project topology."""

    def test_suggest_wan_and_lan(self):
        proj = {
            "devices": {
                "r1": {"type": "router"},
                "r2": {"type": "router"},
                "s1": {"type": "switch"},
                "pc1": {"type": "host"},
            },
            "links": {
                "l1": {"a": {"dev": "r1", "port": 1}, "b": {"dev": "r2", "port": 1}},
                "l2": {"a": {"dev": "r1", "port": 2}, "b": {"dev": "s1", "port": 1}},
            }
        }
        suggestions = suggest_subnets_for_project(proj)
        self.assertTrue(any(s["hosts"] == 2 and "WAN" in s["name"] for s in suggestions))
        self.assertTrue(any(s["hosts"] >= 14 and "LAN" in s["name"] for s in suggestions))


class TestIPAMServerAPI(unittest.TestCase):
    """Integration tests for FastAPI endpoints."""

    def setUp(self):
        from fastapi.testclient import TestClient
        from lab.server import create_app
        self.app = create_app("demo")
        self.client = TestClient(self.app)

    def test_api_vlsm_calculate_success(self):
        res = self.client.post("/api/ipam/vlsm/calculate", json={
            "root_cidr": "10.50.0.0/16",
            "subnets": [
                {"name": "HQ_Dept", "hosts": 250},
                {"name": "Branch_Dept", "hosts": 60},
            ]
        })
        self.assertEqual(res.status_code, 200)
        data = res.json()
        self.assertEqual(len(data["subnets"]), 2)
        self.assertEqual(data["subnets"][0]["cidr"], "10.50.0.0/24")

    def test_api_vlsm_calculate_validation_error(self):
        res = self.client.post("/api/ipam/vlsm/calculate", json={
            "root_cidr": "invalid-root",
            "subnets": []
        })
        self.assertEqual(res.status_code, 400)

    def test_api_vlsm_apply(self):
        proj = {
            "devices": {
                "r1": {"type": "router", "config": {"interfaces": {"r1-eth1": {}}}},
            }
        }
        res = self.client.post("/api/ipam/vlsm/apply", json={
            "project": proj,
            "allocations": [
                {
                    "name": "LAN",
                    "cidr": "192.168.5.0/24",
                    "prefix_len": 24,
                    "first_usable": "192.168.5.1",
                    "device": "r1",
                    "interface": "r1-eth1"
                }
            ]
        })
        self.assertEqual(res.status_code, 200)
        data = res.json()
        self.assertEqual(data["status"], "ok")
        self.assertEqual(data["applied_count"], 1)

    def test_api_export_cisco_and_csv(self):
        subnets = [
            {
                "name": "Office",
                "cidr": "10.0.1.0/24",
                "gateway": "10.0.1.1",
                "netmask": "255.255.255.0",
                "requested_hosts": 100,
                "usable_hosts": 254,
                "interface": "r1-eth1"
            }
        ]
        res_cisco = self.client.post("/api/ipam/export/cisco", json={"subnets": subnets})
        self.assertEqual(res_cisco.status_code, 200)
        self.assertIn("GigabitEthernet0/1", res_cisco.json()["config"])

        res_csv = self.client.post("/api/ipam/export/csv", json={"subnets": subnets})
        self.assertEqual(res_csv.status_code, 200)
        self.assertIn("text/csv", res_csv.headers["content-type"])
        self.assertIn("Office", res_csv.text)

    def test_api_suggest(self):
        res = self.client.get("/api/ipam/suggest")
        self.assertEqual(res.status_code, 200)
        self.assertIn("suggestions", res.json())


if __name__ == "__main__":
    unittest.main()
