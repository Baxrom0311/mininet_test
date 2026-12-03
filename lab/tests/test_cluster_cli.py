"""Multi-Device Cluster CLI va Broadcast Terminal Runner unit testlari.

Testlar:
- `lab.cluster_cli`: `exec_cluster_command`, `exec_single_device`, `get_device_groups`, `DIAGNOSTIC_PRESETS`
- Diagnostika aliaslari (`show ip route`, `show ip int brief`, `ip a`, `ping`, `traceroute`, `flows`, `fdb`)
- Parallel bajarish (ThreadPoolExecutor) va xatoliklarni qayta ishlash
- FastAPI REST API: `POST /api/net/cluster/exec`, `GET /api/net/cluster/presets`, `GET /api/net/cluster/groups`
"""

import unittest
from fastapi.testclient import TestClient

from lab.cluster_cli import (
    DIAGNOSTIC_PRESETS,
    exec_cluster_command,
    exec_single_device,
    get_device_groups,
)
from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.server import create_app


def make_test_project():
    return {
        "version": 1,
        "name": "cluster_cli_test_net",
        "devices": {
            "r1": {
                "id": 1,
                "type": "router",
                "x": 100,
                "y": 100,
                "config": {
                    "interfaces": {
                        "r1-eth1": {"ip": "10.0.1.1/24", "mac": "00:00:00:00:01:01"},
                        "r1-eth2": {"ip": "10.0.12.1/30", "mac": "00:00:00:00:01:02"},
                    },
                    "daemons": ["ospfd"],
                    "ospf": {"router_id": "1.1.1.1"},
                },
            },
            "r2": {
                "id": 2,
                "type": "router",
                "x": 300,
                "y": 100,
                "config": {
                    "interfaces": {
                        "r2-eth1": {"ip": "10.0.12.2/30", "mac": "00:00:00:00:02:01"},
                        "r2-eth2": {"ip": "10.0.2.1/24", "mac": "00:00:00:00:02:02"},
                    },
                    "daemons": ["ospfd"],
                    "ospf": {"router_id": "2.2.2.2"},
                },
            },
            "s1": {
                "id": 3,
                "type": "switch",
                "x": 100,
                "y": 250,
                "config": {},
            },
            "s2": {
                "id": 4,
                "type": "switch",
                "x": 300,
                "y": 250,
                "config": {},
            },
            "pc1": {
                "id": 5,
                "type": "host",
                "x": 100,
                "y": 400,
                "config": {
                    "interfaces": {
                        "pc1-eth1": {"ip": "10.0.1.10/24", "mac": "00:00:00:00:05:01"}
                    },
                    "gateway": "10.0.1.1",
                },
            },
            "pc2": {
                "id": 6,
                "type": "host",
                "x": 300,
                "y": 400,
                "config": {
                    "interfaces": {
                        "pc2-eth1": {"ip": "10.0.2.20/24", "mac": "00:00:00:00:06:01"}
                    },
                    "gateway": "10.0.2.1",
                },
            },
        },
        "links": {
            "l1": {"id": "l1", "a": {"dev": "r1", "port": 2}, "b": {"dev": "r2", "port": 1}, "params": {}},
            "l2": {"id": "l2", "a": {"dev": "r1", "port": 1}, "b": {"dev": "s1", "port": 1}, "params": {}},
            "l3": {"id": "l3", "a": {"dev": "s1", "port": 2}, "b": {"dev": "pc1", "port": 1}, "params": {}},
            "l4": {"id": "l4", "a": {"dev": "r2", "port": 2}, "b": {"dev": "s2", "port": 1}, "params": {}},
            "l5": {"id": "l5", "a": {"dev": "s2", "port": 2}, "b": {"dev": "pc2", "port": 1}, "params": {}},
        },
    }


