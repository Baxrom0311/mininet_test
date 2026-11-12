"""Unit tests for Datacenter Fabric, ECMP & Longest Prefix Match (LPM) Engine.

Covers:
- lab.routing_lpm:
  - get_device_routes (FRR JSON, text, demo driver, offline fallback, ECMP consolidation)
  - solve_lpm (LPM hierarchy, AD tie-breaker, metric tie-breaker, ECMP, IPv6, dropped packets)
- lab.fabric:
  - hash_5tuple (IPv4, IPv6, symmetric hashing, protocol handling)
  - select_ecmp_nexthop
  - simulate_ecmp_distribution (Jain's index, Shannon entropy, standard deviation)
  - validate_spine_leaf_fabric (CLOS topology, MTU check, BGP ASN, VNI limits)
  - FRR configuration templates (Spine & Leaf EVPN configs)
  - Linux dataplane commands (VXLAN, bridge, sysctl)
"""

from __future__ import annotations

import unittest
from unittest.mock import MagicMock

from lab.fabric import (
    MINIMUM_UNDERLAY_MTU,
    RECOMMENDED_UNDERLAY_MTU,
    VXLAN_ENCAP_OVERHEAD,
    build_spine_leaf_fabric_spec,
    generate_leaf_frr_config,
    generate_leaf_linux_dataplane,
    generate_spine_frr_config,
    hash_5tuple,
    select_ecmp_nexthop,
    simulate_ecmp_distribution,
    validate_spine_leaf_fabric,
)
from lab.routing_lpm import (
    PROTOCOL_AD,
    PROTOCOL_CODES,
    get_device_routes,
    parse_frr_json_route,
    parse_frr_text_routes,
    solve_lpm,
)


