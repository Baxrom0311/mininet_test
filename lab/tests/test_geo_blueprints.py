"""Unit tests for the authentic network blueprints, execution, and REST endpoints."""

import unittest
from fastapi.testclient import TestClient

from lab.geo.blueprints import (
    BLUEPRINTS,
    get_blueprint,
    get_city_ftth_gpon_blueprint,
    get_global_transcontinental_blueprint,
    get_uzbekistan_backbone_blueprint,
    list_blueprints,
)
from lab.drivers.demo_driver import DemoDriver
from lab.model import validate_project
from lab.server import EventBus, create_app


class TestGeoBlueprints(unittest.TestCase):
    """Verifies that all 3 blueprints strictly adhere to project schema,

    contain authentic device/link attributes, and pass semantic validation.
    """

    def test_list_blueprints(self):
        bps = list_blueprints()
        self.assertEqual(len(bps), 3)
        ids = {b["id"] for b in bps}
        self.assertEqual(ids, {"uzbekistan_backbone", "global_transcontinental", "city_ftth_gpon"})

    def test_uzbekistan_backbone_validation(self):
        bp = get_uzbekistan_backbone_blueprint()
        self.assertEqual(validate_project(bp), [])

        # Devices check
        devs = bp["devices"]
        self.assertIn("uztcore", devs)
        self.assertIn("uztedge", devs)
        self.assertIn("uzix", devs)
        self.assertIn("sarkor", devs)
        self.assertIn("eastel", devs)
        self.assertIn("kaztel", devs)
        self.assertIn("rostel", devs)
        self.assertIn("decix", devs)
        self.assertIn("clitas", devs)
        self.assertIn("srveur", devs)

        # Real link latencies check
        links = bp["links"]
        self.assertEqual(links["l_edge_kaz"]["params"]["delay"], "6ms")     # 12ms RTT
        self.assertEqual(links["l_edge_ros"]["params"]["delay"], "19ms")    # 38ms RTT
        self.assertEqual(links["l_edge_dec"]["params"]["delay"], "23ms")    # 46ms RTT

    def test_global_transcontinental_validation(self):
        bp = get_global_transcontinental_blueprint()
        self.assertEqual(validate_project(bp), [])

        devs = bp["devices"]
        self.assertIn("lumen", devs)
        self.assertIn("arelion", devs)
        self.assertIn("ntt", devs)
        self.assertIn("cogent", devs)
        self.assertIn("dnssrv", devs)

        links = bp["links"]
        self.assertEqual(links["l_tat14"]["params"]["delay"], "32.5ms")     # 65ms RTT
        self.assertEqual(links["l_faster"]["params"]["delay"], "55ms")      # 110ms RTT

    def test_city_ftth_gpon_validation(self):
        bp = get_city_ftth_gpon_blueprint()
        self.assertEqual(validate_project(bp), [])

        devs = bp["devices"]
        self.assertIn("metrocr", devs)
        self.assertIn("bng01", devs)
        self.assertIn("olt01", devs)
        self.assertIn("split1", devs)
        self.assertIn("ont01", devs)
        self.assertIn("ont02", devs)
        self.assertIn("gnodeb", devs)
        self.assertIn("subpc1", devs)
        self.assertIn("iptv01", devs)


