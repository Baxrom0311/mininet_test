"""Comprehensive test suite for Global Internet Observatory & Architecture Engine.

Covers:
1. Optical physics, speed of light in silica fiber, Snell's law, and Haversine geodesics
2. Subsea fiber optic cables dataset (MAREA, Dunant, SEA-ME-WE-5, TAT-14, FASTER, EllaLink)
3. DNS Hierarchy & Recursive Resolution Engine (13 Root clusters A-M, TLD registries, Authoritative NS, DNSSEC chain)
4. Global BGP & Autonomous Systems (AS) Fabric (Tier-1, Tier-2/3, IXPs, BGP Best Path RFC 4271, RPKI ROA validation)
5. BGP Anycast Engine (10+ global PoPs, nearest PoP routing, failover simulation)
6. "Life of a Packet" 14-Step Timeline Tracer
7. "Mini-Internet" NetLab Project Generator and schema validation
8. FastAPI Server REST API Endpoints (/api/internet/*)
"""

import unittest
from fastapi.testclient import TestClient

from lab.engines.internet_observatory import (
    ANYCAST_POPS,
    AUTONOMOUS_SYSTEMS,
    DELAY_PER_KM_MS,
    EARTH_RADIUS_KM,
    FIBER_REFRACTIVE_INDEX_N,
    IXPS,
    KNOWN_DOMAINS,
    ROOT_SERVERS,
    SPEED_OF_LIGHT_FIBER_KM_S,
    SPEED_OF_LIGHT_VACUUM_KM_S,
    SUBSEA_CABLES,
    TLD_REGISTRY,
    InternetObservatoryEngine,
    calculate_bgp_path,
    calculate_subsea_latency,
    generate_mini_internet_project,
    haversine_distance,
    internet_observatory,
    resolve_city_coords,
    simulate_anycast,
    trace_dns,
    trace_packet_journey,
    validate_rpki,
)
from lab.model import validate_project
from lab.server import create_app


class TestInternetObservatoryPhysics(unittest.TestCase):
    """Tests optical physics constants, propagation delay formulas, and geodesics."""

    def test_optical_physical_constants(self):
        # Speed of light in vacuum is ~299,792 km/s
        self.assertAlmostEqual(SPEED_OF_LIGHT_VACUUM_KM_S, 299792.458, places=2)
        # Refractive index of standard single mode silica fiber is ~1.4682
        self.assertAlmostEqual(FIBER_REFRACTIVE_INDEX_N, 1.4682, places=3)
        # Speed in silica fiber v = c / n (~204,190 km/s)
        expected_v = SPEED_OF_LIGHT_VACUUM_KM_S / FIBER_REFRACTIVE_INDEX_N
        self.assertAlmostEqual(SPEED_OF_LIGHT_FIBER_KM_S, expected_v, places=1)
        self.assertGreater(SPEED_OF_LIGHT_FIBER_KM_S, 200000.0)
        self.assertLess(SPEED_OF_LIGHT_FIBER_KM_S, 210000.0)
        # Delay per km: ~0.004897 ms/km (~4.9 us/km)
        self.assertAlmostEqual(DELAY_PER_KM_MS, (1.0 / expected_v) * 1000.0, places=6)

    def test_haversine_distance(self):
        # Same location should be 0 km
        tashkent_coords = (41.2995, 69.2401)
        self.assertAlmostEqual(haversine_distance(tashkent_coords, tashkent_coords), 0.0, places=2)
        # Tashkent to Samarkand: ~270 km
        samarkand_coords = (39.6270, 66.9750)
        dist_tash_sam = haversine_distance(tashkent_coords, samarkand_coords)
        self.assertGreater(dist_tash_sam, 240.0)
        self.assertLess(dist_tash_sam, 300.0)
        # London to New York: ~5570 km
        london_coords = (51.5074, -0.1278)
        ny_coords = (40.7128, -74.0060)
        dist_lon_ny = haversine_distance(london_coords, ny_coords)
        self.assertGreater(dist_lon_ny, 5400.0)
        self.assertLess(dist_lon_ny, 5700.0)
        # Antipodal points must not raise ValueError
        import math
        self.assertAlmostEqual(haversine_distance((0.0, 0.0), (0.0, 180.0)), math.pi * EARTH_RADIUS_KM, delta=1.0)
        self.assertAlmostEqual(
            haversine_distance((41.2995, 69.2401), (-41.2995, -110.7599)),
            math.pi * EARTH_RADIUS_KM,
            delta=1.0,
        )

    def test_city_resolution(self):
        name, coords = resolve_city_coords("Tashkent")
        self.assertEqual(name, "Tashkent")
        self.assertAlmostEqual(coords[0], 41.2995, places=2)

        name2, coords2 = resolve_city_coords("Frankfurt")
        self.assertIn("Frankfurt", name2)
        self.assertAlmostEqual(coords2[0], 50.1109, places=2)


