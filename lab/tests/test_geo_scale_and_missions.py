"""Unit tests for Massive Scale City & Continental Internet Engine and ISP Missions."""

import unittest
from fastapi.testclient import TestClient

from lab.geo.city_topologies import build_tashkent_metro_topology
from lab.geo.continental_topologies import build_continental_topology
from lab.geo.scale_engine import ScaleEngine, scale_engine
from lab.geo.isp_missions import (
    list_isp_missions,
    get_isp_mission,
    start_isp_mission,
    verify_isp_mission,
    inject_live_attack,
)
from lab.model import validate_project
from lab.server import create_app


class TestCityTopologies(unittest.TestCase):
    """Verifies Tashkent City Metropolitan & National Network (64 nodes)."""

    def setUp(self):
        self.bp = build_tashkent_metro_topology()

    def test_node_and_link_counts(self):
        devs = self.bp["devices"]
        links = self.bp["links"]
        self.assertEqual(len(devs), 64, f"Expected 64 nodes, got {len(devs)}")
        self.assertGreaterEqual(len(links), 70, f"Expected >= 70 links, got {len(links)}")

    def test_semantic_validation_zero_errors(self):
        errs = validate_project(self.bp)
        self.assertEqual(errs, [], f"Project validation failed with errors: {errs}")

    def test_core_p_routers_present(self):
        devs = self.bp["devices"]
        core_names = ["coreyun", "corechi", "coremir", "coreyak", "coresha", "coreolm", "coremrb", "coreser"]
        for c in core_names:
            self.assertIn(c, devs, f"Missing core router {c}")
            self.assertEqual(devs[c]["role"], "core_p_router")
            self.assertEqual(devs[c]["config"]["bgp"]["asn"], 28513)

    def test_bng_edge_routers_present(self):
        devs = self.bp["devices"]
        bng_names = ["bngyun", "bngchi", "bngmir", "bngyak", "bngsha", "bngolm", "bngmrb", "bngser"]
        for b in bng_names:
            self.assertIn(b, devs, f"Missing BNG router {b}")
            self.assertEqual(devs[b]["role"], "bng_edge_router")

    def test_tashkent_ix_and_isps(self):
        devs = self.bp["devices"]
        self.assertIn("uzix", devs)
        isp_asns = {
            "uztisp": 28513,
            "sarkor": 28910,
            "beeline": 28490,
            "eastel": 34770,
            "turon": 43197,
            "comnet": 42610,
            "tpsisp": 21034,
            "uzinfoc": 44030,
        }
        for isp, asn in isp_asns.items():
            self.assertIn(isp, devs, f"Missing ISP router {isp}")
            self.assertEqual(devs[isp]["config"]["bgp"]["asn"], asn)

    def test_border_gateways(self):
        devs = self.bp["devices"]
        for bg in ("bgwsar", "bgwter", "bgwkhu", "bgwdas"):
            self.assertIn(bg, devs)
            self.assertEqual(devs[bg]["role"], "border_gateway")

    def test_access_olts_and_customers(self):
        devs = self.bp["devices"]
        olts = [d for d in devs.values() if d.get("role") == "access_olt_gpon"]
        self.assertEqual(len(olts), 16, f"Expected 16 OLTs, found {len(olts)}")
        customers = [d for d in devs.values() if str(d.get("role", "")).startswith("customer_")]
        self.assertEqual(len(customers), 19, f"Expected 19 customer pools, found {len(customers)}")


