"""Unit tests for NetLab 5 ISP Practical Missions and Threat Injectors."""

import unittest
from fastapi.testclient import TestClient

from lab.geo.scale_engine import ScaleEngine
from lab.isp_missions import (
    ALL_MISSIONS,
    BaseMission,
    Mission1TrafficEngineering,
    Mission2RedSeaDisaster,
    Mission3RouteHijacking,
    Mission4DDoSMitigation,
    Mission5GPONMulticast,
    get_isp_mission,
    inject_live_attack,
    inject_ddos,
    inject_hijack,
    cut_cable,
    restore_cable,
    reset_attacks,
    list_isp_missions,
    start_isp_mission,
    verify_isp_mission,
)
from lab.server import create_app


class TestISPMissionsLogic(unittest.TestCase):
    """Verifies mission metadata, lifecycle, student configuration, and grading for all 5 missions."""

    def setUp(self):
        self.engine = ScaleEngine()

    def test_mission_metadata_and_registry(self):
        missions = list_isp_missions()
        self.assertEqual(len(missions), 5)

        expected_ids = [
            "bgp_traffic_eng",
            "red_sea_disaster",
            "bgp_route_hijack",
            "ddos_rtbh_flowspec",
            "city_gpon_multicast",
        ]
        registered_ids = [m["id"] for m in missions]
        self.assertEqual(registered_ids, expected_ids)

        for m_id in expected_ids:
            m_obj = get_isp_mission(m_id)
            self.assertIsNotNone(m_obj)
            self.assertIsInstance(m_obj, BaseMission)
            self.assertTrue(m_obj.title)
            self.assertTrue(m_obj.description)
            self.assertGreaterEqual(len(m_obj.objectives), 3)
            self.assertGreaterEqual(len(m_obj.hints), 2)

    def test_mission1_bgp_traffic_engineering(self):
        # 1. Start mission
        start_res = start_isp_mission("bgp_traffic_eng", self.engine)
        self.assertTrue(start_res["ok"])
        self.assertEqual(start_res["mission_id"], "bgp_traffic_eng")
        self.assertEqual(start_res["status"], "ACTIVE")

        # 2. Initial verification must fail (student hasn't applied routing policy)
        init_v = verify_isp_mission("bgp_traffic_eng", self.engine)
        self.assertFalse(init_v["passed"])
        self.assertLess(init_v["score"], 70)

        # 3. Student solves mission: configure local-pref 200 on UzIX and prepending on transit
        cli = self.engine.attach_cli("uztisp")
        cli.execute("conf t")
        cli.execute("route-map UZIX-IN permit 10")
        cli.execute("set local-preference 200")
        cli.execute("exit")
        cli.execute("route-map TRANSIT-OUT permit 10")
        cli.execute("set as-path prepend 28513 28513")
        cli.execute("exit")

        # 4. Solved verification must pass with 100% score
        solved_v = verify_isp_mission("bgp_traffic_eng", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)
        self.assertEqual(len(solved_v["checks"]), 3)
        self.assertTrue(all(c["passed"] for c in solved_v["checks"]))
        self.assertIn("traffic engineering", solved_v["feedback"].lower())

    def test_mission2_red_sea_disaster_rerouting(self):
        # 1. Start mission: SEA-ME-WE-5 and AAE-1 are severed
        start_res = start_isp_mission("red_sea_disaster", self.engine)
        self.assertTrue(start_res["ok"])
        self.assertEqual(start_res["status"], "ACTIVE")
        self.assertIn("disaster", start_res["message"].lower())

        # 2. Resilient Eurasian terrestrial corridors maintain end-to-end traffic
        v = verify_isp_mission("red_sea_disaster", self.engine)
        self.assertTrue(v["passed"])
        self.assertEqual(v["score"], 100)
        self.assertEqual(len(v["checks"]), 3)
        self.assertTrue(all(c["passed"] for c in v["checks"]))

    def test_mission3_bgp_route_hijack_and_rpki_rov(self):
        # 1. Start mission: rogue AS64999 injects hijacked prefix
        start_res = start_isp_mission("bgp_route_hijack", self.engine)
        self.assertTrue(start_res["ok"])
        self.assertEqual(start_res["status"], "ACTIVE")

        # 2. Initial verification must fail (traffic diverted to rogue origin)
        init_v = verify_isp_mission("bgp_route_hijack", self.engine)
        self.assertFalse(init_v["passed"])
        self.assertLess(init_v["score"], 70)

        # 3. Student configures RPKI ROV on enterprise border router
        cli = self.engine.attach_cli("entbiz")
        cli.execute("conf t")
        cli.execute("rpki enable")
        cli.execute("exit")

        # 4. Verification passes with 100% score (rogue route invalidated and dropped)
        solved_v = verify_isp_mission("bgp_route_hijack", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)
        self.assertEqual(len(solved_v["checks"]), 2)
        self.assertTrue(all(c["passed"] for c in solved_v["checks"]))

    def test_mission4_ddos_mitigation_flowspec_and_rtbh(self):
        # 1. Start mission: 100 Gbps flood attacks banking portal
        start_res = start_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertTrue(start_res["ok"])
        self.assertEqual(start_res["status"], "ACTIVE")

        # 2. Initial verification fails due to massive packet drops
        init_v = verify_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertFalse(init_v["passed"])
        self.assertLess(init_v["score"], 70)

        # 3. Solution Option A: Student applies BGP Flowspec rule on border gateway
        cli = self.engine.attach_cli("bgwsar")
        cli.execute("conf t")
        cli.execute("flowspec drop udp dest 195.158.5.50 port 53")
        cli.execute("exit")

        solved_v = verify_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)
        self.assertEqual(len(solved_v["checks"]), 3)
        self.assertTrue(all(c["passed"] for c in solved_v["checks"]))

    def test_mission4_ddos_mitigation_via_rtbh_blackhole(self):
        # Reset and restart mission for Option B (RTBH Community 65535:666)
        start_isp_mission("ddos_rtbh_flowspec", self.engine)

        cli = self.engine.attach_cli("bgwsar")
        cli.execute("conf t")
        cli.execute("network 195.158.5.50/32 community 65535:666")
        cli.execute("exit")

        solved_v = verify_isp_mission("ddos_rtbh_flowspec", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)

    def test_mission5_city_gpon_multicast_iptv(self):
        # 1. Start mission: Unicast IPTV streams overload 10G links
        start_res = start_isp_mission("city_gpon_multicast", self.engine)
        self.assertTrue(start_res["ok"])
        self.assertEqual(start_res["status"], "ACTIVE")

        # 2. Initial verification fails
        init_v = verify_isp_mission("city_gpon_multicast", self.engine)
        self.assertFalse(init_v["passed"])
        self.assertLess(init_v["score"], 70)

        # 3. Student enables IGMP Snooping on OLT and PIM RP + DBA on BNG
        cli_olt = self.engine.attach_cli("oltyun1")
        cli_olt.execute("conf t")
        cli_olt.execute("ip igmp snooping")
        cli_olt.execute("exit")

        cli_bng = self.engine.attach_cli("bngyun")
        cli_bng.execute("conf t")
        cli_bng.execute("ip pim rp-address 10.0.1.1")
        cli_bng.execute("gpon dba-profile IPTV cir 50 pir 100")
        cli_bng.execute("exit")

        # 4. Solved verification passes with 100% score
        solved_v = verify_isp_mission("city_gpon_multicast", self.engine)
        self.assertTrue(solved_v["passed"])
        self.assertEqual(solved_v["score"], 100)
        self.assertEqual(len(solved_v["checks"]), 3)
        self.assertTrue(all(c["passed"] for c in solved_v["checks"]))

    def test_unknown_mission_errors(self):
        with self.assertRaises(ValueError):
            start_isp_mission("nonexistent_mission_id", self.engine)

        with self.assertRaises(ValueError):
            verify_isp_mission("nonexistent_mission_id", self.engine)

    def test_multilingual_metadata_and_remediation_details(self):
        missions = list_isp_missions()
        for m in missions:
            # Bilingual fields
            self.assertIn("title_uz", m)
            self.assertTrue(m["title_uz"])
            self.assertIn("description_uz", m)
            self.assertTrue(m["description_uz"])
            self.assertIn("objectives_uz", m)
            self.assertGreaterEqual(len(m["objectives_uz"]), 3)
            self.assertIn("steps", m)
            self.assertGreaterEqual(len(m["steps"]), 3)
            self.assertIn("steps_uz", m)
            self.assertGreaterEqual(len(m["steps_uz"]), 3)
            self.assertIn("cli_hints", m)

        # Verification result bilingual details
        start_isp_mission("bgp_traffic_eng", self.engine)
        v = verify_isp_mission("bgp_traffic_eng", self.engine)
        self.assertIn("feedback_uz", v)
        self.assertIn("feedback_en", v)
        self.assertIn("summary", v)
        self.assertEqual(v["summary"]["total_points"], 100)
        for c in v["checks"]:
            self.assertIn("name_uz", c)
            self.assertIn("details_uz", c)
            self.assertIn("remediation", c)
            self.assertIn("remediation_uz", c)