class TestSubseaCablesAndLatency(unittest.TestCase):
    """Tests subsea cable specifications and latency calculations."""

    def test_subsea_cables_dataset(self):
        required_cables = ["marea", "dunant", "seamewe5", "tat14", "faster", "ellalink"]
        for cid in required_cables:
            self.assertIn(cid, SUBSEA_CABLES)
            cable = SUBSEA_CABLES[cid]
            self.assertIn("name", cable)
            self.assertGreater(cable["length_km"], 1000)
            self.assertGreater(cable["design_capacity_tbps"], 5.0)
            self.assertGreaterEqual(len(cable["landing_points"]), 2)
            self.assertIn("owners", cable)

    def test_calculate_subsea_latency_transatlantic(self):
        res = calculate_subsea_latency("London", "New York")
        self.assertTrue(res["ok"])
        self.assertIn("Dunant", res["subsea_cables_traversed"])
        self.assertIn("MAREA", res["subsea_cables_traversed"])
        self.assertGreater(res["geodesic_distance_km"], 5000.0)
        self.assertGreater(res["fiber_distance_km"], res["geodesic_distance_km"])
        self.assertEqual(res["real_world_measured_rtt_ms"], 65.0)
        self.assertGreater(res["theoretical_rtt_ms"], 40.0)
        self.assertLessEqual(res["theoretical_rtt_ms"], res["real_world_measured_rtt_ms"])
        self.assertIn("optical_transit_ms", res["breakdown"])

    def test_calculate_subsea_latency_eurasian(self):
        res = calculate_subsea_latency("Tashkent", "Frankfurt")
        self.assertTrue(res["ok"])
        self.assertEqual(res["real_world_measured_rtt_ms"], 46.0)
        self.assertGreater(res["fiber_distance_km"], 4000.0)
        self.assertGreater(res["theoretical_rtt_ms"], 30.0)

    def test_calculate_subsea_latency_transpacific(self):
        res = calculate_subsea_latency("Los Angeles", "Tokyo")
        self.assertTrue(res["ok"])
        self.assertIn("FASTER Cable System", res["subsea_cables_traversed"])
        self.assertEqual(res["real_world_measured_rtt_ms"], 110.0)

    def test_calculate_subsea_latency_south_atlantic(self):
        res = calculate_subsea_latency("Madrid", "São Paulo")
        self.assertTrue(res["ok"])
        self.assertIn("EllaLink", res["subsea_cables_traversed"])
        self.assertEqual(res["real_world_measured_rtt_ms"], 112.0)

    def test_calculate_subsea_latency_uncalibrated_pair(self):
        res = calculate_subsea_latency("Tokyo", "Sydney")
        self.assertTrue(res["ok"])
        self.assertGreater(res["geodesic_distance_km"], 7000.0)
        self.assertGreater(res["real_world_measured_rtt_ms"], res["theoretical_rtt_ms"])
        self.assertGreater(res["optical_efficiency_pct"], 0.0)
        self.assertLessEqual(res["optical_efficiency_pct"], 100.0)
        self.assertIn("edfa_repeater_fec_ms", res["breakdown"])


