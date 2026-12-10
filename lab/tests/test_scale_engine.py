"""Unit tests for NetLab Scale Engine and City / Continental Scale Topologies."""

import unittest
from fastapi.testclient import TestClient

from lab.geo.city_topologies import build_tashkent_metro_topology
from lab.geo.continental_topologies import build_continental_topology
from lab.geo.scale_engine import Flow, ScaleEngine, VirtualCLISession
from lab.model import validate_project
from lab.server import create_app


class TestScaleEngineTopologies(unittest.TestCase):
    """Verifies generation, structure, and semantic validity of massive topologies."""

    def test_tashkent_city_network_generation_and_validation(self):
        bp = build_tashkent_metro_topology()
        self.assertEqual(bp["name"], "tashkent_metro_64")
        self.assertEqual(bp["version"], 1)

        devs = bp["devices"]
        links = bp["links"]
        self.assertEqual(len(devs), 64, f"Expected exactly 64 nodes, got {len(devs)}")
        self.assertGreaterEqual(len(links), 70, f"Expected >= 70 links, got {len(links)}")

        # Zero semantic validation errors
        errs = validate_project(bp)
        self.assertEqual(errs, [], f"Project validation failed: {errs}")

        # 8 Core DWDM Ring P-routers
        core_routers = ["coreyun", "corechi", "coremir", "coreyak", "coresha", "coreolm", "coremrb", "coreser"]
        for cr in core_routers:
            self.assertIn(cr, devs)
            self.assertEqual(devs[cr]["type"], "router")
            self.assertEqual(devs[cr]["role"], "core_p_router")
            self.assertEqual(devs[cr]["config"]["bgp"]["asn"], 28513)

        # 8 BNG Edge Routers
        bng_routers = ["bngyun", "bngchi", "bngmir", "bngyak", "bngsha", "bngolm", "bngmrb", "bngser"]
        for bng in bng_routers:
            self.assertIn(bng, devs)
            self.assertEqual(devs[bng]["type"], "router")
            self.assertEqual(devs[bng]["role"], "bng_edge_router")

        # Tashkent-IX (UzIX) peering fabric switch
        self.assertIn("uzix", devs)
        self.assertEqual(devs["uzix"]["type"], "switch")
        self.assertEqual(devs["uzix"]["role"], "ixp_peering_fabric")

        # 8 Uzbek ISPs connected to UzIX
        expected_isps = {
            "uztisp": 28513,
            "sarkor": 28910,
            "beeline": 28490,
            "eastel": 34770,
            "turon": 43197,
            "comnet": 42610,
            "tpsisp": 21034,
            "uzinfoc": 44030,
        }
        for isp, asn in expected_isps.items():
            self.assertIn(isp, devs)
            self.assertEqual(devs[isp]["type"], "router")
            self.assertEqual(devs[isp]["config"]["bgp"]["asn"], asn)

        # 4 International Border Gateways
        border_gateways = ["bgwsar", "bgwter", "bgwkhu", "bgwdas"]
        for bgw in border_gateways:
            self.assertIn(bgw, devs)
            self.assertEqual(devs[bgw]["role"], "border_gateway")

        # 16 Access OLTs & GPON zones
        olts = [k for k, v in devs.items() if v.get("role") == "access_olt_gpon"]
        self.assertEqual(len(olts), 16)

        # Customer clusters (FTTH, Enterprises, Banks, Ministries, Universities)
        customers = [k for k, v in devs.items() if str(v.get("role", "")).startswith("customer_")]
        self.assertEqual(len(customers), 19)

    def test_eurasia_tier1_continental_generation_and_validation(self):
        bp = build_continental_topology()
        self.assertEqual(bp["name"], "eurasia_global_128")
        self.assertEqual(bp["version"], 1)

        devs = bp["devices"]
        links = bp["links"]
        self.assertEqual(len(devs), 128, f"Expected exactly 128 nodes, got {len(devs)}")
        self.assertGreaterEqual(len(links), 130, f"Expected >= 130 links, got {len(links)}")

        # Zero semantic validation errors
        errs = validate_project(bp)
        self.assertEqual(errs, [], f"Project validation failed: {errs}")

        # 32 Global Internet Hubs
        hubs = [
            "hubtas", "hubalm", "hubast", "hubbis", "hubdus", "hubmos", "hubspb", "hubfra",
            "hubams", "hublon", "hubpar", "hubsto", "hubwar", "hubmil", "hubmad", "hubnyc",
            "hubash", "hubchi", "hubdal", "hubsfo", "hublax", "hubsea", "hubtyo", "hubsel",
            "hubbjs", "hubsha", "hubhkg", "hubsin", "hubbom", "hubdxb", "hubsyd", "hubsao",
        ]
        self.assertEqual(len(hubs), 32)
        for h in hubs:
            self.assertIn(h, devs)
            self.assertEqual(devs[h]["role"], "global_hub_core")

        # 10 Tier-1 Global Transit Providers (40 POPs)
        tier1_pops = [v for v in devs.values() if v.get("role") == "tier1_transit_pop"]
        self.assertEqual(len(tier1_pops), 40)
        asns = {v["config"]["bgp"]["asn"] for v in tier1_pops}
        expected_asns = {3356, 1299, 2914, 174, 6453, 6939, 4134, 12389, 9198, 28513}
        self.assertEqual(asns, expected_asns)

        # 16 Subsea CLS Gateways & 16 IXP Route Servers
        cls_gateways = [v for v in devs.values() if v.get("role") == "optical_cls_gateway"]
        self.assertEqual(len(cls_gateways), 16)
        ixps = [v for v in devs.values() if v.get("role") == "ixp_route_server"]
        self.assertEqual(len(ixps), 16)

        # 24 Cloud & Anycast Content Datacenters
        cloud_dcs = [v for v in devs.values() if v.get("role") == "global_datacenter"]
        self.assertEqual(len(cloud_dcs), 24)

        # Optical fiber system labels
        labels = [l["params"].get("label", "") for l in links.values()]
        for sys_name in ("TAT-14", "MAREA", "FASTER", "Southern Cross", "SEA-ME-WE-5", "Silk Road", "Trans-Siberian"):
            self.assertTrue(any(sys_name in lbl for lbl in labels), f"Missing fiber system: {sys_name}")