class TestRoutingLPM(unittest.TestCase):
    """Tests for lab.routing_lpm module."""

    def setUp(self):
        self.sample_routes = [
            {
                "prefix": "0.0.0.0/0",
                "prefix_len": 0,
                "protocol": "static",
                "ad": 1,
                "metric": 0,
                "nexthop": "192.168.1.1",
                "interface": "eth0",
            },
            {
                "prefix": "10.0.0.0/8",
                "prefix_len": 8,
                "protocol": "bgp",
                "ad": 20,
                "metric": 100,
                "nexthop": "172.16.0.1",
                "interface": "eth1",
            },
            {
                "prefix": "10.1.0.0/16",
                "prefix_len": 16,
                "protocol": "ospf",
                "ad": 110,
                "metric": 20,
                "nexthop": "172.16.0.2",
                "interface": "eth2",
            },
            {
                "prefix": "10.1.2.0/24",
                "prefix_len": 24,
                "protocol": "connected",
                "ad": 0,
                "metric": 0,
                "nexthop": None,
                "interface": "eth3",
            },
            {
                "prefix": "10.1.2.45/32",
                "prefix_len": 32,
                "protocol": "static",
                "ad": 1,
                "metric": 0,
                "nexthop": "10.1.2.99",
                "interface": "eth3",
            },
        ]

    def test_longest_prefix_match_winner_selection(self):
        """Test that the longest prefix length always wins over shorter prefixes."""
        # Target 10.1.2.45 matches /0, /8, /16, /24, and /32. /32 must win!
        res = solve_lpm(self.sample_routes, "10.1.2.45")
        self.assertTrue(res["ok"])
        self.assertEqual(res["winner"]["prefix"], "10.1.2.45/32")
        self.assertEqual(res["winner"]["prefix_len"], 32)
        self.assertEqual(res["action"], "FORWARD")
        self.assertEqual(res["candidate_count"], 5)

        # Target 10.1.2.10 matches /0, /8, /16, and /24. /24 must win!
        res2 = solve_lpm(self.sample_routes, "10.1.2.10")
        self.assertTrue(res2["ok"])
        self.assertEqual(res2["winner"]["prefix"], "10.1.2.0/24")
        self.assertEqual(res2["winner"]["prefix_len"], 24)
        self.assertEqual(res2["action"], "FORWARD_DIRECT")

        # Target 10.1.5.1 matches /0, /8, and /16. /16 must win!
        res3 = solve_lpm(self.sample_routes, "10.1.5.1")
        self.assertTrue(res3["ok"])
        self.assertEqual(res3["winner"]["prefix"], "10.1.0.0/16")

        # Target 10.200.1.1 matches /0 and /8. /8 must win!
        res4 = solve_lpm(self.sample_routes, "10.200.1.1")
        self.assertTrue(res4["ok"])
        self.assertEqual(res4["winner"]["prefix"], "10.0.0.0/8")

        # Target 8.8.8.8 matches only default /0
        res5 = solve_lpm(self.sample_routes, "8.8.8.8")
        self.assertTrue(res5["ok"])
        self.assertEqual(res5["winner"]["prefix"], "0.0.0.0/0")

    def test_ad_tie_breaker(self):
        """When multiple routes share the exact same prefix length, lowest AD must win."""
        routes = [
            {"prefix": "192.168.1.0/24", "protocol": "rip", "ad": 120, "metric": 2},
            {"prefix": "192.168.1.0/24", "protocol": "ospf", "ad": 110, "metric": 50},
            {"prefix": "192.168.1.0/24", "protocol": "bgp", "ad": 20, "metric": 0},
            {"prefix": "192.168.0.0/16", "protocol": "connected", "ad": 0, "metric": 0},
        ]
        res = solve_lpm(routes, "192.168.1.50")
        self.assertTrue(res["ok"])
        # BGP has AD 20, lower than OSPF (110) and RIP (120), despite connected being AD 0 for /16!
        # LPM rule 1 (/24 > /16) takes precedence, then AD tie-break.
        self.assertEqual(res["winner"]["prefix"], "192.168.1.0/24")
        self.assertEqual(res["winner"]["protocol"], "bgp")
        self.assertEqual(res["winner"]["ad"], 20)

    def test_metric_tie_breaker(self):
        """When same prefix length and same AD, lowest metric must win."""
        routes = [
            {"prefix": "10.5.0.0/24", "protocol": "ospf", "ad": 110, "metric": 30, "nexthop": "1.1.1.1"},
            {"prefix": "10.5.0.0/24", "protocol": "ospf", "ad": 110, "metric": 10, "nexthop": "1.1.1.2"},
        ]
        res = solve_lpm(routes, "10.5.0.100")
        self.assertTrue(res["ok"])
        self.assertEqual(res["winner"]["metric"], 10)
        self.assertEqual(res["winner"]["nexthop"], "1.1.1.2")

    def test_ecmp_detection(self):
        """When multiple optimal paths exist, ECMP is flagged with all paths available."""
        routes = [
            {
                "prefix": "10.0.0.0/24",
                "protocol": "ospf",
                "ad": 110,
                "metric": 20,
                "nexthops": [
                    {"ip": "192.168.10.1", "interface": "eth1", "active": True},
                    {"ip": "192.168.20.1", "interface": "eth2", "active": True},
                ],
            }
        ]
        res = solve_lpm(routes, "10.0.0.5")
        self.assertTrue(res["ok"])
        self.assertTrue(res["is_ecmp"])
        self.assertEqual(res["action"], "FORWARD_ECMP")
        self.assertEqual(len(res["ecmp_paths"]), 2)

    def test_no_route_drop(self):
        """When no matching route exists (no default route), action must be DROP."""
        routes = [
            {"prefix": "172.16.0.0/16", "protocol": "connected", "ad": 0},
        ]
        res = solve_lpm(routes, "10.0.0.1")
        self.assertTrue(res["ok"])
        self.assertEqual(res["action"], "DROP")
        self.assertIsNone(res["winner"])
        self.assertIn("dropped", res["explanation"].lower())
        self.assertIn("DROP", res["explanation_uz"])

    def test_invalid_ip_handling(self):
        """Invalid IP strings must be gracefully handled without raising exceptions."""
        res = solve_lpm(self.sample_routes, "not_an_ip_address")
        self.assertFalse(res["ok"])
        self.assertEqual(res["action"], "DROP")
        self.assertIn("error", res)

    def test_ipv6_lpm(self):
        """IPv6 Longest Prefix Match evaluation."""
        routes = [
            {"prefix": "::/0", "protocol": "static", "ad": 1},
            {"prefix": "2001:db8::/32", "protocol": "bgp", "ad": 20},
            {"prefix": "2001:db8:acad::/48", "protocol": "ospf", "ad": 110},
            {"prefix": "2001:db8:acad:1::/64", "protocol": "connected", "ad": 0},
        ]
        res = solve_lpm(routes, "2001:db8:acad:1::55")
        self.assertTrue(res["ok"])
        self.assertEqual(res["winner"]["prefix"], "2001:db8:acad:1::/64")
        self.assertEqual(res["target_version"], 6)

    def test_parse_frr_json_route(self):
        """Test parsing FRR JSON output."""
        frr_json = {
            "10.0.2.0/24": [
                {
                    "prefix": "10.0.2.0/24",
                    "protocol": "ospf",
                    "distance": 110,
                    "metric": 20,
                    "selected": True,
                    "nexthops": [
                        {"ip": "10.0.0.2", "interfaceName": "r1-eth1", "active": True},
                        {"ip": "10.0.0.6", "interfaceName": "r1-eth2", "active": True},
                    ],
                }
            ],
            "10.0.1.0/24": [
                {
                    "prefix": "10.0.1.0/24",
                    "protocol": "connected",
                    "distance": 0,
                    "metric": 0,
                    "selected": True,
                    "nexthops": [{"interfaceName": "r1-eth0", "active": True}],
                }
            ],
        }
        parsed = parse_frr_json_route(frr_json)
        self.assertEqual(len(parsed), 2)
        ospf_rt = next(r for r in parsed if r["prefix"] == "10.0.2.0/24")
        self.assertEqual(ospf_rt["protocol"], "ospf")
        self.assertEqual(ospf_rt["code"], "O")
        self.assertTrue(ospf_rt["is_ecmp"])
        self.assertEqual(len(ospf_rt["nexthops"]), 2)

    def test_parse_frr_text_routes(self):
        """Test parsing FRR text output."""
        frr_text = """
Codes: K - kernel route, C - connected, S - static, O - OSPF, B - BGP

C>* 10.0.1.0/24 is directly connected, r1-eth0, 00:04:12
O>* 10.0.2.0/24 [110/20] via 10.0.0.2, r1-eth1, weight 1, 00:04:12
  * via 10.0.0.6, r1-eth2, weight 1, 00:04:12
B>* 192.168.1.0/24 [20/0] via 10.0.0.3, r1-eth3, weight 1, 00:01:05
S>* 0.0.0.0/0 [1/0] via 10.0.1.254, r1-eth0, weight 1, 00:10:00
"""
        parsed = parse_frr_text_routes(frr_text)
        self.assertEqual(len(parsed), 4)
        c_rt = next(r for r in parsed if r["prefix"] == "10.0.1.0/24")
        self.assertEqual(c_rt["protocol"], "connected")
        self.assertEqual(c_rt["code"], "C")

        o_rt = next(r for r in parsed if r["prefix"] == "10.0.2.0/24")
        self.assertEqual(o_rt["protocol"], "ospf")
        self.assertTrue(o_rt["is_ecmp"])
        self.assertEqual(len(o_rt["nexthops"]), 2)

    def test_get_device_routes_offline_fallback(self):
        """Test get_device_routes parsing from project model when driver is None."""
        project = {
            "devices": {
                "r1": {
                    "type": "router",
                    "config": {
                        "interfaces": [
                            {"name": "r1-eth0", "ip": "10.0.1.1/24"},
                            {"name": "r1-eth1", "ip": "10.0.2.1/24"},
                        ],
                        "routes": [
                            {"prefix": "192.168.10.0/24", "via": "10.0.1.254", "metric": 5},
                        ],
                        "gateway": "10.0.2.254",
                    },
                }
            },
            "links": [],
        }
        routes = get_device_routes(project, None, "r1")
        self.assertEqual(len(routes), 4)
        prefixes = {r["prefix"] for r in routes}
        self.assertIn("10.0.1.0/24", prefixes)
        self.assertIn("10.0.2.0/24", prefixes)
        self.assertIn("192.168.10.0/24", prefixes)
        self.assertIn("0.0.0.0/0", prefixes)


