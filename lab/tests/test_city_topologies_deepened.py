"""Unit tests for enriched Tashkent City Metropolitan & National Topology."""

import unittest
from lab.geo.city_topologies import (
    DISTRICT_METADATA,
    GPON_OLT_SPEC,
    build_tashkent_metro_topology,
    get_all_district_stats,
    get_border_gateway_table,
    get_district_stats,
    get_isp_peering_summary,
    get_isp_peering_table,
    get_olt_gpon_inventory,
    get_subscriber_pool_usage,
    query_topology,
)
from lab.model import validate_project


class TestEnrichedCityTopology(unittest.TestCase):
    """Test suite for the deepened Tashkent City MAN (64 nodes, 74 links)."""

    def setUp(self):
        self.bp = build_tashkent_metro_topology()

    def test_topological_invariants(self):
        devs = self.bp["devices"]
        links = self.bp["links"]
        self.assertEqual(len(devs), 64, f"Must have exactly 64 nodes, found {len(devs)}")
        self.assertEqual(len(links), 74, f"Must have exactly 74 links, found {len(links)}")
        self.assertEqual(self.bp["name"], "tashkent_metro_64")
        self.assertEqual(self.bp["version"], 1)

    def test_semantic_zero_errors(self):
        errs = validate_project(self.bp)
        self.assertEqual(errs, [], f"Validation errors found: {errs}")

    def test_all_11_districts_metadata_and_gps(self):
        expected_districts = [
            "Yunusobod", "Olmazor", "Shayxontohur", "Uchtepa", "Chilonzor",
            "Yakkasaroy", "Mirobod", "Mirzo Ulug'bek", "Sergeli", "Yangihayot", "Bektemir",
        ]
        self.assertEqual(len(DISTRICT_METADATA), 11)
        for dist in expected_districts:
            self.assertIn(dist, DISTRICT_METADATA, f"District {dist} missing from metadata")
            d = DISTRICT_METADATA[dist]
            self.assertTrue(d["name_uz"])
            self.assertGreater(d["lat"], 41.0)
            self.assertGreater(d["lon"], 69.0)
            self.assertGreater(d["area_km2"], 0)
            self.assertGreater(d["population"], 0)
            self.assertTrue(d["admin_center"])
            self.assertTrue(d["description"])

    def test_olt_gpon_allocations(self):
        for dist, data in DISTRICT_METADATA.items():
            olt_alloc = data["olt_allocation"]
            self.assertEqual(olt_alloc["pon_ports_per_olt"], 16)
            self.assertEqual(olt_alloc["subscribers_per_olt"], 1024)
            self.assertEqual(olt_alloc["split_ratio"], "1:64")
            self.assertEqual(
                olt_alloc["total_subscriber_capacity"],
                olt_alloc["olt_count"] * 1024,
            )

    def test_bng_edge_pools_cgnat_and_public(self):
        for dist, data in DISTRICT_METADATA.items():
            pools = data["bng_edge_pools"]
            # Verify CGNAT pool is in RFC 6598 range (100.64.0.0/10)
            cgnat = pools["cgnat_pool"]
            self.assertTrue(cgnat.startswith("100."), f"CGNAT pool {cgnat} not in 100.64/10")
            self.assertTrue(pools["cgnat_rfc6598"])
            # Verify Public pool is in 84.54 range
            pub = pools["public_ipv4_pool"]
            self.assertTrue(pub.startswith("84.54."), f"Public pool {pub} not in 84.54/16")
            self.assertGreaterEqual(pools["bras_sessions_capacity"], 2048)

    def test_tashkent_ix_uzix_8_isps(self):
        devs = self.bp["devices"]
        self.assertIn("uzix", devs)
        uzix = devs["uzix"]
        self.assertEqual(uzix["role"], "ixp_peering_fabric")
        self.assertEqual(uzix["config"]["peering_lan"], "195.158.0.0/24")

        isp_asns = {
            "uztisp": 28513,
            "sarkor": 28910,
            "eastel": 34770,
            "beeline": 28490,
            "turon": 43197,
            "comnet": 42610,
            "tpsisp": 21034,
            "uzinfoc": 44030,
        }
        for isp_name, asn in isp_asns.items():
            self.assertIn(isp_name, devs)
            isp_dev = devs[isp_name]
            self.assertEqual(isp_dev["config"]["bgp"]["asn"], asn)
            self.assertTrue(isp_dev["config"]["bgp"]["router_id"].startswith("195.158.0."))

            # Verify neighbors include other peers
            neighbors = isp_dev["config"]["bgp"]["neighbors"]
            neighbor_asns = {n["remote_as"] for n in neighbors}
            # Should have all other ISP ASNs
            for other_name, other_asn in isp_asns.items():
                if other_asn != asn:
                    self.assertIn(other_asn, neighbor_asns)

    def test_international_border_gateways(self):
        devs = self.bp["devices"]
        borders = {
            "bgwsar": ("Kazakhstan", 9198, 100),
            "bgwter": ("Afghanistan", 58344, 40),
            "bgwkhu": ("Tajikistan", 64425, 40),
            "bgwdas": ("Turkmenistan", 20676, 40),
        }
        for bg_name, (border_country, bg_asn, min_gbps) in borders.items():
            self.assertIn(bg_name, devs)
            bg = devs[bg_name]
            self.assertEqual(bg["role"], "border_gateway")
            self.assertEqual(bg["geo"]["border"], border_country)
            self.assertGreaterEqual(bg["config"]["transit_meta"]["transit_capacity_gbps"], min_gbps)
            self.assertTrue(bg["config"]["transit_meta"]["physical_crossing"])
            self.assertTrue(bg["config"]["transit_meta"]["fiber_route"])

    def test_helper_get_district_stats(self):
        stats = get_district_stats("Yunusobod")
        self.assertEqual(stats["district"], "Yunusobod")
        self.assertEqual(stats["serving_bng"], "bngyun")
        self.assertEqual(stats["olt_count"], 2)
        self.assertEqual(stats["total_subscriber_capacity"], 2048)
        self.assertEqual(stats["cgnat_pool"], "100.64.0.0/14")

        # Test case insensitivity and apostrophe handling
        stats_mir = get_district_stats("mirzo ulugbek")
        self.assertEqual(stats_mir["district"], "Mirzo Ulug'bek")

        all_stats = get_all_district_stats()
        self.assertEqual(len(all_stats), 11)

    def test_helper_get_isp_peering_table_and_summary(self):
        table = get_isp_peering_table()
        self.assertEqual(len(table), 8)
        asns = {row["asn"] for row in table}
        self.assertEqual(asns, {28513, 28910, 34770, 28490, 43197, 42610, 21034, 44030})

        summary = get_isp_peering_summary()
        self.assertEqual(summary["peering_lan"], "195.158.0.0/24")
        self.assertEqual(summary["route_server_ip"], "195.158.0.253")
        self.assertEqual(summary["isp_count"], 8)

    def test_helper_get_border_gateway_table(self):
        borders = get_border_gateway_table()
        self.assertEqual(len(borders), 4)
        countries = {b["border"] for b in borders}
        self.assertEqual(countries, {"Kazakhstan", "Afghanistan", "Tajikistan", "Turkmenistan"})

    def test_helper_subscriber_pool_usage(self):
        pools = get_subscriber_pool_usage()
        self.assertEqual(len(pools), 11)
        yun_pool = get_subscriber_pool_usage("Yunusobod")
        self.assertEqual(len(yun_pool), 1)
        self.assertEqual(yun_pool[0]["cgnat_pool"], "100.64.0.0/14")

    def test_helper_olt_gpon_inventory(self):
        inv = get_olt_gpon_inventory()
        self.assertEqual(len(inv), 16)
        chi_inv = get_olt_gpon_inventory("Chilonzor")
        self.assertEqual(len(chi_inv), 2)
        for item in chi_inv:
            self.assertEqual(item["pon_ports"], 16)
            self.assertEqual(item["subscribers_capacity"], 1024)
            self.assertEqual(item["standard"], "ITU-T G.984 (GPON)")

    def test_helper_query_topology_dispatcher(self):
        d_res = query_topology("district", district_name="Chilonzor")
        self.assertEqual(d_res["district"], "Chilonzor")

        all_d = query_topology("all_districts")
        self.assertEqual(len(all_d), 11)

        p_res = query_topology("peering")
        self.assertEqual(p_res["isp_count"], 8)

        b_res = query_topology("borders")
        self.assertEqual(len(b_res), 4)

        with self.assertRaises(ValueError):
            query_topology("nonexistent_query")


