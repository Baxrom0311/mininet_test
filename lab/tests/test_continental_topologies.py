"""Unit tests for Eurasia & Global Tier-1 Backbone Topology and Geo Helpers."""

import unittest
from lab.geo.continental_topologies import (
    GLOBAL_HUB_DEFS,
    TIER1_PROVIDERS,
    TIER1_PROVIDER_POPS,
    CLS_GATEWAY_DEFS,
    IXP_SWITCH_DEFS,
    GLOBAL_CLOUD_DEFS,
    OPTICAL_SYSTEM_METRICS,
    build_continental_topology,
    get_cable_systems,
    get_cable_path,
    query_cable_path,
    list_cables_through_hub,
    calculate_geo_rtt_ms,
    calculate_geo_rtt_between_hubs,
    calculate_cable_rtt_ms,
    simulate_cable_sever,
    restore_cable,
    get_hub_info,
    list_global_hubs,
    find_tier1_provider,
    get_tier1_providers,
    get_tier1_peering_matrix,
    nearest_hub_to,
)
from lab.model import validate_project


class TestEurasiaGlobalContinentalTopology(unittest.TestCase):
    """Verifies the authentic 128-node / 140-link Eurasia & Global Tier-1 Backbone."""

    @classmethod
    def setUpClass(cls):
        cls.topo = build_continental_topology()
        cls.devs = cls.topo["devices"]
        cls.links = cls.topo["links"]

    def test_node_and_link_exact_counts(self):
        """Must have exactly 128 nodes and 140 links."""
        self.assertEqual(len(self.devs), 128, f"Expected exactly 128 nodes, got {len(self.devs)}")
        self.assertEqual(len(self.links), 140, f"Expected exactly 140 links, got {len(self.links)}")

    def test_semantic_validation_zero_errors(self):
        """Topological structure and addressing must produce 0 validation errors."""
        errs = validate_project(self.topo)
        self.assertEqual(errs, [], f"Project validation failed: {errs}")

    def test_32_major_global_internet_hubs(self):
        """Verify all 32 major global Internet hubs with coordinates, IXPs, and datacenters."""
        self.assertEqual(len(GLOBAL_HUB_DEFS), 32)
        expected_hubs = [
            "hubtas", "hubalm", "hubast", "hubbis", "hubdus", "hubmos", "hubspb", "hubfra",
            "hubams", "hublon", "hubpar", "hubsto", "hubwar", "hubmil", "hubmad", "hubnyc",
            "hubash", "hubchi", "hubdal", "hubsfo", "hublax", "hubsea", "hubtyo", "hubsel",
            "hubbjs", "hubsha", "hubhkg", "hubsin", "hubbom", "hubdxb", "hubsyd", "hubsao",
        ]
        for h in expected_hubs:
            self.assertIn(h, self.devs)
            dev = self.devs[h]
            self.assertEqual(dev["type"], "router")
            self.assertEqual(dev["role"], "global_hub_core")
            geo = dev["geo"]
            self.assertIn("city", geo)
            self.assertIn("lat", geo)
            self.assertIn("lon", geo)
            self.assertIn("ixp_route_servers", geo)
            self.assertIn("datacenter_clusters", geo)
            self.assertGreater(len(geo["ixp_route_servers"]), 0)
            self.assertGreater(len(geo["datacenter_clusters"]), 0)

    def test_10_tier1_global_transit_providers(self):
        """Verify 10 Tier-1 providers with 40 POPs and 100G - 400G capacities."""
        tier1_pops = [v for v in self.devs.values() if v.get("role") == "tier1_transit_pop"]
        self.assertEqual(len(tier1_pops), 40)
        asns = {v["config"]["bgp"]["asn"] for v in tier1_pops}
        expected_asns = {3356, 1299, 2914, 174, 6453, 6939, 4134, 12389, 9198, 28513}
        self.assertEqual(asns, expected_asns)

        # Check transit capacities between 100G and 400G
        for pop in TIER1_PROVIDER_POPS:
            self.assertGreaterEqual(pop["transit_gbps"], 100)
            self.assertLessEqual(pop["transit_gbps"], 400)
            self.assertIn(pop["name"], self.devs)

        # Check Tier-1 metadata dictionary
        providers = get_tier1_providers()
        self.assertEqual(len(providers), 10)
        for asn in expected_asns:
            self.assertIn(asn, providers)
            p = providers[asn]
            self.assertIn("provider", p)
            self.assertIn("settlement_free_peers", p)
            self.assertIn("transit_capacity_range", p)

    def test_16_optical_systems_and_cls_gateways(self):
        """Verify 16 optical systems, landing stations, and propagation latencies."""
        cls_gateways = [v for v in self.devs.values() if v.get("role") == "optical_cls_gateway"]
        self.assertEqual(len(cls_gateways), 16)

        cables = get_cable_systems()
        self.assertEqual(len(cables), 16)

        required_systems = [
            "tat14", "marea", "faster", "scross", "smw5", "aae1", "twoafrica",
            "taesilk", "tsob", "caor",
        ]
        for sys_id in required_systems:
            self.assertIn(sys_id, cables, f"Missing required system: {sys_id}")
            sys_info = cables[sys_id]
            self.assertIn("km", sys_info)
            self.assertIn("delay", sys_info)
            self.assertIn("capacity_gbps", sys_info)
            self.assertIn("cls", sys_info)
            self.assertGreater(len(sys_info["cls"]), 0)