class TestDNSHierarchyAndResolution(unittest.TestCase):
    """Tests DNS Root clusters, TLDs, Authoritative servers, and recursive tracer."""

    def test_thirteen_root_clusters(self):
        letters = [chr(c) for c in range(ord("A"), ord("M") + 1)]
        self.assertEqual(len(letters), 13)
        fqdns, ipv4s, ipv6s = set(), set(), set()
        for letter in letters:
            self.assertIn(letter, ROOT_SERVERS)
            root = ROOT_SERVERS[letter]
            self.assertEqual(root["letter"], letter)
            self.assertEqual(root["fqdn"], f"{letter.lower()}.root-servers.net")
            self.assertTrue(root["ipv4"])
            self.assertTrue(root["ipv6"])
            self.assertTrue(root["operator"])
            self.assertGreater(root["sites_count"], 0)
            self.assertTrue(root["dnssec"])
            self.assertGreater(root["asn"], 0)
            fqdns.add(root["fqdn"])
            ipv4s.add(root["ipv4"])
            ipv6s.add(root["ipv6"])
        self.assertEqual(len(fqdns), 13)
        self.assertEqual(len(ipv4s), 13)
        self.assertEqual(len(ipv6s), 13)

    def test_tld_registry(self):
        for tld in ["uz", "com", "net", "org", "io"]:
            self.assertIn(tld, TLD_REGISTRY)
            info = TLD_REGISTRY[tld]
            self.assertTrue(info["operator"])
            self.assertGreater(len(info["nameservers"]), 0)
            self.assertTrue(info["dnssec_signed"])
            self.assertTrue(info["ds_digest"])

    def test_known_domains(self):
        for dom in ["uztelecom.uz", "gov.uz", "google.com", "cloudflare.com", "github.com", "wikipedia.org"]:
            self.assertIn(dom, KNOWN_DOMAINS)
            info = KNOWN_DOMAINS[dom]
            self.assertIn("A", info["records"])

    def test_trace_dns_uztelecom(self):
        res = trace_dns("uztelecom.uz", "A")
        self.assertTrue(res["ok"])
        self.assertEqual(res["domain"], "uztelecom.uz")
        self.assertEqual(res["qtype"], "A")
        self.assertIn("213.230.96.51", res["answers"])
        self.assertEqual(res["final_ip"], "213.230.96.51")
        self.assertEqual(len(res["steps"]), 3)
        self.assertEqual(res["steps"][0]["level"], "ROOT")
        self.assertEqual(res["steps"][1]["level"], "TLD")
        self.assertEqual(res["steps"][2]["level"], "AUTHORITATIVE")
        self.assertTrue(res["dnssec"]["valid"])
        self.assertEqual(res["dnssec"]["status"], "SECURE")
        self.assertGreater(res["total_latency_ms"], 0)

    def test_trace_dns_custom_synthetic_domain(self):
        res = trace_dns("https://www.unknown-domain-test123.uz/path?q=1", "A")
        self.assertTrue(res["ok"])
        self.assertEqual(res["domain"], "unknown-domain-test123.uz")
        self.assertEqual(len(res["steps"]), 3)
        self.assertTrue(res["final_ip"])
        self.assertTrue(res["dnssec"]["valid"])

    def test_trace_dns_insecure_domain(self):
        res = trace_dns("github.com", "A")
        self.assertTrue(res["ok"])
        self.assertFalse(res["dnssec"]["valid"])
        self.assertEqual(res["dnssec"]["status"], "INSECURE")

    def test_trace_dns_qtypes_and_root_selection(self):
        # .uz uses K-root; .com/.dev use J-root
        uz_soa = trace_dns("uztelecom.uz", "SOA")
        self.assertTrue(uz_soa["ok"])
        self.assertEqual(uz_soa["steps"][0]["server_name"], "k.root-servers.net")
        self.assertEqual(len(uz_soa["answers"]), 1)
        self.assertIn("ns1.uztelecom.uz", uz_soa["answers"][0])

        for qtype in ("AAAA", "MX", "TXT"):
            res = trace_dns("uztelecom.uz", qtype)
            self.assertTrue(res["ok"])
            self.assertTrue(res["answers"])
            self.assertEqual(res["qtype"], qtype)

        # Unknown TLD + URL/port stripping + deterministic synthetic domain output
        d1 = trace_dns("http://www.custom-service.dev:8443/health", "A")
        d2 = trace_dns("custom-service.dev", "A")
        self.assertEqual(d1["domain"], "custom-service.dev")
        self.assertEqual(d1["steps"][0]["server_name"], "j.root-servers.net")
        self.assertEqual(d1["steps"][1]["server_name"], "a.nic.dev")
        self.assertEqual(d1["final_ip"], d2["final_ip"])
        self.assertEqual(d1["dnssec"]["key_tag"], d2["dnssec"]["key_tag"])


