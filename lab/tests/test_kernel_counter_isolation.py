"""Kernel netstat counters belong to one namespace, never to a polling order."""

from concurrent.futures import ThreadPoolExecutor
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from lab.telemetry.ebpf_tracker import EBPFTracker
from lab.telemetry.manager import TelemetryManager


class KernelCounterTests(unittest.TestCase):
    def setUp(self):
        self.tracker = EBPFTracker()
        self.reader = patch.object(self.tracker, "_read_netstat")
        self.read = self.reader.start()
        self.addCleanup(self.reader.stop)

    def collect(self, node="h1", *, timeouts=None, retrans=None, obj=None):
        values = {}
        if timeouts is not None:
            values["TCPTimeouts"] = timeouts
        if retrans is not None:
            values["TCPFastRetrans"] = retrans
        self.read.return_value = values
        return self.tracker.collect_kernel_drops(obj, node)

    def test_unchanged_hosts_with_different_totals_never_fabricate_events(self):
        for _ in range(3):
            self.assertEqual(self.collect("h1", timeouts=1, retrans=2), [])
            self.assertEqual(self.collect("h2", timeouts=100, retrans=500), [])
        self.assertEqual(self.tracker.get_recent_drops(), [])

    def test_growth_reports_only_that_nodes_exact_delta(self):
        self.collect("h1", timeouts=2, retrans=3)
        self.collect("h2", timeouts=500, retrans=1000)
        events = self.collect("h1", timeouts=7, retrans=10)
        self.assertEqual(len(events), 2)
        self.assertEqual([(e["node"], e["counter"], e["count"]) for e in events],
                         [("h1", "TCPTimeouts", 5), ("h1", "TCPFastRetrans", 7)])
        self.assertEqual([e["event_type"] for e in events], ["tcp_timeout", "tcp_retransmit"])
        self.assertTrue(all(e["source"] == "proc_netstat" for e in events))
        self.assertTrue(all(e["drop_reason"] is None for e in events))
        self.assertTrue(all(e["src_ip"] == "0.0.0.0" and e["src_port"] == 0 for e in events))
        self.assertEqual(self.collect("h2", timeouts=500, retrans=1000), [])

    def test_first_observation_is_baseline_even_when_counters_are_large(self):
        self.assertEqual(self.collect(timeouts=10**9, retrans=10**8), [])
        self.assertEqual(self.collect(timeouts=10**9, retrans=10**8), [])

    def test_counter_reset_rebases_without_negative_or_spurious_growth(self):
        self.collect(timeouts=100, retrans=300)
        self.assertEqual(self.collect(timeouts=1, retrans=2), [])
        events = self.collect(timeouts=3, retrans=5)
        self.assertEqual([e["count"] for e in events], [2, 3])

    def test_failed_read_does_not_erase_previous_baseline(self):
        self.collect(timeouts=100, retrans=20)
        self.assertEqual(self.collect(), [])
        self.assertEqual(self.collect(timeouts=100, retrans=20), [])
        events = self.collect(timeouts=101, retrans=20)
        self.assertEqual(events[0]["count"], 1)

    def test_partial_reads_keep_missing_counters_instead_of_assuming_zero(self):
        self.collect(timeouts=10, retrans=20)
        self.assertEqual(self.collect(timeouts=10), [])
        events = self.collect(timeouts=10, retrans=21)
        self.assertEqual(len(events), 1)
        self.assertEqual(events[0]["counter"], "TCPFastRetrans")
        self.assertEqual(events[0]["count"], 1)

    def test_newly_discovered_counter_establishes_its_own_baseline(self):
        self.collect(timeouts=10)
        self.assertEqual(self.collect(timeouts=10, retrans=100), [])
        self.assertEqual(self.collect(timeouts=10, retrans=101)[0]["count"], 1)

    def test_recreated_node_with_same_name_starts_fresh(self):
        first = SimpleNamespace(pid=111)
        second = SimpleNamespace(pid=222)
        self.collect(timeouts=1, obj=first)
        self.assertEqual(self.collect(timeouts=100, obj=second), [])
        events = self.collect(timeouts=101, obj=second)
        self.assertEqual(events[0]["count"], 1)

    def test_pid_change_on_existing_node_also_rebases(self):
        node = SimpleNamespace(pid=111)
        self.collect(timeouts=10, obj=node)
        node.pid = 222
        self.assertEqual(self.collect(timeouts=100, obj=node), [])
        self.assertEqual(self.collect(timeouts=101, obj=node)[0]["count"], 1)

    def test_invalid_counter_values_never_replace_valid_baseline(self):
        self.collect(timeouts=10, retrans=20)
        for invalid in (-1, True, "999", 10.5):
            with self.subTest(invalid=invalid):
                self.assertEqual(self.collect(timeouts=invalid, retrans=20), [])
        self.assertEqual(self.collect(timeouts=11, retrans=20)[0]["count"], 1)

    def test_capacity_bounds_node_cache_and_evicted_node_restarts_with_baseline(self):
        tracker = EBPFTracker(max_nodes=2)
        with patch.object(tracker, "_read_netstat", return_value={"TCPTimeouts": 1}):
            for name in ("h1", "h2", "h1", "h3"):
                self.assertEqual(tracker.collect_kernel_drops(node_name=name), [])
            self.assertEqual(set(tracker._last_netstat), {"h1", "h3"})
        with patch.object(tracker, "_read_netstat", return_value={"TCPTimeouts": 100}):
            self.assertEqual(tracker.collect_kernel_drops(node_name="h2"), [])
        self.assertEqual(len(tracker._last_netstat), 2)

    def test_reset_clears_history_and_baselines_but_keeps_callbacks(self):
        callback = Mock()
        self.tracker.register_callback(callback)
        self.collect(timeouts=10)
        self.collect(timeouts=11)
        self.assertEqual(callback.call_count, 1)
        self.tracker.reset()
        self.assertEqual(self.tracker.get_recent_drops(), [])
        self.assertEqual(self.collect(timeouts=100), [])
        self.collect(timeouts=101)
        self.assertEqual(callback.call_count, 2)
        self.assertEqual(self.tracker.get_recent_drops()[0]["count"], 1)

    def test_manual_records_keep_legacy_type_and_have_explicit_source(self):
        event = self.tracker.record_drop("10.0.0.1", 1000, "10.0.0.2", 80, reason="TEST")
        self.assertEqual(event.event_type, "tcp_drop")
        self.assertEqual(event.to_dict()["source"], "manual")
        self.assertEqual(event.to_dict()["count"], 1)
        self.assertIsNone(event.to_dict()["counter"])

    def test_concurrent_manual_emission_and_history_reads_are_bounded(self):
        def emit(worker):
            for i in range(200):
                self.tracker.record_retransmit("10.0.0.1", worker, "10.0.0.2", i)
                self.assertLessEqual(len(self.tracker.get_recent_drops(1000)), 500)
        with ThreadPoolExecutor(max_workers=4) as pool:
            list(pool.map(emit, range(4)))
        self.assertEqual(len(self.tracker.get_recent_drops(1000)), 500)

    def test_invalid_capacity_is_rejected(self):
        for value in (0, -1, True, "2", 1.5):
            with self.subTest(value=value), self.assertRaisesRegex(ValueError, "max_nodes"):
                EBPFTracker(max_nodes=value)

    def test_tcp_manager_reset_also_resets_kernel_counter_state(self):
        manager = TelemetryManager()
        tracker = manager.ebpf_tracker
        with patch.object(tracker, "_read_netstat", return_value={"TCPTimeouts": 10}):
            tracker.collect_kernel_drops(node_name="h1")
        tracker.record_drop("10.0.0.1", 1, "10.0.0.2", 2)
        manager.reset()
        self.assertEqual(manager.get_recent_drops(), [])
        with patch.object(tracker, "_read_netstat", return_value={"TCPTimeouts": 100}):
            self.assertEqual(tracker.collect_kernel_drops(node_name="h1"), [])