class TestGeoBlueprintsExecution(unittest.TestCase):
    """Verifies live network emulation and execution for all 3 blueprints."""

    def setUp(self):
        self.bus = EventBus()
        self.driver = DemoDriver(self.bus)

    def tearDown(self):
        if getattr(self.driver, "running", False):
            self.driver.stop()

    def test_uzbekistan_backbone_execution(self):
        bp = get_uzbekistan_backbone_blueprint()
        status = self.driver.start(bp)
        self.assertTrue(status.get("running"))
        self.assertTrue(self.driver.running)

        # Test ICMP ping from Tashkent client to European server
        res = self.driver.ping("clitas", "srveur")
        self.assertTrue(res["ok"], f"Ping failed: {res}")
        self.assertEqual(res["transmitted"], 3)
        self.assertEqual(res["received"], 3)
        self.assertEqual(res["loss_pct"], 0.0)
        # Hops must route through UZTELECOM Core -> Edge -> DE-CIX Frankfurt -> Server
        self.assertIn("uztcore", res["hops"])
        self.assertIn("decix", res["hops"])
        # Delay should realistically reflect ~49ms RTT
        self.assertGreater(res["rtt_avg_ms"], 40.0)
        self.assertLess(res["rtt_avg_ms"], 65.0)

        self.driver.stop()
        self.assertFalse(self.driver.running)

    def test_global_transcontinental_execution(self):
        bp = get_global_transcontinental_blueprint()
        status = self.driver.start(bp)
        self.assertTrue(status.get("running"))

        # Test ping from USA client to Anycast DNS Server (1.1.1.1)
        res = self.driver.ping("cliusa", "dnssrv")
        self.assertTrue(res["ok"], f"Ping failed: {res}")
        self.assertEqual(res["loss_pct"], 0.0)
        self.assertEqual(res["dst_ip"], "1.1.1.1")
        self.assertIn("lumen", res["hops"])

        self.driver.stop()
        self.assertFalse(self.driver.running)

    def test_city_ftth_gpon_execution(self):
        bp = get_city_ftth_gpon_blueprint()
        status = self.driver.start(bp)
        self.assertTrue(status.get("running"))

        # Test subscriber PC accessing IPTV multicast/unicast server
        res = self.driver.ping("subpc1", "iptv01")
        self.assertTrue(res["ok"], f"Ping failed: {res}")
        self.assertEqual(res["loss_pct"], 0.0)
        # GPON local propagation delay is under 2.5ms RTT
        self.assertLess(res["rtt_avg_ms"], 5.0)
        self.assertIn("bng01", res["hops"])

        self.driver.stop()
        self.assertFalse(self.driver.running)


class TestGeoBlueprintsAPI(unittest.TestCase):
    """Verifies API endpoints for blueprints, Anycast resolution, and cable cut failover."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")

    def test_blueprints_list_and_load(self):
        with TestClient(self.app) as c:
            r = c.get("/api/geo/blueprints")
            self.assertEqual(r.status_code, 200)
            bps = [b["id"] for b in r.json().get("blueprints", [])]
            self.assertIn("uzbekistan_backbone", bps)
            self.assertIn("global_transcontinental", bps)
            self.assertIn("city_ftth_gpon", bps)

            r_load = c.post("/api/geo/blueprints/uzbekistan_backbone/load")
            self.assertEqual(r_load.status_code, 200)
            self.assertTrue(r_load.json()["ok"])

    def test_cable_cut_and_bgp_failover(self):
        with TestClient(self.app) as c:
            # Load global transcontinental
            c.post("/api/geo/blueprints/global_transcontinental/load")

            # Cut TAT-14 transatlantic cable
            r_cut = c.post("/api/geo/cable-cut", json={"link_id": "l_tat14", "cut": True})
            self.assertEqual(r_cut.status_code, 200)
            data = r_cut.json()
            self.assertTrue(data["cut"])
            self.assertEqual(data["status"], "FAILOVER_ACTIVE")
            self.assertEqual(data["previous_rtt_ms"], 65.0)
            self.assertEqual(data["new_rtt_ms"], 175.0)
            self.assertEqual(data["rtt_delta_ms"], 110.0)
            self.assertTrue(any("FASTER" in hop or "ntt" in hop for hop in data["rerouted_path"]))

            # Repair cable
            r_rep = c.post("/api/geo/cable-cut", json={"link_id": "l_tat14", "cut": False})
            self.assertEqual(r_rep.status_code, 200)
            self.assertFalse(r_rep.json()["cut"])
            self.assertEqual(r_rep.json()["status"], "CONVERGED_NORMAL")

    def test_anycast_resolution_endpoints(self):
        with TestClient(self.app) as c:
            # Query Anycast DNS resolution
            r_any = c.post("/api/geo/anycast/query", json={"client": "tashkent", "service": "1.1.1.1"})
            self.assertEqual(r_any.status_code, 200)
            data = r_any.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["selected_node"], "tashkent")
            self.assertLess(data["rtt_ms"], 5.0)


if __name__ == "__main__":
    unittest.main()
