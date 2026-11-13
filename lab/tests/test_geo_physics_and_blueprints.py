"""Comprehensive unit and integration tests for NetLab Geo Engine:

1. coordinates.py: Lat/Lon database, metadata, IXPs, and search
2. physics.py: Haversine geodesics, optical fiber physics, and propagation delays
3. blueprints.py: Authentic Uzbekistan Backbone, Global Transcontinental, and City FTTH GPON
4. anycast.py: Multi-homed BGP Anycast resolution and failover
5. server.py REST APIs: /api/geo/* endpoints
"""

import unittest
from fastapi.testclient import TestClient

from lab.geo.coordinates import (
    CITY_DATABASE,
    find_city_by_coords,
    get_city,
    list_cities,
    normalize_city_key,
    search_cities,
)
from lab.geo.physics import (
    DELAY_PER_KM_MS,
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
from lab.geo.blueprints import (
    BLUEPRINTS,
    get_blueprint,
    get_city_ftth_gpon_blueprint,
    get_global_transcontinental_blueprint,
    get_uzbekistan_backbone_blueprint,
    list_blueprints,
)
from lab.geo.anycast import (
    AnycastEngine,
    anycast_manager,
)
from lab.model import validate_project
from lab.server import create_app


class TestGeoCoordinates(unittest.TestCase):
    """Tests for coordinates.py database and lookup functions."""

    def test_major_cities_present(self):
        cities_to_check = [
            "tashkent", "samarkand", "bukhara", "fergana",
            "almaty", "astana", "bishkek", "dushanbe", "ashgabat",
            "moscow", "frankfurt", "amsterdam", "london", "paris",
            "new_york", "ashburn", "chicago", "los_angeles", "seattle",
            "tokyo", "singapore", "hong_kong", "sydney", "dubai", "mumbai"
        ]
        for c in cities_to_check:
            data = get_city(c)
            self.assertIsNotNone(data, f"City '{c}' must exist in CITY_DATABASE")
            self.assertIn("lat", data)
            self.assertIn("lon", data)
            self.assertIn("country", data)
            self.assertIn("region", data)

    def test_city_metadata_ixps(self):
        tashkent = get_city("tashkent")
        self.assertEqual(tashkent["country"], "Uzbekistan")
        self.assertIn("UzIX", tashkent["ixp"])

        frankfurt = get_city("frankfurt")
        self.assertEqual(frankfurt["country"], "Germany")
        self.assertTrue(any("DE-CIX" in ixp for ixp in frankfurt["ixp"]))

        ashburn = get_city("ashburn")
        self.assertTrue(any("Equinix" in ixp for ixp in ashburn["ixp"]))

    def test_search_cities(self):
        res_uz = search_cities("Uzbekistan")
        self.assertGreaterEqual(len(res_uz), 10)
        res_ixp = search_cities("DE-CIX")
        self.assertTrue(any(c["id"] == "frankfurt" for c in res_ixp))

    def test_find_city_by_coords(self):
        # Coordinates near Tashkent center
        found = find_city_by_coords(41.3000, 69.2450, max_dist_km=25.0)
        self.assertIsNotNone(found)
        self.assertEqual(found["id"], "tashkent")


class TestGeoPhysics(unittest.TestCase):
    """Tests for optical physics, Haversine geodesics, and delay formulas."""

    def test_physical_constants(self):
        # c / 1.4682 ≈ 204,190.48 km/s
        self.assertAlmostEqual(SPEED_OF_LIGHT_VACUUM_KM_S, 299792.458, places=2)
        self.assertAlmostEqual(FIBER_REFRACTIVE_INDEX_N, 1.4682, places=3)
        self.assertAlmostEqual(SPEED_OF_LIGHT_FIBER_KM_S, 204190.48, delta=10.0)
        # 1 / 204192 km/s ≈ 0.004897 ms/km = 4.897 us/km
        self.assertAlmostEqual(DELAY_PER_KM_MS, 0.004897, delta=0.0001)

    def test_haversine_distance(self):
        # Distance between Tashkent and Samarkand is ~270 km great-circle
        d = haversine_distance(41.2995, 69.2401, 39.6542, 66.9597)
        self.assertGreater(d, 250.0)
        self.assertLess(d, 300.0)

    def test_calibrated_latencies(self):
        # Tashkent <-> Almaty: 12ms RTT (6ms delay)
        ala = calculate_fiber_distance_and_delay("tashkent", "almaty")
        self.assertEqual(ala["rtt_ms"], 12.0)
        self.assertEqual(ala["one_way_delay_ms"], 6.0)

        # Tashkent <-> Moscow: 38ms RTT (19ms delay)
        msk = calculate_fiber_distance_and_delay("tashkent", "moscow")
        self.assertEqual(msk["rtt_ms"], 38.0)
        self.assertEqual(msk["one_way_delay_ms"], 19.0)

        # Tashkent <-> Frankfurt: 46ms RTT (23ms delay)
        fra = calculate_fiber_distance_and_delay("tashkent", "frankfurt")
        self.assertEqual(fra["rtt_ms"], 46.0)
        self.assertEqual(fra["one_way_delay_ms"], 23.0)

        # Transatlantic London <-> New York subsea: 65ms RTT
        sub = calculate_fiber_distance_and_delay("london", "new_york", medium="subsea")
        self.assertEqual(sub["rtt_ms"], 65.0)
        self.assertEqual(sub["one_way_delay_ms"], 32.5)

    def test_assign_geo_link_params(self):
        proj = {
            "devices": {
                "tash1": {"id": 1, "type": "router", "geo": {"city": "tashkent"}},
                "alm1": {"id": 2, "type": "router", "geo": {"city": "almaty"}},
            },
            "links": {
                "l1": {"a": {"dev": "tash1", "port": 1}, "b": {"dev": "alm1", "port": 1}, "params": {}},
            },
        }
        assign_geo_link_params(proj)
        p = proj["links"]["l1"]["params"]
        self.assertIn("delay", p)
        self.assertIn("distance_km", p)
        self.assertEqual(p["delay"], "6ms")


class TestBlueprints(unittest.TestCase):
    """Tests for the 3 authentic network blueprints."""

    def test_uzbekistan_backbone_validity(self):
        bp = get_uzbekistan_backbone_blueprint()
        errors = validate_project(bp)
        self.assertEqual(errors, [], f"uzbekistan_backbone must have 0 validation errors: {errors}")

        devs = bp["devices"]
        self.assertIn("uztcore", devs)
        self.assertIn("uztedge", devs)
        self.assertIn("uzix", devs)
        self.assertIn("sarkor", devs)
        self.assertIn("eastel", devs)
        self.assertIn("kaztel", devs)
        self.assertIn("rostel", devs)
        self.assertIn("decix", devs)

        # Check ASNs
        self.assertEqual(devs["uztcore"]["config"]["bgp"]["asn"], 28513)
        self.assertEqual(devs["sarkor"]["config"]["bgp"]["asn"], 28910)
        self.assertEqual(devs["eastel"]["config"]["bgp"]["asn"], 34770)
        self.assertEqual(devs["kaztel"]["config"]["bgp"]["asn"], 9198)
        self.assertEqual(devs["rostel"]["config"]["bgp"]["asn"], 12389)
        self.assertEqual(devs["decix"]["config"]["bgp"]["asn"], 6695)

    def test_global_transcontinental_validity(self):
        bp = get_global_transcontinental_blueprint()
        errors = validate_project(bp)
        self.assertEqual(errors, [], f"global_transcontinental must have 0 validation errors: {errors}")

        links = bp["links"]
        self.assertIn("l_tat14", links)
        self.assertIn("l_faster", links)
        self.assertEqual(links["l_tat14"]["params"]["delay"], "32.5ms")
        self.assertEqual(links["l_faster"]["params"]["delay"], "55ms")

    def test_city_ftth_gpon_validity(self):
        bp = get_city_ftth_gpon_blueprint()
        errors = validate_project(bp)
        self.assertEqual(errors, [], f"city_ftth_gpon must have 0 validation errors: {errors}")

        devs = bp["devices"]
        self.assertIn("metrocr", devs)
        self.assertIn("bng01", devs)
        self.assertIn("olt01", devs)
        self.assertIn("split1", devs)
        self.assertIn("ont01", devs)
        self.assertIn("gnodeb", devs)


class TestAnycastEngine(unittest.TestCase):
    """Tests for Anycast BGP routing and failover engine."""

    def setUp(self):
        self.engine = AnycastEngine()

    def test_anycast_resolution_local(self):
        # Client in Tashkent should resolve to Tashkent POP
        res = self.engine.resolve("tashkent", "1.1.1.1")
        self.assertTrue(res["ok"])
        self.assertEqual(res["selected_node"], "tashkent")
        self.assertLess(res["rtt_ms"], 5.0)

    def test_anycast_resolution_europe(self):
        # Client in London should resolve to Frankfurt POP
        res = self.engine.resolve("london", "1.1.1.1")
        self.assertTrue(res["ok"])
        self.assertEqual(res["selected_node"], "frankfurt")

    def test_anycast_failover(self):
        # Failover when Tashkent POP is down -> shifts to Frankfurt
        res = self.engine.simulate_failover("1.1.1.1", failed_node="tashkent", client_city="tashkent")
        self.assertTrue(res["ok"])
        self.assertTrue(res["rerouted"])
        self.assertEqual(res["previous_edge"]["node_id"], "tashkent")
        self.assertEqual(res["failover_edge"]["node_id"], "frankfurt")
        self.assertGreater(res["rtt_delta_ms"], 0)


class TestServerGeoAPI(unittest.TestCase):
    """Integration tests for FastAPI REST endpoints in server.py."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")

    def test_get_cities_endpoint(self):
        with TestClient(self.app) as client:
            resp = client.get("/api/geo/cities")
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertGreaterEqual(data["count"], 50)

            # Test filter by region
            resp_ca = client.get("/api/geo/cities?region=Central%20Asia")
            self.assertEqual(resp_ca.status_code, 200)
            self.assertTrue(all(c["region"] == "Central Asia" for c in resp_ca.json()["cities"]))

    def test_distance_endpoint(self):
        with TestClient(self.app) as client:
            # City names
            resp = client.post("/api/geo/distance", json={"city_a": "tashkent", "city_b": "frankfurt"})
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["rtt_ms"], 46.0)

            # Direct coordinates
            resp_coords = client.post("/api/geo/distance", json={
                "lat1": 41.2995, "lon1": 69.2401,
                "lat2": 50.1109, "lon2": 8.6821,
                "medium": "fiber"
            })
            self.assertEqual(resp_coords.status_code, 200)
            self.assertIn("one_way_delay_ms", resp_coords.json())

    def test_blueprints_endpoints(self):
        with TestClient(self.app) as client:
            # List
            resp = client.get("/api/geo/blueprints")
            self.assertEqual(resp.status_code, 200)
            bps = resp.json().get("blueprints", [])
            ids = [b["id"] for b in bps]
            self.assertIn("uzbekistan_backbone", ids)
            self.assertIn("global_transcontinental", ids)
            self.assertIn("city_ftth_gpon", ids)

            # Load blueprint
            resp_load = client.post("/api/geo/blueprints/uzbekistan_backbone/load")
            self.assertEqual(resp_load.status_code, 200)
            self.assertTrue(resp_load.json()["ok"])

    def test_cable_cut_endpoint(self):
        with TestClient(self.app) as client:
            # Load global transcontinental first
            client.post("/api/geo/blueprints/global_transcontinental/load")

            # Sever TAT-14 cable
            resp_cut = client.post("/api/geo/cable-cut", json={"link_id": "l_tat14", "cut": True})
            self.assertEqual(resp_cut.status_code, 200)
            data = resp_cut.json()
            self.assertTrue(data["ok"])
            self.assertTrue(data["cut"])
            self.assertEqual(data["status"], "FAILOVER_ACTIVE")
            self.assertGreater(data["rtt_delta_ms"], 50.0)

            # Restore TAT-14 cable
            resp_restore = client.post("/api/geo/cable-cut", json={"link_id": "l_tat14", "cut": False})
            self.assertEqual(resp_restore.status_code, 200)
            self.assertFalse(resp_restore.json()["cut"])
            self.assertEqual(resp_restore.json()["status"], "CONVERGED_NORMAL")

    def test_anycast_status_and_query_endpoints(self):
        with TestClient(self.app) as client:
            # Status
            resp = client.get("/api/geo/anycast/status")
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertIn("1.1.1.1", data["services"])
            self.assertIn("8.8.8.8", data["services"])

            # Query
            resp_q = client.post("/api/geo/anycast/query", json={"client": "tashkent", "service": "1.1.1.1"})
            self.assertEqual(resp_q.status_code, 200)
            self.assertEqual(resp_q.json()["selected_node"], "tashkent")

            # Failover
            resp_f = client.post("/api/geo/anycast/failover", json={
                "service": "1.1.1.1",
                "failed_node": "tashkent",
                "client": "tashkent"
            })
            self.assertEqual(resp_f.status_code, 200)
            self.assertEqual(resp_f.json()["failover_edge"]["node_id"], "frankfurt")


if __name__ == "__main__":
    unittest.main()
