"""Unit tests for optical fiber physics, Haversine distance, unit conversions, and BGP Anycast routing."""

import math
import unittest
from fastapi.testclient import TestClient

from lab.geo.physics import (
    DELAY_PER_KM_MS,
    DELAY_PER_KM_US,
    EARTH_RADIUS_KM,
    FIBER_REFRACTIVE_INDEX_N,
    ROUTING_FACTOR_SUBMARINE,
    ROUTING_FACTOR_TERRESTRIAL,
    SPEED_OF_LIGHT_FIBER_KM_S,
    SPEED_OF_LIGHT_VACUUM_KM_S,
    assign_geo_link_params,
    calculate_fiber_distance_and_delay,
    haversine_distance,
)
from lab.geo.anycast import (
    AnycastEngine,
)
from lab.server import create_app


class TestGeoPhysicsCalculations(unittest.TestCase):
    """Verifies physical constants, propagation delay, unit conversions, and geodesic distance math."""

    def test_refractive_index_and_speed_of_light(self):
        # Silica core n ≈ 1.4682 (ITU-T G.652 standard)
        self.assertAlmostEqual(FIBER_REFRACTIVE_INDEX_N, 1.4682, places=3)
        # v = c / 1.4682 ≈ 204,190.48 km/s
        expected_v = SPEED_OF_LIGHT_VACUUM_KM_S / FIBER_REFRACTIVE_INDEX_N
        self.assertAlmostEqual(SPEED_OF_LIGHT_FIBER_KM_S, expected_v, places=1)
        self.assertAlmostEqual(SPEED_OF_LIGHT_FIBER_KM_S, 204190.48, delta=10.0)

        # Delay per km: ~4.897 µs/km, 0.004897 ms/km
        expected_delay_us = (1.0 / SPEED_OF_LIGHT_FIBER_KM_S) * 1e6
        self.assertAlmostEqual(DELAY_PER_KM_US, expected_delay_us, places=2)
        self.assertAlmostEqual(DELAY_PER_KM_MS, expected_delay_us / 1000.0, places=5)

    def test_unit_conversions(self):
        # Vacuum speed of light km/s to m/s
        c_m_s = SPEED_OF_LIGHT_VACUUM_KM_S * 1000.0
        self.assertAlmostEqual(c_m_s, 299792458.0, places=0)

        # Microseconds to milliseconds: 1 ms = 1000 us
        self.assertAlmostEqual(DELAY_PER_KM_MS * 1000.0, DELAY_PER_KM_US, places=4)

        # Kilometers to statute miles (1 km ≈ 0.62137119 miles)
        test_km = 1000.0
        test_miles = test_km * 0.62137119
        self.assertAlmostEqual(test_miles, 621.37, delta=0.1)

        # Kilometers to nautical miles (1 nmi = 1.852 km)
        test_nmi = test_km / 1.852
        self.assertAlmostEqual(test_nmi, 539.96, delta=0.1)

        # Propagation time unit conversions for 100 km fiber link
        fiber_km = 100.0
        one_way_us = fiber_km * DELAY_PER_KM_US
        one_way_ms = fiber_km * DELAY_PER_KM_MS
        one_way_s = one_way_ms / 1000.0
        self.assertAlmostEqual(one_way_us, 489.7, delta=1.0)
        self.assertAlmostEqual(one_way_ms, 0.4897, delta=0.01)
        self.assertAlmostEqual(one_way_s, 0.0004897, delta=0.00001)

        # Round Trip Time (RTT) is exactly 2x one-way propagation
        rtt_ms = one_way_ms * 2.0
        self.assertAlmostEqual(rtt_ms, 0.9794, delta=0.02)

    def test_routing_inflation_factors(self):
        self.assertEqual(ROUTING_FACTOR_TERRESTRIAL, 1.28)
        self.assertEqual(ROUTING_FACTOR_SUBMARINE, 1.35)

    def test_haversine_formula(self):
        # 1. Zero distance (same coordinate)
        self.assertEqual(haversine_distance(41.2995, 69.2401, 41.2995, 69.2401), 0.0)

        # 2. Antipodal points (exact opposite sides of Earth: distance ≈ pi * R ≈ 20,015 km)
        antipodal_dist = haversine_distance(0.0, 0.0, 0.0, 180.0)
        expected_half_circumference = math.pi * EARTH_RADIUS_KM
        self.assertAlmostEqual(antipodal_dist, expected_half_circumference, delta=1.0)

        # 3. Tashkent to Samarkand: ~268 km great-circle
        d_tas_sam = haversine_distance(41.2995, 69.2401, 39.6542, 66.9597)
        self.assertGreater(d_tas_sam, 250.0)
        self.assertLess(d_tas_sam, 290.0)

        # 4. Tashkent to Frankfurt: ~4680 km great-circle
        d_gc = haversine_distance(41.2995, 69.2401, 50.1109, 8.6821)
        self.assertGreater(d_gc, 4600.0)
        self.assertLess(d_gc, 4750.0)

        # 5. London to New York: ~5570 km great-circle
        d_lon_nyc = haversine_distance(51.5074, -0.1278, 40.7128, -74.0060)
        self.assertGreater(d_lon_nyc, 5500.0)
        self.assertLess(d_lon_nyc, 5650.0)

    def test_calibrated_city_delays(self):
        # Tashkent <-> Almaty: 12ms RTT (6ms one-way)
        ala = calculate_fiber_distance_and_delay("tashkent", "almaty")
        self.assertEqual(ala["rtt_ms"], 12.0)
        self.assertEqual(ala["one_way_delay_ms"], 6.0)

        # Tashkent <-> Moscow: 38ms RTT (19ms one-way)
        msk = calculate_fiber_distance_and_delay("tashkent", "moscow")
        self.assertEqual(msk["rtt_ms"], 38.0)
        self.assertEqual(msk["one_way_delay_ms"], 19.0)

        # Tashkent <-> Frankfurt: 46ms RTT (23ms one-way)
        fra = calculate_fiber_distance_and_delay("tashkent", "frankfurt")
        self.assertEqual(fra["rtt_ms"], 46.0)
        self.assertEqual(fra["one_way_delay_ms"], 23.0)

        # Transatlantic Dunant / TAT-14: 65ms RTT (32.5ms one-way)
        tat = calculate_fiber_distance_and_delay("london", "new_york", medium="subsea")
        self.assertEqual(tat["rtt_ms"], 65.0)
        self.assertEqual(tat["one_way_delay_ms"], 32.5)

        # Transpacific FASTER: 110ms RTT (55ms one-way)
        pac = calculate_fiber_distance_and_delay("tokyo", "los_angeles", medium="subsea")
        self.assertEqual(pac["rtt_ms"], 110.0)
        self.assertEqual(pac["one_way_delay_ms"], 55.0)

    def test_assign_geo_link_params(self):
        proj = {
            "devices": {
                "tas": {"id": 1, "type": "router", "geo": {"city": "tashkent"}},
                "sam": {"id": 2, "type": "router", "geo": {"city": "samarkand"}},
            },
            "links": {
                "l_tas_sam": {"a": {"dev": "tas", "port": 1}, "b": {"dev": "sam", "port": 1}, "params": {}},
            },
        }
        assign_geo_link_params(proj)
        p = proj["links"]["l_tas_sam"]["params"]
        self.assertIn("delay", p)
        self.assertIn("distance_km", p)
        self.assertTrue(p["delay"].endswith("ms"))

    def test_uncalibrated_air_and_error_paths(self):
        # Pure physics when use_calibrated=False
        phys = calculate_fiber_distance_and_delay("tashkent", "frankfurt", medium="fiber", use_calibrated=False)
        self.assertNotEqual(phys["rtt_ms"], 46.0)
        self.assertGreater(phys["rtt_ms"], 50.0)

        # Air / satellite links travel at c in vacuum with inflation 1.0
        sat = calculate_fiber_distance_and_delay("tashkent", "frankfurt", medium="satellite")
        self.assertEqual(sat["routing_factor"], 1.0)
        self.assertAlmostEqual(sat["speed_km_s"], SPEED_OF_LIGHT_VACUUM_KM_S, places=1)
        self.assertLess(sat["rtt_ms"], phys["rtt_ms"])

        with self.assertRaises(ValueError):
            calculate_fiber_distance_and_delay("unknown_atlantis_city", "frankfurt")
        with self.assertRaises(ValueError):
            calculate_fiber_distance_and_delay({"bad": "shape"}, "frankfurt")