class TestGlobalBGPAndRPKI(unittest.TestCase):
    """Tests BGP fabric, Best Path Selection RFC 4271, and RPKI ROA validation."""

    def test_autonomous_systems_registry(self):
        # Check Tier-1 providers
        tier1_asns = [3356, 1299, 174, 2914, 6939]
        for asn in tier1_asns:
            self.assertIn(asn, AUTONOMOUS_SYSTEMS)
            as_info = AUTONOMOUS_SYSTEMS[asn]
            self.assertEqual(as_info["tier"], "Tier-1")
            self.assertGreater(as_info["prefixes_count"], 10000)

        # Check regional and content ASNs
        self.assertIn(2852, AUTONOMOUS_SYSTEMS)   # Uztelecom
        self.assertIn(15169, AUTONOMOUS_SYSTEMS)  # Google
        self.assertIn(13335, AUTONOMOUS_SYSTEMS)  # Cloudflare

    def test_ixps_registry(self):
        for ixp_id in ["DE-CIX", "AMS-IX", "TAS-IX", "LINX", "SGIX"]:
            self.assertIn(ixp_id, IXPS)
            ixp = IXPS[ixp_id]
            self.assertGreater(ixp["connected_networks"], 20)
            self.assertGreater(len(ixp["members"]), 2)

    def test_rpki_valid(self):
        res = validate_rpki(15169, "8.8.8.0/24")
        self.assertEqual(res["status"], "VALID")
        self.assertTrue(res["valid"])
        self.assertIsNotNone(res["roa"])

    def test_rpki_invalid_asn(self):
        # Hijack test: AS99999 announcing Google's 8.8.8.0/24
        res = validate_rpki(99999, "8.8.8.0/24")
        self.assertEqual(res["status"], "INVALID_ASN")
        self.assertFalse(res["valid"])
        self.assertIn("Hijack", res["reason"])

    def test_rpki_not_found(self):
        res = validate_rpki(2852, "192.0.2.0/24")
        self.assertEqual(res["status"], "NOT_FOUND")
        self.assertFalse(res["valid"])

    def test_rpki_subprefix_and_invalid_max_length(self):
        # Covered sub-prefix within ROA max_length (/24 inside 142.250.0.0/16 max /24)
        valid_sub = validate_rpki(15169, "142.250.185.0/24")
        self.assertEqual(valid_sub["status"], "VALID")
        self.assertTrue(valid_sub["valid"])

        # More-specific sub-prefix exceeding max_length (/25 > /24)
        too_long = validate_rpki(15169, "142.250.185.0/25")
        self.assertEqual(too_long["status"], "INVALID_MAX_LENGTH")
        self.assertFalse(too_long["valid"])

        # Sub-prefix announced by unauthorized ASN
        hijack_sub = validate_rpki(99999, "142.250.185.0/24")
        self.assertEqual(hijack_sub["status"], "INVALID_ASN")
        self.assertFalse(hijack_sub["valid"])

    def test_calculate_bgp_path_uztelecom_to_cloudflare(self):
        res = calculate_bgp_path(2852, 13335)
        self.assertTrue(res["ok"])
        self.assertEqual(res["best_path"], [2852, 13335])
        self.assertEqual(res["rpki"]["status"], "VALID")

    def test_calculate_bgp_path_no_tier1_as_loops(self):
        res_arelion = calculate_bgp_path(1299, 16509)
        for cand in res_arelion["candidates"]:
            path = cand["as_path"]
            self.assertEqual(len(path), len(set(path)), f"Duplicate ASN in path: {path}")

        res_same = calculate_bgp_path(3356, 3356)
        self.assertEqual(res_same["best_path"], [3356])

    def test_calculate_bgp_path_uztelecom_to_google(self):
        res = calculate_bgp_path(2852, 15169)
        self.assertTrue(res["ok"])
        # Direct peering at TAS-IX should be the best path: [2852, 15169]
        self.assertEqual(res["best_path"], [2852, 15169])
        self.assertIn("winning_reason", res)
        self.assertGreaterEqual(len(res["candidates"]), 2)
        # Winner must have status SELECTED_BEST_PATH
        winner = [c for c in res["candidates"] if c["status"] == "SELECTED_BEST_PATH"][0]
        self.assertEqual(winner["as_path"], [2852, 15169])
        self.assertEqual(winner["local_pref"], 150)

    def test_calculate_bgp_path_general(self):
        res = calculate_bgp_path(2852, 16509)
        self.assertTrue(res["ok"])
        self.assertTrue(res["best_path"])
        self.assertEqual(res["best_path"][0], 2852)
        self.assertEqual(res["best_path"][-1], 16509)