class TestContinentalTopologies(unittest.TestCase):
    """Verifies Eurasia & Global Tier-1 Backbone (128 nodes)."""

    def setUp(self):
        self.bp = build_continental_topology()

    def test_node_and_link_counts(self):
        devs = self.bp["devices"]
        links = self.bp["links"]
        self.assertEqual(len(devs), 128, f"Expected 128 nodes, got {len(devs)}")
        self.assertGreaterEqual(len(links), 130, f"Expected >= 130 links, got {len(links)}")

    def test_semantic_validation_zero_errors(self):
        errs = validate_project(self.bp)
        self.assertEqual(errs, [], f"Project validation failed with errors: {errs}")

    def test_32_global_hubs_present(self):
        devs = self.bp["devices"]
        hubs = [
            "hubtas", "hubalm", "hubast", "hubbis", "hubdus", "hubmos", "hubspb", "hubfra",
            "hubams", "hublon", "hubpar", "hubsto", "hubwar", "hubmil", "hubmad", "hubnyc",
            "hubash", "hubchi", "hubdal", "hubsfo", "hublax", "hubsea", "hubtyo", "hubsel",
            "hubbjs", "hubsha", "hubhkg", "hubsin", "hubbom", "hubdxb", "hubsyd", "hubsao",
        ]
        self.assertEqual(len(hubs), 32)
        for h in hubs:
            self.assertIn(h, devs, f"Missing hub core {h}")

    def test_tier1_providers_present(self):
        devs = self.bp["devices"]
        tier1_pops = [d for d in devs.values() if d.get("role") == "tier1_transit_pop"]
        self.assertEqual(len(tier1_pops), 40, f"Expected 40 Tier-1 POPs, got {len(tier1_pops)}")
        asns = {d["config"]["bgp"]["asn"] for d in tier1_pops}
        # 10 providers: Lumen 3356, Arelion 1299, NTT 2914, Cogent 174, Tata 6453, HE 6939, CT 4134, Rostel 12389, Kaztel 9198, Uztelecom 28513
        expected_asns = {3356, 1299, 2914, 174, 6453, 6939, 4134, 12389, 9198, 28513}
        self.assertEqual(asns, expected_asns)

    def test_submarine_systems_and_cls(self):
        devs = self.bp["devices"]
        links = self.bp["links"]
        cls_nodes = [d for d in devs.values() if d.get("role") == "optical_cls_gateway"]
        self.assertEqual(len(cls_nodes), 16)

        # Check subsea and terrestrial cables
        system_labels = [l["params"].get("label", "") for l in links.values()]
        self.assertTrue(any("TAT-14" in lbl for lbl in system_labels))
        self.assertTrue(any("MAREA" in lbl for lbl in system_labels))
        self.assertTrue(any("FASTER" in lbl for lbl in system_labels))
        self.assertTrue(any("Southern Cross" in lbl for lbl in system_labels))
        self.assertTrue(any("SEA-ME-WE-5" in lbl for lbl in system_labels))
        self.assertTrue(any("Silk Road" in lbl for lbl in system_labels))
        self.assertTrue(any("Trans-Siberian" in lbl for lbl in system_labels))


class TestScaleEngine(unittest.TestCase):
    """Verifies ScaleEngine performance, flow matrix, congestion, and CLI."""

    def setUp(self):
        self.engine = ScaleEngine()
        self.engine.load_topology(build_tashkent_metro_topology())

    def test_load_and_telemetry(self):
        self.assertEqual(len(self.engine.nodes), 64)
        self.assertEqual(len(self.engine.links), 74)
        tel = self.engine.get_telemetry()
        self.assertEqual(tel["summary"]["total_nodes"], 64)
        self.assertEqual(tel["summary"]["total_traffic_gbps"], 0.0)

    def test_flow_propagation_and_congestion(self):
        # Normal flow (5 Gbps on 100G link)
        flow1 = self.engine.add_flow("coreyun", "coremrb", rate_gbps=5.0)
        self.assertFalse(flow1.dropped)
        self.assertGreater(len(flow1.path), 1)

        # Heavy flow exceeding capacity (150 Gbps)
        flow_heavy = self.engine.add_flow("coreyun", "coremir", rate_gbps=150.0)
        tel = self.engine.get_telemetry()
        self.assertGreater(tel["summary"]["total_drops_gbps"], 0.0)
        self.assertEqual(tel["summary"]["network_health"], "DEGRADED")

    def test_selective_deep_inspection_cli(self):
        cli = self.engine.attach_cli("coreyun")
        # Show commands
        bgp_sum = cli.execute("show ip bgp summary")
        self.assertIn("BGP router identifier", bgp_sum)

        ip_route = cli.execute("show ip route")
        self.assertIn("directly connected", ip_route)

        ping_out = cli.execute("ping coremir")
        self.assertIn("0% packet loss", ping_out)

        # Config commands
        cli.execute("conf t")
        cli.execute("route-map TEST-MAP permit 10")
        cli.execute("set local-preference 250")
        cli.execute("exit")
        run_cfg = cli.execute("show running-config")
        self.assertIn("route-map TEST-MAP permit 10", run_cfg)
        self.assertIn("set local-preference 250", run_cfg)