class TestBgpAnycastEngine(unittest.TestCase):
    """Verifies BGP Anycast resolution and failover."""

    def setUp(self):
        self.engine = AnycastEngine()

    def test_anycast_nearest_resolution(self):
        # Tashkent client -> Tashkent POP (lowest RTT)
        res_tas = self.engine.resolve("tashkent", "1.1.1.1")
        self.assertTrue(res_tas["ok"])
        self.assertEqual(res_tas["selected_node"], "tashkent")
        self.assertLess(res_tas["rtt_ms"], 5.0)

        # London client -> Frankfurt POP
        res_lon = self.engine.resolve("london", "1.1.1.1")
        self.assertTrue(res_lon["ok"])
        self.assertEqual(res_lon["selected_node"], "frankfurt")

        # Tokyo client -> Singapore POP (or nearest Asia hub)
        res_tyo = self.engine.resolve("tokyo", "1.1.1.1")
        self.assertTrue(res_tyo["ok"])
        self.assertIn(res_tyo["selected_node"], ["singapore", "ashburn"])

    def test_anycast_failover(self):
        res = self.engine.simulate_failover("1.1.1.1", failed_node="tashkent", client_city="tashkent")
        self.assertTrue(res["ok"])
        self.assertTrue(res["rerouted"])
        self.assertEqual(res["previous_edge"]["node_id"], "tashkent")
        self.assertEqual(res["failover_edge"]["node_id"], "frankfurt")
        self.assertGreater(res["rtt_delta_ms"], 40.0)
        # Original node state must be restored after simulation
        self.assertTrue(self.engine.get_service("1.1.1.1")["nodes"]["tashkent"]["active"])

    def test_anycast_8888_disable_all_and_errors(self):
        res_8 = self.engine.resolve("ashburn", "8.8.8.8")
        self.assertTrue(res_8["ok"])
        self.assertEqual(res_8["selected_node"], "ashburn")

        with self.assertRaises(ValueError):
            self.engine.resolve("tashkent", "9.9.9.9")
        with self.assertRaises(ValueError):
            self.engine.resolve("unknown_atlantis_city", "1.1.1.1")
        with self.assertRaises(ValueError):
            self.engine.simulate_failover("1.1.1.1", failed_node="nonexistent", client_city="tashkent")

        for nid in list(self.engine.get_service("1.1.1.1")["nodes"].keys()):
            out = self.engine.set_node_active("1.1.1.1", nid, False)
            self.assertFalse(out["active"])
        down = self.engine.resolve("tashkent", "1.1.1.1")
        self.assertIsNone(down["selected_node"])
        self.assertEqual(down["status"], "ALL_NODES_DOWN")