class TestClusterCLI(unittest.TestCase):
    def setUp(self):
        self.bus = EventBus()
        self.driver = DemoDriver(self.bus)
        self.project = make_test_project()
        self.app = create_app("demo")
        self.client = TestClient(self.app)

    def tearDown(self):
        if self.driver.running:
            self.driver.stop()

    def test_get_device_groups(self):
        groups = get_device_groups(self.project)
        self.assertEqual(sorted(groups["all"]), ["pc1", "pc2", "r1", "r2", "s1", "s2"])
        self.assertEqual(sorted(groups["routers"]), ["r1", "r2"])
        self.assertEqual(sorted(groups["switches"]), ["s1", "s2"])
        self.assertEqual(sorted(groups["hosts"]), ["pc1", "pc2"])
        self.assertEqual(sorted(groups["l3"]), ["pc1", "pc2", "r1", "r2"])
        self.assertEqual(sorted(groups["l2"]), ["s1", "s2"])

        # Bo'sh yoki None holatlar
        empty_grp = get_device_groups(None)
        self.assertEqual(empty_grp["all"], [])

    def test_exec_cluster_command_not_running(self):
        res = exec_cluster_command(self.driver, ["r1", "pc1"], "show ip route")
        self.assertIn("r1", res)
        self.assertIn("pc1", res)
        self.assertFalse(res["r1"]["ok"])
        self.assertEqual(res["r1"]["returncode"], 1)
        self.assertIn("Tarmoq ishga tushirilmagan", res["r1"]["error"])

    def test_exec_single_device_aliases(self):
        self.driver.start(self.project)

        # 1. show ip route on router
        r_route = exec_single_device(self.driver, "r1", "show ip route")
        self.assertTrue(r_route["ok"])
        self.assertEqual(r_route["returncode"], 0)
        self.assertIn("Codes:", r_route["output"])
        self.assertIn("10.0.1.0/24", r_route["output"])

        # 2. show ip route on switch (L2)
        s_route = exec_single_device(self.driver, "s1", "show ip route")
        self.assertTrue(s_route["ok"])
        self.assertIn("L2 Switch", s_route["output"])

        # 3. show ip int brief
        r_int = exec_single_device(self.driver, "r1", "show ip int brief")
        self.assertTrue(r_int["ok"])
        self.assertIn("10.0.1.1", r_int["output"])

        # 4. ip a on host
        pc_ip = exec_single_device(self.driver, "pc1", "ip a")
        self.assertTrue(pc_ip["ok"])
        self.assertIn("10.0.1.10", pc_ip["output"])

        # 5. flows on switch
        s_flows = exec_single_device(self.driver, "s1", "flows")
        self.assertTrue(s_flows["ok"])
        self.assertIn("actions=NORMAL", s_flows["output"])

        # 6. fdb on switch
        s_fdb = exec_single_device(self.driver, "s1", "fdb")
        self.assertTrue(s_fdb["ok"])
        self.assertIn("port", s_fdb["output"])

        # 7. Linux utility aliases (hostname, uptime, uname)
        h_name = exec_single_device(self.driver, "r1", "hostname")
        self.assertTrue(h_name["ok"])
        self.assertEqual(h_name["output"].strip(), "r1")

        u_name = exec_single_device(self.driver, "pc1", "uname -a")
        self.assertTrue(u_name["ok"])
        self.assertIn("Linux", u_name["output"])

    def test_exec_cluster_command_ping_and_traceroute(self):
        self.driver.start(self.project)

        # Ping pc1 -> pc2
        ping_res = exec_cluster_command(self.driver, ["pc1"], "ping pc2 -c 2")
        self.assertIn("pc1", ping_res)
        self.assertTrue(ping_res["pc1"]["ok"])
        self.assertIn("PING pc2", ping_res["pc1"]["output"])
        self.assertIn("packet loss", ping_res["pc1"]["output"])

        # Traceroute pc1 -> pc2
        trace_res = exec_cluster_command(self.driver, ["pc1"], "traceroute pc2")
        self.assertIn("pc1", trace_res)
        self.assertTrue(trace_res["pc1"]["ok"])
        self.assertIn("traceroute to pc2", trace_res["pc1"]["output"])

    def test_exec_cluster_command_parallel(self):
        self.driver.start(self.project)
        all_devs = ["r1", "r2", "s1", "s2", "pc1", "pc2"]

        res = exec_cluster_command(self.driver, all_devs, "show ip int brief")
        self.assertEqual(len(res), 6)
        for d in all_devs:
            self.assertIn(d, res)
            self.assertTrue(res[d]["ok"])
            self.assertGreaterEqual(res[d]["elapsed_ms"], 0.0)
            self.assertEqual(res[d]["returncode"], 0)

    def test_exec_cluster_command_invalid_device(self):
        self.driver.start(self.project)
        res = exec_cluster_command(self.driver, ["r1", "ghost_dev"], "ip a")
        self.assertTrue(res["r1"]["ok"])
        self.assertFalse(res["ghost_dev"]["ok"])
        self.assertEqual(res["ghost_dev"]["returncode"], 1)
        self.assertIn("topilmadi", res["ghost_dev"]["error"])

    def test_exec_cluster_command_edge_cases(self):
        self.driver.start(self.project)
        # Empty devices
        res_empty = exec_cluster_command(self.driver, [], "show ip route")
        self.assertEqual(res_empty, {})

        # Empty command
        res_empty_cmd = exec_cluster_command(self.driver, ["r1"], "")
        self.assertFalse(res_empty_cmd["r1"]["ok"])
        self.assertEqual(res_empty_cmd["r1"]["returncode"], 1)

        # All devices shortcut (devices=None)
        res_all = exec_cluster_command(self.driver, None, "hostname")
        self.assertEqual(len(res_all), 6)
        self.assertEqual(res_all["r1"]["output"].strip(), "r1")
        self.assertEqual(res_all["pc1"]["output"].strip(), "pc1")

    def test_presets_constant(self):
        self.assertGreaterEqual(len(DIAGNOSTIC_PRESETS), 5)
        preset_ids = [p["id"] for p in DIAGNOSTIC_PRESETS]
        self.assertIn("show_ip_route", preset_ids)
        self.assertIn("show_ip_int_brief", preset_ids)
        self.assertIn("ip_addr", preset_ids)
        self.assertIn("ping_mesh", preset_ids)

    def test_rest_api_endpoints(self):
        # 1. Presets endpoint
        r_pre = self.client.get("/api/net/cluster/presets")
        self.assertEqual(r_pre.status_code, 200)
        self.assertGreater(len(r_pre.json()), 5)

        # 2. Start net via REST API
        r_start = self.client.post("/api/net/start", json={"project": self.project})
        self.assertEqual(r_start.status_code, 200)

        # 3. Groups endpoint
        r_grp = self.client.get("/api/net/cluster/groups")
        self.assertEqual(r_grp.status_code, 200)
        grps = r_grp.json()
        self.assertEqual(sorted(grps["routers"]), ["r1", "r2"])

        # 4. Exec cluster command
        r_exec = self.client.post(
            "/api/net/cluster/exec",
            json={"devices": ["r1", "r2"], "command": "show ip route"},
        )
        self.assertEqual(r_exec.status_code, 200)
        data = r_exec.json()
        self.assertIn("r1", data)
        self.assertIn("r2", data)
        self.assertTrue(data["r1"]["ok"])
        self.assertTrue(data["r2"]["ok"])

        # 5. Exec with target group shortcut
        r_grp_exec = self.client.post(
            "/api/net/cluster/exec",
            json={"group": "hosts", "command": "ip a"},
        )
        self.assertEqual(r_grp_exec.status_code, 200)
        data_grp = r_grp_exec.json()
        self.assertIn("pc1", data_grp)
        self.assertIn("pc2", data_grp)
        self.assertTrue(data_grp["pc1"]["ok"])

        # 6. Stop net
        self.client.post("/api/net/stop")


if __name__ == "__main__":
    unittest.main()