class TestScaleEngineMechanics(unittest.TestCase):
    """Verifies flow propagation, congestion matrix, and selective deep CLI attachment."""

    def setUp(self):
        self.engine = ScaleEngine()
        self.engine.load_topology(build_tashkent_metro_topology())

    def test_flow_lifecycle_and_path_calculation(self):
        flow = self.engine.add_flow("coreyun", "coremrb", rate_gbps=10.0, proto="TCP", dport=443)
        self.assertIsInstance(flow, Flow)
        self.assertEqual(flow.rate_gbps, 10.0)
        self.assertEqual(flow.src, "coreyun")
        self.assertEqual(flow.dst, "coremrb")
        self.assertFalse(flow.dropped)
        self.assertGreater(len(flow.path), 1)
        self.assertIn(flow.flow_id, self.engine.flows)

        # Flow dictionary serialization
        d = flow.to_dict()
        self.assertEqual(d["flow_id"], flow.flow_id)
        self.assertEqual(d["rate_gbps"], 10.0)
        self.assertEqual(d["proto"], "TCP")

        # Remove flow
        self.engine.remove_flow(flow.flow_id)
        self.assertNotIn(flow.flow_id, self.engine.flows)

    def test_congestion_matrix_and_packet_drop_estimation(self):
        # Normal traffic: below capacity
        self.engine.add_flow("coreyun", "corechi", rate_gbps=20.0, flow_id="f_norm")
        tel_norm = self.engine.get_telemetry()
        self.assertEqual(tel_norm["summary"]["total_drops_gbps"], 0.0)
        self.assertEqual(tel_norm["summary"]["network_health"], "OPTIMAL")

        # Heavy traffic exceeding 100G link capacity (250 Gbps)
        self.engine.add_flow("coreyun", "corechi", rate_gbps=250.0, flow_id="f_heavy")
        tel_heavy = self.engine.get_telemetry()
        self.assertGreater(tel_heavy["summary"]["total_drops_gbps"], 0.0)
        self.assertEqual(tel_heavy["summary"]["network_health"], "DEGRADED")
        self.assertGreaterEqual(tel_heavy["summary"]["max_link_utilization_pct"], 100.0)

    def test_selective_deep_cli_attachment(self):
        cli = self.engine.attach_cli("coreyun")
        self.assertIsInstance(cli, VirtualCLISession)

        # Show commands
        bgp_summary = cli.execute("show ip bgp summary")
        self.assertIn("BGP router identifier", bgp_summary)
        self.assertIn("Neighbor", bgp_summary)

        ip_route = cli.execute("show ip route")
        self.assertIn("directly connected", ip_route)

        ping_res = cli.execute("ping coremir")
        self.assertIn("0% packet loss", ping_res)

        traceroute_res = cli.execute("traceroute coremir")
        self.assertIn("coremir", traceroute_res)

        # Config mode navigation
        conf_res = cli.execute("conf t")
        self.assertIn("(config)#", conf_res)

        # Route-map configuration
        cli.execute("route-map PEERING-MAP permit 10")
        cli.execute("set local-preference 250")
        cli.execute("set as-path prepend 28513 28513")
        cli.execute("set community 65535:666")
        cli.execute("exit")

        run_cfg = cli.execute("show running-config")
        self.assertIn("route-map PEERING-MAP permit 10", run_cfg)
        self.assertIn("set local-preference 250", run_cfg)
        self.assertIn("set as-path prepend 28513 28513", run_cfg)
        self.assertIn("set community 65535:666", run_cfg)

        # RPKI commands
        cli.execute("conf t")
        rpki_en = cli.execute("rpki enable")
        self.assertIn("enabled", rpki_en.lower())
        cli.execute("exit")
        rpki_cache = cli.execute("show rpki cache")
        self.assertIn("RPKI Cache Server", rpki_cache)
        self.assertIn("ENABLED", rpki_cache)

        # Flowspec commands
        cli.execute("conf t")
        fs_res = cli.execute("flowspec drop udp dest 195.158.5.50 port 53")
        self.assertIn("Flowspec rule applied", fs_res)
        cli.execute("exit")

        # Unknown command handling
        unk_res = cli.execute("some_nonexistent_command_xyz")
        self.assertIn("Unknown command", unk_res)


