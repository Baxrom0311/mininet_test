"""Unit tests for Network Chaos Engineering Studio (Chaos Monkey).

Tests:
- ChaosManager initialization and presets
- Link flapping (reconvergence)
- Latency & jitter surge (+100ms, loss)
- Split-brain partition (VRRP/BGP island separation)
- Random chaos storm
- Emergency stop all (restore all links to UP)
- Event bus publishing & timeline event logging
- REST API endpoints:
    GET  /api/chaos/presets
    GET  /api/chaos/status
    POST /api/chaos/start
    POST /api/chaos/stop
"""

import time
import unittest
from fastapi.testclient import TestClient

from lab.chaos import ChaosManager
from lab.server import create_app


class MockDriver:
    """Mock network driver for testing chaos fault injections."""

    def __init__(self, devices=None, links=None):
        self.project = {
            "devices": devices if devices is not None else {
                "r1": {"type": "router"},
                "r2": {"type": "router"},
                "s1": {"type": "switch"},
            },
            "links": links if links is not None else {
                "l1": {
                    "a": {"dev": "r1", "port": 1},
                    "b": {"dev": "s1", "port": 1},
                    "up": True,
                    "params": {"delay": "5ms", "loss": 0.0},
                },
                "l2": {
                    "a": {"dev": "r2", "port": 1},
                    "b": {"dev": "s1", "port": 2},
                    "up": True,
                    "params": {"delay": "5ms", "loss": 0.0},
                },
            },
        }
        self.updates = []

    def update_link(self, link_id, params=None, up=None):
        l = self.project["links"].get(link_id)
        if not l:
            raise KeyError(f"Link not found: {link_id}")
        if up is not None:
            l["up"] = bool(up)
        if params is not None:
            l["params"] = dict(params)
        self.updates.append({"link_id": link_id, "params": params, "up": up})
        return {"ok": True, "link": l}


class MockBus:
    def __init__(self):
        self.published = []

    def publish(self, msg):
        self.published.append(msg)