class TestGeoPhysicsAPI(unittest.TestCase):
    """Verifies REST endpoints for coordinates, physics distance, and anycast."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")

    def test_api_cities(self):
        with TestClient(self.app) as c:
            r = c.get("/api/geo/cities")
            self.assertEqual(r.status_code, 200)
            data = r.json()
            self.assertTrue(data["ok"])
            self.assertGreaterEqual(data["count"], 50)

            # Search by country/name
            r_search = c.get("/api/geo/cities?q=Tashkent")
            self.assertEqual(r_search.status_code, 200)
            self.assertTrue(any(c["id"] == "tashkent" for c in r_search.json()["cities"]))

    def test_api_distance(self):
        with TestClient(self.app) as c:
            # By city names
            r = c.post("/api/geo/distance", json={"city_a": "tashkent", "city_b": "frankfurt"})
            self.assertEqual(r.status_code, 200)
            data = r.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["rtt_ms"], 46.0)
            self.assertEqual(data["one_way_delay_ms"], 23.0)

            # By raw GPS coordinates
            r_raw = c.post("/api/geo/distance", json={
                "lat1": 41.2995, "lon1": 69.2401,
                "lat2": 39.6542, "lon2": 66.9597,
                "medium": "terrestrial",
            })
            self.assertEqual(r_raw.status_code, 200)
            self.assertIn("great_circle_km", r_raw.json())
            self.assertIn("one_way_delay_ms", r_raw.json())

    def test_api_anycast_status(self):
        with TestClient(self.app) as c:
            r = c.get("/api/geo/anycast/status")
            self.assertEqual(r.status_code, 200)
            data = r.json()
            self.assertTrue(data["ok"])
            self.assertIn("1.1.1.1", data["services"])
            self.assertIn("8.8.8.8", data["services"])

    def test_api_anycast_query_and_failover(self):
        with TestClient(self.app) as c:
            # Query
            r_q = c.post("/api/geo/anycast/query", json={"client": "tashkent", "service": "1.1.1.1"})
            self.assertEqual(r_q.status_code, 200)
            self.assertEqual(r_q.json()["selected_node"], "tashkent")

            # Failover
            r_f = c.post("/api/geo/anycast/failover", json={
                "service": "1.1.1.1",
                "failed_node": "tashkent",
                "client": "tashkent",
            })
            self.assertEqual(r_f.status_code, 200)
            self.assertEqual(r_f.json()["failover_edge"]["node_id"], "frankfurt")

            # Error cases: invalid city/service/node/blueprint/cable
            self.assertEqual(c.post("/api/geo/distance", json={"city_a": "tashkent"}).status_code, 400)
            self.assertEqual(c.post("/api/geo/distance", json={"city_a": "atlantis", "city_b": "frankfurt"}).status_code, 400)
            self.assertEqual(c.post("/api/geo/blueprints/no_such_bp/load").status_code, 404)
            self.assertEqual(c.post("/api/geo/anycast/query", json={"client": "atlantis", "service": "1.1.1.1"}).status_code, 400)
            self.assertEqual(c.post("/api/geo/anycast/query", json={"client": "tashkent", "service": "9.9.9.9"}).status_code, 400)
            self.assertEqual(c.post("/api/geo/anycast/failover", json={"service": "1.1.1.1", "failed_node": "nope", "client": "tashkent"}).status_code, 400)

            # Cable-cut name match & error path
            c.post("/api/geo/blueprints/global_transcontinental/load")
            r_faster = c.post("/api/geo/cable-cut", json={"cable": "faster", "cut": True})
            self.assertEqual(r_faster.status_code, 200)
            self.assertEqual(r_faster.json()["link_id"], "l_faster")
            self.assertEqual(r_faster.json()["new_rtt_ms"], 200.0)
            self.assertEqual(c.post("/api/geo/cable-cut", json={"link_id": "nonexistent_link", "cut": True}).status_code, 404)


if __name__ == "__main__":
    unittest.main()