class NetstatReadTests(unittest.TestCase):
    def test_node_command_output_is_parsed_and_compared_per_node(self):
        tracker = EBPFTracker()
        first = SimpleNamespace(pid=111, cmd=Mock(return_value="TcpExt: TCPTimeouts TCPFastRetrans\nTcpExt: 1 2\n"))
        second = SimpleNamespace(pid=222, cmd=Mock(return_value="TcpExt: TCPTimeouts TCPFastRetrans\nTcpExt: 100 200\n"))
        for _ in range(2):
            self.assertEqual(tracker.collect_kernel_drops(first, "h1"), [])
            self.assertEqual(tracker.collect_kernel_drops(second, "h2"), [])
        first.cmd.return_value = "TcpExt: TCPTimeouts TCPFastRetrans\nTcpExt: 2 4\n"
        self.assertEqual([e["count"] for e in tracker.collect_kernel_drops(first, "h1")], [1, 2])

    def test_missing_node_command_never_falls_back_to_host_proc(self):
        with patch("builtins.open") as opened:
            self.assertEqual(EBPFTracker._read_netstat(SimpleNamespace()), {})
        opened.assert_not_called()

    def test_node_command_failure_or_nontext_output_is_an_empty_snapshot(self):
        for command in [Mock(side_effect=OSError("namespace disappeared")), Mock(return_value=None)]:
            with self.subTest(command=command):
                self.assertEqual(EBPFTracker._read_netstat(SimpleNamespace(cmd=command)), {})

    def test_mismatched_protocol_rows_do_not_turn_ipext_values_into_tcp_events(self):
        node = SimpleNamespace(cmd=Mock(return_value="TcpExt: TCPTimeouts TCPFastRetrans\nIpExt: 100 200\n"))
        self.assertEqual(EBPFTracker._read_netstat(node), {})


if __name__ == "__main__":
    unittest.main()