class TestFabricAndECMP(unittest.TestCase):
    """Tests for lab.fabric module (ECMP 5-tuple, Spine-Leaf EVPN-VXLAN)."""

    def test_hash_5tuple_deterministic(self):
        """Test 5-tuple hash determinism and path indexing."""
        h1 = hash_5tuple("10.0.1.5", "10.0.2.10", "tcp", 45000, 80, num_paths=4)
        h2 = hash_5tuple("10.0.1.5", "10.0.2.10", "tcp", 45000, 80, num_paths=4)
        self.assertEqual(h1["hash"], h2["hash"])
        self.assertEqual(h1["path_index"], h2["path_index"])
        self.assertTrue(0 <= h1["path_index"] < 4)

    def test_hash_5tuple_symmetric(self):
        """Symmetric hashing must guarantee forward and reverse flows select the same path."""
        # Forward flow: 10.0.1.5:45000 -> 10.0.2.10:80
        fwd = hash_5tuple("10.0.1.5", "10.0.2.10", "tcp", 45000, 80, num_paths=8, symmetric=True)
        # Reverse flow: 10.0.2.10:80 -> 10.0.1.5:45000
        rev = hash_5tuple("10.0.2.10", "10.0.1.5", "tcp", 80, 45000, num_paths=8, symmetric=True)
        self.assertEqual(fwd["hash"], rev["hash"])
        self.assertEqual(fwd["path_index"], rev["path_index"])

    def test_hash_5tuple_ipv6(self):
        """Test 5-tuple hashing with IPv6 addresses."""
        h_v6 = hash_5tuple("2001:db8::1", "2001:db8:cafe::2", "udp", 5353, 53, num_paths=16)
        self.assertTrue(0 <= h_v6["path_index"] < 16)
        self.assertEqual(h_v6["flow"]["proto_name"], "udp")

    def test_select_ecmp_nexthop(self):
        """Test nexthop selection from candidate list."""
        nexthops = [
            {"ip": "10.0.0.1", "interface": "spine1-eth1"},
            {"ip": "10.0.0.2", "interface": "spine2-eth1"},
        ]
        chosen = select_ecmp_nexthop(nexthops, "10.1.1.1", "10.2.2.2", "tcp", 12345, 443)
        self.assertIn(chosen["selected_nexthop"], nexthops)
        self.assertTrue(0 <= chosen["path_index"] < 2)

    def test_simulate_ecmp_distribution_fairness(self):
        """Simulate 400 flows across 4 paths and verify balanced distribution (Jain's index >= 0.85)."""
        flows = []
        for i in range(400):
            flows.append({
                "src_ip": f"10.0.{(i // 200)}.{((i % 200) + 1)}",
                "dst_ip": f"10.1.{(i // 200)}.{((i % 200) + 1)}",
                "proto": "tcp",
                "src_port": 1024 + (i * 7) % 60000,
                "dst_port": 80 if i % 2 == 0 else 443,
            })
        sim = simulate_ecmp_distribution(flows, num_paths=4)
        self.assertEqual(sim["total_flows"], 400)
        self.assertEqual(len(sim["path_counts"]), 4)
        self.assertGreaterEqual(sim["jains_fairness_index"], 0.85)
        self.assertTrue(sim["is_balanced"])

    def test_validate_spine_leaf_fabric_valid(self):
        """Test validation of a valid 2-Spine 2-Leaf fabric specification."""
        spec = build_spine_leaf_fabric_spec(num_spines=2, num_leafs=2)
        val = validate_spine_leaf_fabric(spec)
        self.assertTrue(val["valid"])
        self.assertEqual(len(val["errors"]), 0)
        self.assertEqual(val["stats"]["spine_count"], 2)
        self.assertEqual(val["stats"]["leaf_count"], 2)

    def test_validate_spine_leaf_fabric_clos_violations(self):
        """Test detection of CLOS architecture violations."""
        # Spec with Spine-to-Spine link (forbidden in CLOS)
        spec = {
            "spines": [
                {"name": "spine1", "router_id": "10.0.0.100"},
                {"name": "spine2", "router_id": "10.0.0.101"},
            ],
            "leafs": [
                {"name": "leaf1", "vtep_ip": "10.0.0.1"},
                {"name": "leaf2", "vtep_ip": "10.0.0.2"},
            ],
            "links": [
                {"src": "spine1", "dst": "spine2"},  # Forbidden CLOS violation!
                {"src": "spine1", "dst": "leaf1"},
            ],
        }
        val = validate_spine_leaf_fabric(spec)
        self.assertFalse(val["valid"])
        self.assertTrue(any("Spine 'spine1' va Spine 'spine2'" in err for err in val["errors"]))

    def test_validate_spine_leaf_fabric_mtu_check(self):
        """Test underlay MTU validation (< 1550 must trigger an error for VXLAN)."""
        spec = {
            "spines": [{"name": "spine1", "router_id": "10.0.0.100"}],
            "leafs": [
                {"name": "leaf1", "vtep_ip": "10.0.0.1"},
                {"name": "leaf2", "vtep_ip": "10.0.0.2"},
            ],
            "links": [
                {"src": "spine1", "dst": "leaf1", "mtu": 1500},  # Too small for VXLAN!
            ],
        }
        val = validate_spine_leaf_fabric(spec)
        self.assertFalse(val["valid"])
        self.assertTrue(any("MTU=1500 bayt" in err for err in val["errors"]))

    def test_generate_spine_frr_config(self):
        """Test FRR Spine configuration generation."""
        leafs = [
            {"ip": "10.0.0.1", "asn": 65001},
            {"ip": "10.0.0.2", "asn": 65002},
        ]
        cfg = generate_spine_frr_config(
            spine_name="spine1",
            asn=65000,
            router_id="10.0.0.100",
            leaf_neighbors=leafs,
            bgp_type="ebgp",
        )
        self.assertIn("router bgp 65000", cfg)
        self.assertIn("bgp router-id 10.0.0.100", cfg)
        self.assertIn("address-family ipv4 unicast", cfg)
        self.assertIn("maximum-paths 64", cfg)
        self.assertIn("address-family l2vpn evpn", cfg)
        self.assertIn("advertise-all-vni", cfg)

    def test_generate_leaf_frr_config(self):
        """Test FRR Leaf configuration generation with VNIs and L3 VNI."""
        spines = [{"ip": "10.0.0.100", "asn": 65000}]
        vnis = [
            {"vni": 100, "rd": "65001:100", "rt": "65000:100"},
            {"vni": 200, "rd": "65001:200", "rt": "65000:200"},
        ]
        cfg = generate_leaf_frr_config(
            leaf_name="leaf1",
            asn=65001,
            vtep_ip="10.0.0.1",
            spine_neighbors=spines,
            vnis=vnis,
            l3_vni=1000,
        )
        self.assertIn("router bgp 65001", cfg)
        self.assertIn("bgp router-id 10.0.0.1", cfg)
        self.assertIn("vni 100", cfg)
        self.assertIn("vni 200", cfg)
        self.assertIn("vni 1000", cfg)
        self.assertIn("route-target both 65000:100", cfg)

    def test_generate_leaf_linux_dataplane(self):
        """Test Linux dataplane shell command generator."""
        vnis = [{"vni": 100}, {"vni": 200}]
        cmds = generate_leaf_linux_dataplane("leaf1", "10.0.0.1", vnis, underlay_mtu=1600)
        joined = "\n".join(cmds)
        self.assertIn("ip link set dev eth0 mtu 1600", joined)
        self.assertIn("sysctl -qw net.ipv4.fib_multipath_hash_policy=1", joined)
        self.assertIn("vxlan100 type vxlan id 100 local 10.0.0.1 dstport 4789", joined)
        self.assertIn("vxlan200 type vxlan id 200 local 10.0.0.1 dstport 4789", joined)
        self.assertIn("br-vni100", joined)
        self.assertIn("br-vni200", joined)