class TestThreatInjectors(unittest.TestCase):
    """Verifies live volumetric DDoS and BGP Route Hijack attack injectors."""

    def setUp(self):
        self.engine = ScaleEngine()
        from lab.geo.city_topologies import build_tashkent_metro_topology
        self.engine.load_topology(build_tashkent_metro_topology())

    def test_ddos_injection(self):
        res = inject_live_attack("ddos", target="195.158.5.50", rate_gbps=80.0, engine=self.engine)
        self.assertTrue(res["ok"])
        self.assertEqual(res["attack_type"], "VOLUMETRIC_DDOS")
        self.assertEqual(res["rate_gbps"], 80.0)
        self.assertIn("congested", res["impact"].lower())

        # Verify attack flow is present in engine
        flow_id = res["flow_id"]
        self.assertIn(flow_id, self.engine.flows)
        attack_flow = self.engine.flows[flow_id]
        self.assertTrue(attack_flow.is_attack)
        self.assertEqual(attack_flow.rate_gbps, 80.0)

    def test_bgp_route_hijack_injection(self):
        res = inject_live_attack("hijack", target="195.158.5.0/24", engine=self.engine)
        self.assertTrue(res["ok"])
        self.assertEqual(res["attack_type"], "BGP_ROUTE_HIJACK")
        self.assertEqual(res["rogue_as"], 64999)
        self.assertIn("195.158.5.0/24", res["impact"])

        # Verify hijacked route is recorded
        self.assertIn("195.158.5.0/24", self.engine.routes)
        r = self.engine.routes["195.158.5.0/24"]
        self.assertEqual(r["origin_as"], 64999)
        self.assertFalse(r["rpki_valid"])

    def test_invalid_attack_type(self):
        with self.assertRaises(ValueError):
            inject_live_attack("quantum_teleport_exploit", engine=self.engine)

    def test_direct_threat_helpers(self):
        # 1. inject_ddos
        ddos_res = inject_ddos(target="195.158.5.50", rate_gbps=90.0, engine=self.engine)
        self.assertTrue(ddos_res["ok"])
        self.assertEqual(ddos_res["attack_type"], "VOLUMETRIC_DDOS")
        self.assertEqual(ddos_res["rate_gbps"], 90.0)

        # 2. inject_hijack
        hijack_res = inject_hijack(target="195.158.5.0/24", rogue_as=64999, engine=self.engine)
        self.assertTrue(hijack_res["ok"])
        self.assertEqual(hijack_res["attack_type"], "BGP_ROUTE_HIJACK")
        self.assertEqual(hijack_res["rogue_as"], 64999)

        # 3. reset_attacks
        reset_res = reset_attacks(engine=self.engine)
        self.assertTrue(reset_res["ok"])
        self.assertNotIn("195.158.5.0/24", self.engine.routes)

        # 4. cut_cable and restore_cable on continental topology
        from lab.geo.continental_topologies import build_continental_topology
        self.engine.load_topology(build_continental_topology())
        cut_res = cut_cable("smw5", engine=self.engine)
        self.assertTrue(cut_res["ok"])
        self.assertEqual(cut_res["status"], "SEVERED")

        restore_res = restore_cable("smw5", engine=self.engine)
        self.assertTrue(restore_res["ok"])
        self.assertEqual(restore_res["status"], "RESTORED")