class TestBGPAnycastEngine(unittest.TestCase):
    """Tests BGP Anycast PoP selection, distance routing, and failover."""

    def test_anycast_pops_count(self):
        self.assertGreaterEqual(len(ANYCAST_POPS), 10)
        for pop_id, pop in ANYCAST_POPS.items():
            self.assertTrue(pop["city"])
            self.assertTrue(pop["country"])
            self.assertGreater(pop["capacity_gbps"], 50)
            self.assertTrue(pop["active"])

    def test_simulate_anycast_from_tashkent(self):
        res = simulate_anycast("Tashkent", "1.1.1.1")
        self.assertTrue(res["ok"])
        self.assertEqual(res["selected_pop"]["id"], "tashkent")
        self.assertLess(res["selected_pop"]["latency_ms"], 5.0)
        self.assertNotEqual(res["failover_pop"]["id"], "tashkent")
        self.assertGreater(res["failover_latency_delta_ms"], 0.0)

    def test_simulate_anycast_from_frankfurt(self):
        res = simulate_anycast("Frankfurt", "1.1.1.1")
        self.assertTrue(res["ok"])
        self.assertEqual(res["selected_pop"]["id"], "frankfurt")


class TestPacketJourneyTimeline(unittest.TestCase):
    """Tests the authoritative 14-Step Timeline 'Life of a Packet'."""

    def test_packet_journey_fourteen_hops(self):
        res = trace_packet_journey("https://uztelecom.uz", "Tashkent")
        self.assertTrue(res["ok"])
        self.assertEqual(res["total_hops"], 14)
        hops = res["hops"]
        self.assertEqual(len(hops), 14)

        expected_step_names = [
            "Browser Socket Initialization",
            "Recursive DNS Query & DNSSEC Validation",
            "ARP Gateway Address Resolution",
            "LAN Switch Ingress & MAC Switching",
            "Home Gateway NAT & Conntrack",
            "Access ISP Aggregation (Uztelecom FTTH)",
            "BGP Core Transit Hop (Tier-1 Lumen AS3356)",
            "Subsea Optical Fiber Crossing",
            "Internet Exchange Point (IXP Peering Fabric)",
            "Datacenter Border Leaf Gateway",
            "Anycast Layer-4 Load Balancer",
            "Reverse Proxy & TLS 1.3 Termination",
            "Origin Web Application Microservice",
            "Response Stream Return & DOM Rendering",
        ]

        for i, step_name in enumerate(expected_step_names):
            self.assertEqual(hops[i]["step"], i + 1)
            self.assertEqual(hops[i]["name"], step_name)
            self.assertTrue(hops[i]["layer"])
            self.assertTrue(hops[i]["protocol"])
            self.assertTrue(hops[i]["description"])
            self.assertTrue(hops[i]["headers"])
            self.assertTrue(hops[i]["security"])
            self.assertGreater(hops[i]["latency_inc_ms"], 0.0)
            if i > 0:
                self.assertGreater(hops[i]["cumulative_ms"], hops[i - 1]["cumulative_ms"])

        self.assertEqual(res["total_rtt_ms"], 138.0)