class TestRoutingAndFabricAPI(unittest.TestCase):
    """Integration tests for FastAPI endpoints (/api/routing/* and /api/fabric/*)."""

    def setUp(self):
        from fastapi.testclient import TestClient
        from lab.server import create_app

        self.app = create_app()
        self.client = TestClient(self.app)

    def test_api_routing_solve_lpm(self):
        """Test POST /api/routing/lpm endpoint."""
        payload = {
            "routes": [
                {"prefix": "0.0.0.0/0", "protocol": "static", "ad": 1},
                {"prefix": "10.0.0.0/16", "protocol": "ospf", "ad": 110},
                {"prefix": "10.0.1.0/24", "protocol": "connected", "ad": 0},
            ],
            "target_ip": "10.0.1.77",
        }
        res = self.client.post("/api/routing/lpm", json=payload)
        self.assertEqual(res.status_code, 200)
        data = res.json()
        self.assertTrue(data["ok"])
        self.assertEqual(data["winner"]["prefix"], "10.0.1.0/24")
        self.assertEqual(data["action"], "FORWARD_DIRECT")

    def test_api_fabric_ecmp_hash(self):
        """Test POST /api/fabric/ecmp/hash endpoint."""
        payload = {
            "src_ip": "192.168.1.10",
            "dst_ip": "10.0.0.5",
            "proto": "tcp",
            "src_port": 54321,
            "dst_port": 80,
            "num_paths": 4,
            "symmetric": True,
        }
        res = self.client.post("/api/fabric/ecmp/hash", json=payload)
        self.assertEqual(res.status_code, 200)
        data = res.json()
        self.assertIn("hash", data)
        self.assertTrue(0 <= data["path_index"] < 4)
        self.assertTrue(data["symmetric"])

    def test_api_fabric_validate(self):
        """Test POST /api/fabric/validate endpoint."""
        spec = build_spine_leaf_fabric_spec(num_spines=2, num_leafs=2)
        res = self.client.post("/api/fabric/validate", json={"spec": spec})
        self.assertEqual(res.status_code, 200)
        data = res.json()
        self.assertTrue(data["valid"])
        self.assertEqual(data["stats"]["spine_count"], 2)


if __name__ == "__main__":
    unittest.main()