class TestChaosEngineering(unittest.TestCase):
    def _wait_until(self, predicate, timeout=2.0, step=0.005):
        deadline = time.monotonic() + timeout
        while not predicate():
            if time.monotonic() >= deadline:
                self.fail("Condition not met within timeout")
            time.sleep(step)

    def test_chaos_manager_presets(self):
        manager = ChaosManager()
        presets = manager.get_presets()
        self.assertGreaterEqual(len(presets), 4)
        preset_ids = [p["id"] for p in presets]
        self.assertIn("link_flapping", preset_ids)
        self.assertIn("latency_jitter_surge", preset_ids)
        self.assertIn("split_brain_partition", preset_ids)
        self.assertIn("random_chaos_storm", preset_ids)

        for p in presets:
            self.assertIn("name", p)
            self.assertIn("badge", p)
            self.assertIn("description", p)
            self.assertIn("params", p)

    def test_link_flapping_cycle_and_stop(self):
        driver = MockDriver()
        bus = MockBus()
        manager = ChaosManager(driver=driver, bus=bus)

        # Start flapping on link l1 with short interval
        res = manager.link_flapping(link_ids=["l1"], interval_s=0.02, duration_s=10.0)
        self.assertTrue(res["ok"])
        job_id = res["job_id"]

        # Check status
        st = manager.status()
        self.assertTrue(st["active"])
        self.assertEqual(st["active_count"], 1)
        self.assertIn("l1", st["affected_links"])

        # Give worker time to toggle
        self._wait_until(lambda: len(driver.updates) > 0)
        self.assertGreater(len(driver.updates), 0)

        # Stop specific job
        stop_res = manager.stop_job(job_id)
        self.assertTrue(stop_res["ok"])

        # Link l1 must be restored to UP
        self.assertTrue(driver.project["links"]["l1"]["up"])
        st_after = manager.status()
        self.assertFalse(st_after["active"])

    def test_latency_jitter_surge_and_recovery(self):
        driver = MockDriver()
        manager = ChaosManager(driver=driver)

        res = manager.latency_jitter_surge(
            link_ids=["l1"],
            extra_delay_ms=100.0,
            jitter_ms=25.0,
            loss_percent=25.0,
            duration_s=0.08,
        )
        self.assertTrue(res["ok"])

        st = manager.status()
        self.assertTrue(st["active"])

        # Check that link params were modified to include high delay and loss
        self._wait_until(lambda: driver.project["links"]["l1"]["params"].get("loss") == 25.0)
        l1_params = driver.project["links"]["l1"]["params"]
        self.assertTrue("105" in str(l1_params.get("delay")) or "100" in str(l1_params.get("delay")))
        self.assertEqual(l1_params.get("loss"), 25.0)

        # Wait for duration to expire naturally
        self._wait_until(lambda: not manager.status()["active"])
        st_after = manager.status()
        self.assertFalse(st_after["active"])

        # Original params should be restored
        self.assertEqual(driver.project["links"]["l1"]["params"]["delay"], "5ms")
        self.assertEqual(driver.project["links"]["l1"]["params"]["loss"], 0.0)

    def test_split_brain_partition(self):
        driver = MockDriver(
            devices={"r1": {"type": "router"}, "r2": {"type": "router"}},
            links={
                "l1": {
                    "a": {"dev": "r1", "port": 1},
                    "b": {"dev": "r2", "port": 1},
                    "up": True,
                    "params": {},
                }
            },
        )
        manager = ChaosManager(driver=driver)

        res = manager.split_brain_partition(
            partition_a=["r1"],
            partition_b=["r2"],
            duration_s=5.0,
        )
        self.assertTrue(res["ok"])
        self.assertIn("l1", res["targets"])

        self._wait_until(lambda: not driver.project["links"]["l1"]["up"])
        # Border link l1 between r1 and r2 must be DOWN
        self.assertFalse(driver.project["links"]["l1"]["up"])

        # Stop job and verify link is healed to UP
        manager.emergency_stop_all()
        self.assertTrue(driver.project["links"]["l1"]["up"])

    def test_random_chaos_storm(self):
        driver = MockDriver()
        manager = ChaosManager(driver=driver)

        res = manager.random_chaos_storm(interval_s=0.02, duration_s=0.08, intensity="high")
        self.assertTrue(res["ok"])
        self.assertTrue(res["status"]["active"])

        self._wait_until(lambda: not manager.status()["active"])
        self.assertFalse(manager.status()["active"])
        # All links must be restored to UP
        for l in driver.project["links"].values():
            self.assertTrue(l["up"])

    def test_emergency_stop_all(self):
        driver = MockDriver()
        manager = ChaosManager(driver=driver)

        # Start multiple concurrent chaos jobs
        manager.link_flapping(link_ids=["l1"], interval_s=0.2, duration_s=15.0)
        manager.latency_jitter_surge(link_ids=["l2"], extra_delay_ms=100.0, duration_s=15.0)

        self._wait_until(lambda: len(driver.updates) >= 2)
        self.assertEqual(manager.status()["active_count"], 2)

        # Trigger EMERGENCY STOP
        stop_res = manager.emergency_stop_all()
        self.assertTrue(stop_res["ok"])
        self.assertEqual(stop_res["stopped_count"], 2)
        self.assertFalse(manager.status()["active"])

        # All links in project must be UP and original params restored
        for lid, l in driver.project["links"].items():
            self.assertTrue(l["up"])
            self.assertEqual(l["params"]["delay"], "5ms")

    def test_chaos_empty_topology_error(self):
        empty_driver = MockDriver(devices={}, links={})
        manager = ChaosManager(driver=empty_driver)

        with self.assertRaises(ValueError):
            manager.link_flapping(duration_s=5.0)

        with self.assertRaises(ValueError):
            manager.split_brain_partition(duration_s=5.0)

    def test_chaos_api_endpoints(self):
        app = create_app("demo")
        client = TestClient(app)

        # 1. GET /api/chaos/presets
        res = client.get("/api/chaos/presets")
        self.assertEqual(res.status_code, 200)
        presets = res.json()
        self.assertIsInstance(presets, list)
        self.assertGreaterEqual(len(presets), 4)

        # 2. GET /api/chaos/status
        res = client.get("/api/chaos/status")
        self.assertEqual(res.status_code, 200)
        st = res.json()
        self.assertIn("active", st)
        self.assertIn("events", st)

        # 3. POST /api/chaos/start
        app.state.driver.project = {
            "devices": {"pc1": {"type": "host"}, "pc2": {"type": "host"}},
            "links": {
                "l1": {"a": {"dev": "pc1", "port": 1}, "b": {"dev": "pc2", "port": 1}, "up": True, "params": {}}
            }
        }

        start_res = client.post("/api/chaos/start", json={
            "preset": "link_flapping",
            "params": {"interval_s": 0.5, "duration_s": 5.0, "link_ids": ["l1"]}
        })
        self.assertEqual(start_res.status_code, 200)
        body = start_res.json()
        self.assertTrue(body["ok"])
        self.assertIn("job_id", body)

        # Status should show active
        res = client.get("/api/chaos/status")
        self.assertTrue(res.json()["active"])

        # 4. POST /api/chaos/stop (Emergency stop)
        stop_res = client.post("/api/chaos/stop", json={})
        self.assertEqual(stop_res.status_code, 200)
        self.assertTrue(stop_res.json()["ok"])

        # After emergency stop, status is inactive
        res = client.get("/api/chaos/status")
        self.assertFalse(res.json()["active"])

    def test_chaos_start_invalid_preset(self):
        app = create_app("demo")
        client = TestClient(app)

        res = client.post("/api/chaos/start", json={"preset": "unknown_preset"})
        self.assertEqual(res.status_code, 400)


if __name__ == "__main__":
    unittest.main()