class TestCityTopologyAPI(unittest.TestCase):
    """Test suite for Tashkent City REST endpoints."""

    def test_city_api_endpoints(self):
        from fastapi.testclient import TestClient
        from lab.server import create_app

        app = create_app()
        with TestClient(app) as client:
            # 1. All districts
            r = client.get("/api/geo/city/districts")
            self.assertEqual(r.status_code, 200)
            data = r.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["count"], 11)
            self.assertIn("Yunusobod", data["districts"])

            # 2. Specific district
            r_d = client.get("/api/geo/city/districts/Chilonzor")
            self.assertEqual(r_d.status_code, 200)
            self.assertEqual(r_d.json()["district"]["district"], "Chilonzor")

            r_404 = client.get("/api/geo/city/districts/FakeDistrict")
            self.assertEqual(r_404.status_code, 404)

            # 3. Peering
            r_p = client.get("/api/geo/city/peering")
            self.assertEqual(r_p.status_code, 200)
            p_data = r_p.json()
            self.assertTrue(p_data["ok"])
            self.assertEqual(p_data["isp_count"], 8)

            # 4. Borders
            r_b = client.get("/api/geo/city/borders")
            self.assertEqual(r_b.status_code, 200)
            b_data = r_b.json()
            self.assertEqual(b_data["count"], 4)

            # 5. Pools
            r_pool = client.get("/api/geo/city/subscriber-pools?district=Yunusobod")
            self.assertEqual(r_pool.status_code, 200)
            self.assertEqual(len(r_pool.json()["pools"]), 1)

            # 6. OLT Inventory
            r_olt = client.get("/api/geo/city/olt-inventory")
            self.assertEqual(r_olt.status_code, 200)
            self.assertEqual(len(r_olt.json()["inventory"]), 16)
