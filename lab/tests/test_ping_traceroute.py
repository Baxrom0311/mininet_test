"""Unit testlar: Interaktiv Simple PDU (Ping) va Traceroute funksiyalari.
Testlar DemoDriver va FastAPI /api/net/ping, /api/net/traceroute endpointlarini tekshiradi.
"""

import unittest
from fastapi.testclient import TestClient

from lab.drivers.base import DriverError, EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.server import create_app


def create_sample_topo():
    return {
        "version": 1,
        "name": "ping_test_lab",
        "devices": {
            "h1": {
                "id": 1,
                "type": "host",
                "x": 100,
                "y": 100,
                "config": {
                    "interfaces": {
                        "h1-eth1": {"ip": "10.0.0.1/24", "mac": "00:00:00:00:00:01"}
                    }
                }
            },
            "h2": {
                "id": 2,
                "type": "host",
                "x": 300,
                "y": 100,
                "config": {
                    "interfaces": {
                        "h2-eth1": {"ip": "10.0.0.2/24", "mac": "00:00:00:00:00:02"}
                    }
                }
            },
            "s1": {
                "id": 3,
                "type": "switch",
                "x": 200,
                "y": 100,
                "config": {}
            },
            "h3": {
                "id": 4,
                "type": "host",
                "x": 400,
                "y": 200,
                "config": {
                    "interfaces": {
                        "h3-eth1": {"ip": "192.168.1.1/24"}
                    }
                }
            },
            "h4": {
                "id": 5,
                "type": "host",
                "x": 500,
                "y": 200,
                "config": {}
            }
        },
        "links": {
            "l1": {
                "a": {"dev": "h1", "port": 1},
                "b": {"dev": "s1", "port": 1},
                "up": True,
                "params": {"bw": 100, "delay": "1ms"}
            },
            "l2": {
                "a": {"dev": "s1", "port": 2},
                "b": {"dev": "h2", "port": 1},
                "up": True,
                "params": {"bw": 100, "delay": "1ms"}
            }
        }
    }


class DemoDriverPingTracerouteTests(unittest.TestCase):
    def setUp(self):
        self.bus = EventBus()
        self.driver = DemoDriver(self.bus)
        self.project = create_sample_topo()

    def test_ping_before_start_raises_error(self):
        """Tarmoq ishga tushmagan holda ping chaqirilsa DriverError berishi kerak."""
        with self.assertRaises(DriverError):
            self.driver.ping("h1", "h2")

    def test_successful_ping(self):
        """Ulangan va bir xil subnetdagi h1 va h2 orasida muvaffaqiyatli ping."""
        self.driver.start(self.project)
        try:
            res = self.driver.ping("h1", "h2", count=3)
            self.assertTrue(res["ok"])
            self.assertEqual(res["src"], "h1")
            self.assertEqual(res["dst"], "h2")
            self.assertEqual(res["dst_ip"], "10.0.0.2")
            self.assertEqual(res["transmitted"], 3)
            self.assertEqual(res["received"], 3)
            self.assertEqual(res["loss_pct"], 0.0)
            self.assertGreater(res["rtt_avg_ms"], 0)
            self.assertIn("0% packet loss", res["summary"])
        finally:
            self.driver.stop()

    def test_ping_isolated_device_fails(self):
        """Bog'lanmagan (isolated) qurilmaga ping 100% loss qaytarishi kerak."""
        self.driver.start(self.project)
        try:
            res = self.driver.ping("h1", "h3", count=2)
            self.assertFalse(res["ok"])
            self.assertEqual(res["loss_pct"], 100.0)
            self.assertEqual(res["received"], 0)
            self.assertIsNotNone(res["error"])
        finally:
            self.driver.stop()

    def test_ping_device_without_ip_raises_error(self):
        """IP manzili bo'lmagan qurilmaga ping so'ralsa xato qaytarishi kerak."""
        self.driver.start(self.project)
        try:
            with self.assertRaises(DriverError):
                self.driver.ping("h1", "h4")
        finally:
            self.driver.stop()

    def test_successful_traceroute(self):
        """Ulangan qurilmalar orasida traceroute to'g'ri hoplar va kechikishni hisoblashi kerak."""
        self.driver.start(self.project)
        try:
            res = self.driver.traceroute("h1", "h2")
            self.assertTrue(res["ok"])
            self.assertEqual(res["src"], "h1")
            self.assertEqual(res["dst"], "h2")
            self.assertEqual(res["dst_ip"], "10.0.0.2")
            self.assertGreaterEqual(res["total_hops"], 1)
            self.assertGreater(res["total_delay_ms"], 0)
            self.assertIsNone(res["error"])
        finally:
            self.driver.stop()


class PingTracerouteApiTests(unittest.TestCase):
    def setUp(self):
        self.app = create_app("demo")
        self.client = TestClient(self.app)
        self.project = create_sample_topo()

    def test_ping_api_validation(self):
        """Parametrlarsiz so'rov 400 yoki 422 xatosi qaytarishi kerak."""
        resp = self.client.post("/api/net/ping", json={})
        self.assertIn(resp.status_code, (400, 422))

    def test_traceroute_api_validation(self):
        """Parametrlarsiz so'rov 400 yoki 422 xatosi qaytarishi kerak."""
        resp = self.client.post("/api/net/traceroute", json={})
        self.assertIn(resp.status_code, (400, 422))

    def test_ping_api_live_execution(self):
        """Tarmoq ishga tushgach API orqali ping muvaffaqiyatli o'tishi kerak."""
        start_resp = self.client.post("/api/net/start", json={"project": self.project})
        self.assertEqual(start_resp.status_code, 200)

        try:
            ping_resp = self.client.post("/api/net/ping", json={"src": "h1", "dst": "h2", "count": 2})
            self.assertEqual(ping_resp.status_code, 200)
            data = ping_resp.json()
            self.assertTrue(data["ok"])
            self.assertEqual(data["src"], "h1")
            self.assertEqual(data["dst"], "h2")
            self.assertEqual(data["transmitted"], 2)
            self.assertEqual(data["received"], 2)

            tr_resp = self.client.post("/api/net/traceroute", json={"src": "h1", "dst": "h2"})
            self.assertEqual(tr_resp.status_code, 200)
            tr_data = tr_resp.json()
            self.assertTrue(tr_data["ok"])
            self.assertIn("hops", tr_data)
        finally:
            self.client.post("/api/net/stop")


if __name__ == "__main__":
    unittest.main()