class TestContinentalHelperMethods(unittest.TestCase):
    """Verifies query, calculation, and simulation helper methods."""

    def test_query_cable_path(self):
        """Querying cable paths must return detailed optical metadata."""
        info = get_cable_path("smw5")
        self.assertIsNotNone(info)
        self.assertEqual(info["system_id"], "smw5")
        self.assertIn("SEA-ME-WE-5", info["name"])
        self.assertEqual(info["endpoint_a"], "clssin")
        self.assertEqual(info["endpoint_b"], "clsmrs")
        self.assertEqual(info["capacity_gbps"], 24000)
        self.assertIn("Tuas Singapore", info["cls"])

        # query_cable_path alias
        info_alias = query_cable_path("marea")
        self.assertIsNotNone(info_alias)
        self.assertEqual(info_alias["capacity_gbps"], 200000)

        # Unknown system returns None
        self.assertIsNone(get_cable_path("non_existent_cable"))

    def test_list_cables_through_hub(self):
        """Should return all cables terminating or touching a given hub/CLS."""
        sin_cables = list_cables_through_hub("clssin")
        self.assertIn("smw5", sin_cables)
        self.assertIn("aae1", sin_cables)
        self.assertIn("peace", sin_cables)

        tas_cables = list_cables_through_hub("clstas")
        self.assertIn("taesilk", tas_cables)
        self.assertIn("caor", tas_cables)

    def test_calculate_geo_rtt_between_hubs(self):
        """Calculates physical propagation delay and RTT based on fiber physics."""
        # Tashkent to Frankfurt (~4,700 km great circle -> ~45-50ms RTT)
        rtt_tas_fra = calculate_geo_rtt_ms("hubtas", "hubfra", medium="terrestrial")
        self.assertGreater(rtt_tas_fra, 40.0)
        self.assertLess(rtt_tas_fra, 65.0)

        # Support resolving by city name
        rtt_city = calculate_geo_rtt_ms("tashkent", "frankfurt", medium="terrestrial")
        self.assertEqual(rtt_tas_fra, rtt_city)

        # Extended hubs (Johannesburg to London)
        rtt_jnb_lon = calculate_geo_rtt_ms("johannesburg", "london", medium="terrestrial")
        self.assertGreater(rtt_jnb_lon, 80.0)
        self.assertLess(rtt_jnb_lon, 140.0)

        # Detailed breakdown
        details = calculate_geo_rtt_between_hubs("hubash", "hubfra", medium="subsea")
        self.assertIn("fiber_distance_km", details)
        self.assertIn("rtt_ms", details)
        self.assertGreater(details["rtt_ms"], 60.0)

        # Invalid hub returns -1.0
        self.assertEqual(calculate_geo_rtt_ms("unknown_hub_1", "unknown_hub_2"), -1.0)

    def test_calculate_cable_rtt(self):
        """Calculates optical RTT for an individual cable system."""
        rtt_tat14 = calculate_cable_rtt_ms("tat14")
        self.assertGreater(rtt_tat14, 50.0)
        self.assertLess(rtt_tat14, 90.0)

        self.assertEqual(calculate_cable_rtt_ms("unknown_cable"), -1.0)

    def test_simulate_cable_sever_and_restore(self):
        """Simulating cable sever marks links in topology and estimates MTTR."""
        topo = build_continental_topology()
        sever_res = simulate_cable_sever("marea", topology=topo)

        self.assertTrue(sever_res["severed"])
        self.assertEqual(sever_res["system_id"], "marea")
        self.assertEqual(sever_res["capacity_lost_gbps"], 200000)
        self.assertGreater(len(sever_res["affected_links"]), 0)
        self.assertEqual(sever_res["restoration_estimate_hours"], 240)

        # Verify link is marked in topology
        lid = sever_res["affected_links"][0]
        self.assertEqual(topo["links"][lid]["params"]["loss"], 100)
        self.assertTrue(topo["links"][lid]["params"]["severed"])

        # Restore cable
        restore_res = restore_cable("marea", topology=topo)
        self.assertTrue(restore_res["restored"])
        self.assertEqual(topo["links"][lid]["params"]["loss"], 0)
        self.assertFalse(topo["links"][lid]["params"]["severed"])

        # Unknown system error handling
        self.assertIn("error", simulate_cable_sever("invalid_sys"))
        self.assertIn("error", restore_cable("invalid_sys", topo))

    def test_get_hub_info(self):
        """Queries hub info by hub name, CLS name, or city name."""
        tas_info = get_hub_info("hubtas")
        self.assertIsNotNone(tas_info)
        self.assertEqual(tas_info["city"], "tashkent")
        self.assertEqual(tas_info["asn"], 28513)
        self.assertGreater(len(tas_info["ixp_route_servers"]), 0)
        self.assertGreater(len(tas_info["datacenter_clusters"]), 0)

        # Query by city name
        mrs_info = get_hub_info("marseille")
        self.assertIsNotNone(mrs_info)
        self.assertIn("France-IX Marseille", str(mrs_info["ixp_route_servers"]))

        jnb_info = get_hub_info("johannesburg")
        self.assertIsNotNone(jnb_info)
        self.assertIn("JINX", str(jnb_info["ixp_route_servers"]))

        # Unknown hub
        self.assertIsNone(get_hub_info("atlantis"))

    def test_tier1_peering_matrix(self):
        """Verify Tier-1 settlement-free peering relationships."""
        matrix = get_tier1_peering_matrix()
        self.assertEqual(len(matrix), 10)
        # Lumen AS3356 peers with Arelion, NTT, Cogent, Tata, HE
        self.assertIn(1299, matrix[3356])
        self.assertIn(2914, matrix[3356])
        self.assertIn(174, matrix[3356])

        # Find provider POPs
        he_pops = find_tier1_provider(6939)
        self.assertEqual(len(he_pops), 4)
        for pop in he_pops:
            self.assertEqual(pop["provider"], "Hurricane Electric")

    def test_nearest_hub_to(self):
        """Finds nearest major global hub for arbitrary geographic coordinates."""
        # Coordinates near Tashkent (41.3, 69.2)
        nearest = nearest_hub_to(41.31, 69.25)
        self.assertEqual(nearest["name"], "hubtas")
        self.assertLess(nearest["distance_km"], 15.0)

        # Coordinates near Frankfurt (50.1, 8.6)
        nearest_fra = nearest_hub_to(50.11, 8.68)
        self.assertEqual(nearest_fra["name"], "hubfra")
        self.assertLess(nearest_fra["distance_km"], 10.0)

    def test_list_global_hubs(self):
        """Returns 32 hubs with summary metadata."""
        hubs = list_global_hubs()
        self.assertEqual(len(hubs), 32)
        for h in hubs:
            self.assertIn("name", h)
            self.assertIn("city", h)
            self.assertIn("ixp_count", h)
            self.assertIn("dc_count", h)
