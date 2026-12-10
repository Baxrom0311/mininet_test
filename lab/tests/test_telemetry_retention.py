"""Bound retained TCP histories without trusting producer timestamps."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch
from types import SimpleNamespace
import threading

from fastapi.testclient import TestClient

from lab.server import create_app
from lab.telemetry.manager import TelemetryManager
from lab.telemetry.prometheus_exporter import generate_metrics


class TelemetryRetentionTests(unittest.TestCase):
    def setUp(self):
        self.clock = Mock(return_value=100.0)
        self.manager = TelemetryManager(history_len=3, max_streams=2, stream_idle_timeout=10)
        self.manager._clock = self.clock

    def manager_for_app(self, driver, bus):
        self.manager.driver, self.manager.bus = driver, bus
        return self.manager

    def sample(self, key, rate=100.0, timestamp=0):
        return {"stream_id": key, "src_ip": "10.0.0.1", "dst_ip": "10.0.0.2",
                "src_port": 1234, "dst_port": 80, "rtt_ms": 1.0,
                "delivery_rate_bps": rate, "timestamp": timestamp}

    def ingest(self, key, **fields):
        self.manager.ingest_tcp_sample(self.sample(key, **fields))

    def keys(self):
        return {row["stream_id"] for row in self.manager.get_active_streams()}

    def test_capacity_drops_least_recently_received_stream(self):
        self.ingest("old")
        self.clock.return_value = 101.0
        self.ingest("refreshed")
        self.clock.return_value = 102.0
        self.ingest("new")
        self.assertEqual(self.keys(), {"refreshed", "new"})
        self.assertIsNone(self.manager.get_stream_detail("old"))
        stats = self.manager.get_global_stats()
        self.assertEqual(stats["retention"]["evicted_streams"], 1)
        self.assertEqual(stats["total_delivery_rate_bps"], 200)

    def test_refresh_preserves_active_stream_and_does_not_reset_its_history(self):
        self.ingest("hot")
        self.clock.return_value = 101.0
        self.ingest("cold")
        self.clock.return_value = 102.0
        self.ingest("hot", rate=200)
        self.clock.return_value = 103.0
        self.ingest("new")
        self.assertEqual(self.keys(), {"hot", "new"})
        detail = self.manager.get_stream_detail("hot")
        self.assertEqual([s["delivery_rate_bps"] for s in detail["samples"]], [100, 200])

    def test_very_old_and_future_producer_timestamps_do_not_control_expiry(self):
        self.ingest("past", timestamp=-1e12)
        self.ingest("future", timestamp=1e12)
        self.clock.return_value = 109.999
        self.assertEqual(self.keys(), {"past", "future"})
        self.clock.return_value = 110.0
        self.assertEqual(self.keys(), set())
        stats = self.manager.get_global_stats()
        self.assertEqual(stats["retention"]["expired_streams"], 2)
        self.assertEqual(stats["retention"]["evicted_streams"], 0)
        self.assertEqual(stats["total_history_points"], 0)
        self.assertEqual(stats["total_delivery_rate_bps"], 0)

    def test_reading_a_history_does_not_extend_its_lifetime(self):
        self.ingest("seen")
        self.clock.return_value = 109
        self.assertIsNotNone(self.manager.get_stream_detail("seen"))
        self.clock.return_value = 110
        self.assertIsNone(self.manager.get_stream_detail("seen"))

    def test_expired_histories_removed_before_capacity_eviction(self):
        self.ingest("expired")
        self.clock.return_value = 105
        self.ingest("recent")
        self.clock.return_value = 110
        self.ingest("new")
        self.assertEqual(self.keys(), {"recent", "new"})
        retention = self.manager.get_global_stats()["retention"]
        self.assertEqual(retention["expired_streams"], 1)
        self.assertEqual(retention["evicted_streams"], 0)

    def test_poll_prunes_idle_histories_even_when_no_tcp_socket_is_discovered(self):
        self.ingest("gone")
        self.clock.return_value = 111
        self.manager.driver = SimpleNamespace(name="real", project={}, started_at=None, running=True,
                                             lock=threading.RLock(), net=SimpleNamespace(hosts=[]))
        self.manager.queue_tracker = None
        self.assertEqual(self.manager.poll_once(), [])
        self.assertEqual(len(self.manager._streams), 0)

    def test_returning_stream_starts_new_history_after_eviction(self):
        self.ingest("returning", rate=10)
        self.ingest("second")
        self.ingest("third")
        self.ingest("returning", rate=999)
        self.assertEqual(self.manager.get_stream_detail("returning")["samples"],
                         [self.sample("returning", rate=999)])

    def test_per_stream_ring_buffer_limit_is_preserved(self):
        for value in range(20):
            self.ingest("hot", rate=value)
        detail = self.manager.get_stream_detail("hot")
        self.assertEqual([s["delivery_rate_bps"] for s in detail["samples"]], [17, 18, 19])
        self.assertEqual(self.manager.get_global_stats()["total_history_points"], 3)

    def test_reset_clears_histories_and_retention_counters(self):
        for key in ("one", "two", "three"):
            self.ingest(key)
        self.clock.return_value = 111
        self.manager.get_active_streams()
        self.manager.reset()
        self.assertEqual(self.keys(), set())
        self.assertEqual(self.manager.get_global_stats()["retention"], {
            "max_streams": 2, "idle_timeout_seconds": 10.0, "retained_streams": 0,
            "expired_streams": 0, "evicted_streams": 0})
        self.ingest("fresh")
        self.assertEqual(self.keys(), {"fresh"})

    def test_long_running_churn_and_concurrent_reads_remain_bounded(self):
        self.manager = TelemetryManager(history_len=3, max_streams=16)
        self.manager._clock = self.clock

        def churn(worker):
            for index in range(100):
                key = f"worker{worker}-{index}"
                for point in range(4):
                    self.ingest(key, rate=point)
                snapshot = self.manager.get_global_stats()
                self.assertLessEqual(snapshot["active_streams_count"], 16)
                self.assertLessEqual(snapshot["total_history_points"], 48)
                self.manager.get_stream_detail(key)

        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(churn, range(4)))
        stats = self.manager.get_global_stats()
        self.assertEqual(stats["active_streams_count"], 16)
        self.assertGreater(stats["retention"]["evicted_streams"], 0)

    def test_invalid_limits_fail_before_collectors_are_created(self):
        for name, values in [("history_len", [0, -1, True, 1.5, "2"]),
                             ("max_streams", [0, -1, True, 1.5, "2"]),
                             ("stream_idle_timeout", [0, -1, True, "2", float("nan"), float("inf")])]:
            for value in values:
                with self.subTest(name=name, value=value), patch("lab.telemetry.manager.TCPInfoCollector") as collector:
                    with self.assertRaisesRegex(ValueError, name):
                        TelemetryManager(**{name: value})
                    collector.assert_not_called()

    def test_bulk_pcap_export_does_not_read_expired_private_histories(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch("lab.server.PROJECTS_DIR", str(Path(directory) / "projects")), \
                patch("lab.engines.manager.RESULTS_DIR", str(Path(directory) / "results")), \
                patch("lab.telemetry.manager.TelemetryManager", side_effect=self.manager_for_app):
            with TestClient(create_app("demo")) as client:
                self.ingest("gone")
                self.clock.return_value = 110
                response = client.get("/api/telemetry/pcap/download")
                self.assertEqual(response.status_code, 200)
                self.assertEqual(len(response.content), 24)
                self.assertNotIn(b"NetLab Frame gone", response.content)
                self.assertEqual(len(self.manager._streams), 0)

    def test_api_and_prometheus_stop_returning_expired_histories(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch("lab.server.PROJECTS_DIR", str(Path(directory) / "projects")), \
                patch("lab.engines.manager.RESULTS_DIR", str(Path(directory) / "results")), \
                patch("lab.telemetry.manager.TelemetryManager", side_effect=self.manager_for_app):
            with TestClient(create_app("demo")) as client:
                self.ingest("expired")
                self.assertEqual(len(client.get("/api/telemetry/streams").json()["streams"]), 1)
                self.assertIn('stream="expired"', generate_metrics(telemetry=self.manager))
                self.clock.return_value = 110
                self.assertEqual(client.get("/api/telemetry/l4/streams").json(), {"streams": []})
                self.assertEqual(client.get("/api/telemetry/stream/expired").status_code, 404)
                response = client.get("/api/telemetry/l4/stats")
                self.assertEqual(response.status_code, 200)
                stats = response.json()
                self.assertEqual(stats["active_streams_count"], 0)
                self.assertEqual(stats["retention"]["expired_streams"], 1)
                text = generate_metrics(telemetry=self.manager)
                self.assertIn("netlab_tcp_active_connections 0", text)
                self.assertNotIn('stream="expired"', text)


if __name__ == "__main__":
    unittest.main()