class TestISPMissionsRestApi(unittest.TestCase):
    """Verifies REST API endpoints in server.py under /api/geo/missions/ and /api/geo/attack/."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")

    def test_api_missions_list(self):
        with TestClient(self.app) as client:
            resp = client.get("/api/geo/missions")
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["count"], 5)
            ids = [m["id"] for m in data["missions"]]
            self.assertIn("bgp_traffic_eng", ids)
            self.assertIn("red_sea_disaster", ids)
            self.assertIn("bgp_route_hijack", ids)
            self.assertIn("ddos_rtbh_flowspec", ids)
            self.assertIn("city_gpon_multicast", ids)

    def test_api_mission_start_and_verify(self):
        with TestClient(self.app) as client:
            # 1. Start Mission 1
            r_start = client.post("/api/geo/missions/bgp_traffic_eng/start")
            self.assertEqual(r_start.status_code, 200)
            d_start = r_start.json()
            self.assertTrue(d_start["ok"])
            self.assertEqual(d_start["status"], "ACTIVE")

            # 2. Verify Mission 1
            r_verify = client.post("/api/geo/missions/bgp_traffic_eng/verify")
            self.assertEqual(r_verify.status_code, 200)
            d_verify = r_verify.json()
            self.assertEqual(d_verify["mission_id"], "bgp_traffic_eng")
            self.assertIn("score", d_verify)
            self.assertIn("passed", d_verify)
            self.assertIn("checks", d_verify)

            # 3. 404 for nonexistent mission
            r_404_start = client.post("/api/geo/missions/fake_mission/start")
            self.assertEqual(r_404_start.status_code, 404)

            r_404_verify = client.post("/api/geo/missions/fake_mission/verify")
            self.assertEqual(r_404_verify.status_code, 404)

    def test_api_attack_injection(self):
        with TestClient(self.app) as client:
            # Ensure topology loaded
            client.post("/api/geo/scale/load", json={"topology": "tashkent_metro_64"})

            # 1. Inject DDoS
            r_ddos = client.post(
                "/api/geo/attack/inject",
                json={"type": "ddos", "target": "195.158.5.50", "rate_gbps": 75.0},
            )
            self.assertEqual(r_ddos.status_code, 200)
            d_ddos = r_ddos.json()
            self.assertTrue(d_ddos["ok"])
            self.assertEqual(d_ddos["attack_type"], "VOLUMETRIC_DDOS")
            self.assertEqual(d_ddos["rate_gbps"], 75.0)

            # 2. Inject Route Hijack
            r_hijack = client.post(
                "/api/geo/attack/inject",
                json={"type": "hijack", "target": "195.158.5.0/24"},
            )
            self.assertEqual(r_hijack.status_code, 200)
            d_hijack = r_hijack.json()
            self.assertTrue(d_hijack["ok"])
            self.assertEqual(d_hijack["attack_type"], "BGP_ROUTE_HIJACK")
            self.assertEqual(d_hijack["rogue_as"], 64999)

            # 3. Invalid attack type error
            r_err = client.post(
                "/api/geo/attack/inject",
                json={"type": "unsupported_attack"},
            )
            self.assertEqual(r_err.status_code, 400)

            # 4. Attack reset endpoint
            r_reset = client.post("/api/geo/attack/reset")
            self.assertEqual(r_reset.status_code, 200)
            self.assertTrue(r_reset.json()["ok"])



if __name__ == "__main__":
    unittest.main()
