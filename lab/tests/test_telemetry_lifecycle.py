"""Telemetry belongs to an application and its current network generation."""

import asyncio
import copy
from pathlib import Path
import struct
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from fastapi.testclient import TestClient

from lab.drivers.base import EventBus
from lab.drivers.mininet_driver import MininetDriver
from lab.model import empty_project
from lab.server import create_app
from lab.telemetry.manager import TelemetryManager


def activate(driver, name="first", started=1):
    with driver.lock:
        driver.project = empty_project(name)
        driver.started_at = started


def sample(key="old-stream"):
    return {"stream_id": key, "src_ip": "192.0.2.201", "dst_ip": "192.0.2.202",
            "src_port": 1234, "dst_port": 80, "rtt_ms": 3, "delivery_rate_bps": 1000}


class TelemetryAppTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(directory.name)
        for target, path in (("lab.server.PROJECTS_DIR", root / "projects"),
                             ("lab.engines.manager.RESULTS_DIR", root / "results")):
            setting = patch(target, str(path))
            setting.start()
            self.addCleanup(setting.stop)
        self.app = self.application()
        self.manager = self.app.state.telemetry
        self.driver = self.app.state.driver
        self.client = TestClient(self.app)

    def application(self):
        app = create_app("demo")
        self.addCleanup(app.state.runs.close)
        self.addCleanup(app.state.driver.stop)
        return app

    def test_instances_are_bound_to_their_own_driver_and_bus(self):
        other = self.application()
        self.assertIsNot(self.manager, other.state.telemetry)
        self.assertIs(self.manager.driver, self.driver)
        self.assertIs(self.manager.bus, self.app.state.bus)
        self.assertIs(other.state.telemetry.driver, other.state.driver)

    def test_samples_do_not_leak_between_apps_or_prometheus_endpoints(self):
        self.client.post("/api/telemetry/simulate", json={"src_ip": "192.0.2.201", "steps": 1})
        self.assertIn("192.0.2.201", self.client.get("/metrics").text)
        other = TestClient(self.application())
        self.assertEqual(other.get("/api/telemetry/streams").json(), {"streams": []})
        self.assertNotIn("192.0.2.201", other.get("/metrics").text)
        self.assertEqual(len(other.get("/api/telemetry/pcap/download").content), 24)

    def test_stopped_network_does_not_generate_demo_streams_or_queues(self):
        self.assertEqual(self.manager.poll_once(), [])
        self.assertEqual(self.client.get("/api/telemetry/queues").json()["queues"], [])
        self.assertEqual(self.client.get("/api/telemetry/l4/streams").json(), {"streams": []})
        self.assertEqual(len(self.client.get("/api/telemetry/pcap/download").content), 24)

    def test_explicit_simulation_is_retained_and_labeled_as_model(self):
        result = self.client.post("/api/telemetry/simulate", json={"steps": 2})
        self.assertEqual(result.status_code, 200)
        streams = self.client.get("/api/telemetry/streams").json()["streams"]
        self.assertEqual(len(streams), 1)
        self.assertEqual(streams[0]["source"], "model")
        detail = self.manager.get_stream_detail(result.json()["stream_id"])
        self.assertTrue(all(row["source"] == "model" for row in detail["samples"]))

    def test_start_polling_and_shutdown_are_bound_to_application_lifespan(self):
        with self.client:
            self.assertTrue(self.manager._running)
            self.assertIsNotNone(self.manager._poll_task)
            self.assertTrue(self.client.get("/api/info").status_code == 200)
        self.assertFalse(self.manager._running)
        self.assertIsNone(self.manager._poll_task)

    def test_project_change_clears_histories_before_next_background_poll(self):
        activate(self.driver)
        self.manager.ingest_tcp_sample(sample())
        self.assertEqual(len(self.manager.get_active_streams()), 1)
        activate(self.driver, name="second", started=2)
        self.assertEqual(self.client.get("/api/telemetry/streams").json(), {"streams": []})
        self.assertEqual(self.manager.get_global_stats()["retention"]["evicted_streams"], 0)

    def test_restart_of_same_project_is_a_new_generation(self):
        activate(self.driver)
        self.manager.ingest_tcp_sample(sample())
        activate(self.driver, name="first", started=2)
        self.assertEqual(self.manager.get_active_streams(), [])

    def test_live_edits_with_same_start_time_do_not_erase_streams(self):
        activate(self.driver)
        self.manager.ingest_tcp_sample(sample())
        with self.driver.lock:
            self.driver.project = copy.deepcopy(self.driver.project)
            self.driver.project["notes"] = "edited live"
        self.assertIsNotNone(self.manager.get_stream_detail("old-stream"))

    def test_stop_clears_stream_drop_queue_sla_and_video_state(self):
        activate(self.driver)
        self.manager.poll_once()
        self.manager.ebpf_tracker.record_drop("192.0.2.1", 1, "192.0.2.2", 2)
        self.manager.sla_monitor.evaluate_stream("bad", rtt_ms=999, jitter_ms=999,
                                                 loss_pct=99, throughput_bps=1)
        self.manager.video_session.update(1000000)
        self.assertTrue(self.manager.get_active_streams())
        self.driver.stop()
        self.assertEqual(self.manager.get_active_streams(), [])
        self.assertEqual(self.manager.get_recent_drops(), [])
        self.assertEqual(self.manager.get_queues(), [])
        self.assertEqual(self.manager.get_sla_report()["total_evaluations"], 0)
        self.assertEqual(self.manager.get_video_streaming_stats()["history"], [])

    def test_real_driver_without_network_never_falls_back_to_synthetic_samples(self):
        driver = MininetDriver(EventBus())
        manager = TelemetryManager(driver)
        activate(driver)
        with patch.object(manager.tcp_collector, "simulate_sample", side_effect=AssertionError("fake real data")):
            self.assertEqual(manager.poll_once(), [])
        self.assertEqual(manager.get_active_streams(), [])

    def test_real_samples_use_kernel_source_and_node_operations_hold_driver_lock(self):
        driver = MininetDriver(EventBus())
        activate(driver)
        node = SimpleNamespace(name="h1")
        driver.net = SimpleNamespace(hosts=[node], get=lambda name: node)
        manager = TelemetryManager(driver)
        def collect(name, obj):
            self.assertTrue(driver.lock._is_owned())
            self.assertIs(obj, node)
            return [sample("real-stream")]
        with patch.object(manager.tcp_collector, "collect_live_node", side_effect=collect), \
                patch.object(manager.ebpf_tracker, "collect_kernel_drops"), \
                patch.object(manager.queue_tracker, "collect_live_net", return_value=[]), \
                patch.object(manager.tcp_collector, "simulate_sample", side_effect=AssertionError("fake real data")):
            rows = manager.poll_once()
        self.assertEqual(rows[0]["source"], "kernel")
        self.assertEqual(manager.get_active_streams()[0]["source"], "kernel")

    def test_websocket_initial_state_is_application_scoped(self):
        self.manager.ingest_tcp_sample(sample())
        other = self.application()
        with self.client, TestClient(other) as second:
            with self.client.websocket_connect("/ws/telemetry") as ws:
                self.assertEqual(len(ws.receive_json()["streams"]), 1)
            with second.websocket_connect("/ws/telemetry") as ws:
                self.assertEqual(ws.receive_json(), {"type": "init", "streams": []})
        self.assertEqual(len(self.manager._subscribers), 0)
        self.assertEqual(len(other.state.telemetry._subscribers), 0)

    def test_empty_or_missing_stream_pcap_and_limit_validation(self):
        self.assertEqual(len(self.client.get("/api/telemetry/pcap/download").content), 24)
        self.assertEqual(self.client.get("/api/telemetry/pcap/download", params={"stream_id": "missing"}).status_code, 404)
        for limit in (0, -1, 1001):
            with self.subTest(limit=limit):
                self.assertEqual(self.client.get("/api/telemetry/pcap/download", params={"limit": limit}).status_code, 422)

    def test_bulk_pcap_limit_applies_to_all_reconstructed_streams_together(self):
        for key in ("one", "two", "three"):
            self.manager.ingest_tcp_sample(sample(key))
        data = self.client.get("/api/telemetry/pcap/download", params={"limit": 2}).content
        offset, records = 24, 0
        endian = ">" if data[:4] == b"\xa1\xb2\xc3\xd4" else "<"
        while offset < len(data):
            size = struct.unpack_from(endian + "I", data, offset + 8)[0]
            offset += 16 + size
            records += 1
        self.assertEqual(offset, len(data))
        self.assertEqual(records, 2)

    def test_shutdown_waits_for_collection_before_stopping_driver(self):
        entered, release, finished = threading.Event(), threading.Event(), threading.Event()
        def poll():
            entered.set()
            release.wait(timeout=5)
            finished.set()
            return []
        def stop():
            self.assertTrue(finished.is_set(), "driver stopped while collector was still using it")
        with patch.object(self.manager, "poll_once", side_effect=poll), patch.object(self.driver, "stop", side_effect=stop):
            try:
                with self.client:
                    self.assertTrue(entered.wait(timeout=2))
                    release.set()
            finally:
                release.set()
        self.assertIsNone(self.manager._poll_task)