class TestScaleEngineRestApi(unittest.TestCase):
    """Verifies REST API endpoints in server.py under /api/geo/scale/."""

    @classmethod
    def setUpClass(cls):
        cls.app = create_app("demo")

    def test_scale_topologies_endpoint(self):
        with TestClient(self.app) as client:
            resp = client.get("/api/geo/scale/topologies")
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["count"], 2)
            ids = [t["id"] for t in data["topologies"]]
            self.assertIn("tashkent_metro_64", ids)
            self.assertIn("eurasia_global_128", ids)

    def test_scale_load_endpoint(self):
        with TestClient(self.app) as client:
            # 1. Load Tashkent 64
            r1 = client.post("/api/geo/scale/load", json={"topology": "tashkent_metro_64"})
            self.assertEqual(r1.status_code, 200)
            d1 = r1.json()
            self.assertTrue(d1["ok"])
            self.assertEqual(d1["nodes"], 64)

            # 2. Load Eurasia 128
            r2 = client.post("/api/geo/scale/load", json={"topology": "eurasia_global_128"})
            self.assertEqual(r2.status_code, 200)
            d2 = r2.json()
            self.assertTrue(d2["ok"])
            self.assertEqual(d2["nodes"], 128)

            # 3. Invalid topology name error handling
            r3 = client.post("/api/geo/scale/load", json={"topology": "mars_network_999"})
            self.assertEqual(r3.status_code, 404)

    def test_scale_telemetry_endpoint(self):
        with TestClient(self.app) as client:
            # First ensure a topology is loaded
            client.post("/api/geo/scale/load", json={"topology": "tashkent_metro_64"})
            resp = client.get("/api/geo/scale/telemetry")
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertIn("summary", data)
            self.assertIn("links", data)
            self.assertIn("flows", data)
            self.assertEqual(data["summary"]["total_nodes"], 64)

    def test_scale_cli_endpoint(self):
        with TestClient(self.app) as client:
            client.post("/api/geo/scale/load", json={"topology": "tashkent_metro_64"})

            # Valid CLI execution
            resp = client.post("/api/geo/scale/cli", json={"node": "coreyun", "command": "show ip route"})
            self.assertEqual(resp.status_code, 200)
            data = resp.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["node"], "coreyun")
            self.assertIn("directly connected", data["output"])

            # Missing node error
            r_err1 = client.post("/api/geo/scale/cli", json={"command": "show ip route"})
            self.assertEqual(r_err1.status_code, 422)  # pydantic: majburiy maydon yo'q

            # Nonexistent node error
            r_err2 = client.post("/api/geo/scale/cli", json={"node": "nonexistent_node", "command": "show ip route"})
            self.assertEqual(r_err2.status_code, 404)


if __name__ == "__main__":
    unittest.main()