class TestMiniInternetProject(unittest.TestCase):
    """Tests NetLab Mini-Internet template generation and schema compliance."""

    def test_generate_mini_internet_project(self):
        proj = generate_mini_internet_project()
        self.assertEqual(proj["name"], "mini_internet")
        self.assertEqual(proj["version"], 1)

        # Validate against NetLab model schema
        errors = validate_project(proj)
        self.assertEqual(errors, [], f"Project validation failed with errors: {errors}")

        devs = proj["devices"]
        # Must have at least 10 devices
        self.assertGreaterEqual(len(devs), 10)
        self.assertIn("client", devs)
        self.assertIn("rhome", devs)
        self.assertIn("risp", devs)
        self.assertIn("rlumen", devs)
        self.assertIn("rtelia", devs)
        self.assertIn("sixp", devs)
        self.assertIn("rcloud", devs)
        self.assertIn("dnsroot", devs)
        self.assertIn("dnstld", devs)
        self.assertIn("sorigin", devs)

        # Links check
        links = proj["links"]
        self.assertGreaterEqual(len(links), 10)


class TestServerRESTEndpoints(unittest.TestCase):
    """Tests all /api/internet/* endpoints on FastAPI."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")
        cls.client = TestClient(cls.app)

    def test_endpoint_get_info(self):
        resp = self.client.get("/api/internet/info")
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("root_servers_count"), 13)
        self.assertGreaterEqual(len(data.get("subsea_cables", [])), 5)
        self.assertGreaterEqual(len(data.get("tier1_providers", [])), 4)

    def test_endpoint_post_dns_trace_default(self):
        resp = self.client.post("/api/internet/dns-trace", json={})
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("domain"), "uztelecom.uz")
        self.assertEqual(len(data.get("steps", [])), 3)

    def test_endpoint_post_dns_trace_custom(self):
        resp = self.client.post("/api/internet/dns-trace", json={"domain": "google.com", "qtype": "A"})
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("domain"), "google.com")
        self.assertIn("142.250.185.206", data.get("answers", []))

    def test_endpoint_post_bgp_path(self):
        resp = self.client.post("/api/internet/bgp-path", json={"source_as": 2852, "dest_as": 15169})
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("best_path"), [2852, 15169])
        self.assertIn("rpki", data)

    def test_endpoint_post_subsea_calc(self):
        resp = self.client.post("/api/internet/subsea-calc", json={"city_a": "London", "city_b": "New York"})
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("real_world_measured_rtt_ms"), 65.0)
        self.assertIn("Dunant", data.get("subsea_cables_traversed", []))

    def test_endpoint_post_packet_journey(self):
        resp = self.client.post("/api/internet/packet-journey", json={"url": "https://www.google.com", "client_geo": "Tashkent"})
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("total_hops"), 14)
        self.assertEqual(len(data.get("hops", [])), 14)

    def test_endpoint_post_mini_internet(self):
        resp = self.client.post("/api/internet/mini-internet", json={"start": False})
        self.assertEqual(resp.status_code, 200)
        data = resp.json()
        self.assertTrue(data.get("ok"))
        self.assertEqual(data.get("project", {}).get("name"), "mini_internet")
        # Validate project received from endpoint
        errs = validate_project(data["project"])
        self.assertEqual(errs, [])

    def test_engine_wrapper_methods(self):
        eng = InternetObservatoryEngine()
        self.assertEqual(eng.get_info()["root_servers_count"], 13)
        self.assertTrue(eng.trace_dns("cloudflare.com", "A")["ok"])
        self.assertTrue(eng.calculate_bgp_path(2852, 13335)["ok"])
        self.assertEqual(eng.validate_rpki(13335, "1.1.1.0/24")["status"], "VALID")
        self.assertTrue(eng.calculate_subsea_latency("London", "New York")["ok"])
        self.assertTrue(eng.simulate_anycast("Dubai", "8.8.8.8")["ok"])
        self.assertEqual(eng.trace_packet_journey("https://uztelecom.uz", "Tashkent")["total_hops"], 14)
        self.assertEqual(eng.generate_mini_internet_project()["name"], "mini_internet")
        self.assertIsInstance(internet_observatory, InternetObservatoryEngine)


if __name__ == "__main__":
    unittest.main()