class AsyncPollingTests(unittest.IsolatedAsyncioTestCase):
    async def test_blocking_collector_runs_off_loop_and_close_waits_for_completion(self):
        manager = TelemetryManager()
        entered, release, finished = threading.Event(), threading.Event(), threading.Event()
        worker_thread = []
        def poll():
            worker_thread.append(threading.get_ident())
            entered.set()
            release.wait(timeout=5)
            finished.set()
            return []
        with patch.object(manager, "poll_once", side_effect=poll):
            try:
                manager.start_polling(asyncio.get_running_loop())
                self.assertTrue(await asyncio.to_thread(entered.wait, 2))
                self.assertNotEqual(worker_thread[0], threading.get_ident())
                closing = asyncio.create_task(manager.aclose())
                await asyncio.sleep(0.02)
                self.assertFalse(closing.done())
                release.set()
                await asyncio.wait_for(closing, timeout=2)
                self.assertTrue(finished.is_set())
                self.assertIsNone(manager._poll_task)
                self.assertFalse(manager._running)
            finally:
                release.set()
                await manager.aclose()

    async def test_start_is_idempotent_and_closed_manager_can_restart(self):
        manager = TelemetryManager()
        with patch.object(manager, "poll_once", return_value=[]):
            manager.start_polling(asyncio.get_running_loop())
            task = manager._poll_task
            manager.start_polling(asyncio.get_running_loop())
            self.assertIs(manager._poll_task, task)
            await manager.aclose()
            manager.start_polling(asyncio.get_running_loop())
            self.assertIsNotNone(manager._poll_task)
            self.assertIsNot(manager._poll_task, task)
            await manager.aclose()
            await manager.aclose()

    async def test_poll_error_does_not_kill_following_poll_or_shutdown(self):
        manager = TelemetryManager()
        recovered = threading.Event()
        calls = []
        def poll():
            calls.append(1)
            if len(calls) == 1:
                raise OSError("temporary namespace failure")
            recovered.set()
            return []
        with patch.object(manager, "poll_once", side_effect=poll):
            try:
                manager.start_polling(asyncio.get_running_loop())
                self.assertTrue(await asyncio.to_thread(recovered.wait, 3))
            finally:
                await manager.aclose()
        self.assertGreaterEqual(len(calls), 2)


if __name__ == "__main__":
    unittest.main()