class TestISPMissions(unittest.TestCase):
    """Verifies all 5 ISP training missions."""

    def setUp(self):
        self.engine = ScaleEngine()

    def test_list_missions(self):
        missions = list_isp_missions()
        self.assertEqual(len(missions), 5)
        m_ids = {m["id"] for m in missions}
        expected_ids = {
            "bgp_traffic_eng",
            "red_sea_disaster",
            "bgp_route_hijack",
            "ddos_rtbh_flowspec",
            "city_gpon_multicast",
        }
        self.assertEqual(m_ids, expected_ids)

    def test_mission1_bgp_traffic_eng_solve(self):
        start_res = start_isp_mission("bgp_traffic_eng", self.engine)
        self.assertTrue(start_res["ok"])
        init_v = verify_isp_mission("bgp_traffic_eng", self.engine)
        self.assertFalse(init_v["passed"])

        # Solve
        cli = self.engine.attach_cli("uztisp")
        cli.execute("conf t")
        cli.execute("route-map UZIX-IN permit 10")
        cli.execute("set local-preference 200")
        cli.execute("exit")
        cli.execute("route-map TRANSIT-OUT permit 10")
        cli.execute("set as-path prepend 28513 28513")
        cli.execute("exit")

        solved_v = verify_isp_mission("bgp_traffic_eng", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)

    def test_mission2_red_sea_disaster(self):
        start_res = start_isp_mission("red_sea_disaster", self.engine)
        self.assertTrue(start_res["ok"])
        v = verify_isp_mission("red_sea_disaster", self.engine)
        self.assertTrue(v["passed"])
        self.assertEqual(v["score"], 100)

    def test_mission3_route_hijacking_solve(self):
        start_res = start_isp_mission("bgp_route_hijack", self.engine)
        self.assertTrue(start_res["ok"])
        init_v = verify_isp_mission("bgp_route_hijack", self.engine)
        self.assertFalse(init_v["passed"])

        # Solve: enable RPKI
        cli = self.engine.attach_cli("entbiz")
        cli.execute("conf t")
        cli.execute("rpki enable")
        cli.execute("exit")

        solved_v = verify_isp_mission("bgp_route_hijack", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)

    def test_mission4_ddos_mitigation_solve(self):
        start_res = start_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertTrue(start_res["ok"])
        init_v = verify_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertFalse(init_v["passed"])

        # Solve: apply Flowspec on border gateway
        cli = self.engine.attach_cli("bgwsar")
        cli.execute("conf t")
        cli.execute("flowspec drop udp dest 195.158.5.50 port 53")
        cli.execute("exit")

        solved_v = verify_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)

    def test_mission5_city_gpon_multicast_solve(self):
        start_res = start_isp_mission("city_gpon_multicast", self.engine)
        self.assertTrue(start_res["ok"])
        init_v = verify_isp_mission("city_gpon_multicast", self.engine)
        self.assertFalse(init_v["passed"])

        # Solve: IGMP Snooping on OLT and PIM-SM on BNG
        cli_olt = self.engine.attach_cli("oltyun1")
        cli_olt.execute("conf t")
        cli_olt.execute("ip igmp snooping")
        cli_olt.execute("exit")

        cli_bng = self.engine.attach_cli("bngyun")
        cli_bng.execute("conf t")
        cli_bng.execute("ip pim rp-address 10.0.1.1")
        cli_bng.execute("gpon dba-profile IPTV cir 50 pir 100")
        cli_bng.execute("exit")

        solved_v = verify_isp_mission("city_gpon_multicast", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)


class TestGeoScaleAPI(unittest.TestCase):
    """Verifies REST API endpoints in server.py."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")

    def test_api_scale_topologies_and_load(self):
        with TestClient(self.app) as c:
            # 1. Topologies list
            r = c.get("/api/geo/scale/topologies")
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["count"], 2)

            # 2. Load city topology
            r = c.post("/api/geo/scale/load", json={"topology": "tashkent_metro_64"})
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["nodes"], 64)

            # 3. Telemetry
            r = c.get("/api/geo/scale/telemetry")
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["summary"]["total_nodes"], 64)

            # 4. CLI inspection
            r = c.post("/api/geo/scale/cli", json={"node": "coreyun", "command": "show ip bgp summary"})
            self.assertEqual(r.status_code, 200)
            self.assertIn("BGP router identifier", r.json()["output"])

            # 5. Load continental topology
            r = c.post("/api/geo/scale/load", json={"topology": "eurasia_global_128"})
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["nodes"], 128)

    def test_api_missions_and_attacks(self):
        with TestClient(self.app) as c:
            # 1. Missions list
            r = c.get("/api/geo/missions")
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["count"], 5)

            # 2. Mission start
            r = c.post("/api/geo/missions/bgp_traffic_eng/start")
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["status"], "ACTIVE")

            # 3. Mission verify
            r = c.post("/api/geo/missions/bgp_traffic_eng/verify")
            self.assertEqual(r.status_code, 200)
            self.assertIn("score", r.json())

            # 4. Attack injection (DDoS)
            r = c.post("/api/geo/attack/inject", json={"type": "ddos", "target": "195.158.5.50", "rate_gbps": 50})
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["attack_type"], "VOLUMETRIC_DDOS")

            # 5. Attack injection (BGP Route Hijack)
            r = c.post("/api/geo/attack/inject", json={"type": "hijack", "target": "195.158.5.0/24"})
            self.assertEqual(r.status_code, 200)
            self.assertEqual(r.json()["attack_type"], "BGP_ROUTE_HIJACK")


if __name__ == "__main__":
    unittest.main()
