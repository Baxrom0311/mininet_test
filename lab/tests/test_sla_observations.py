"""SLA cannot infer unmeasured loss/jitter or claim success without coverage."""

import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from fastapi.testclient import TestClient
from lab.server import create_app
from lab.telemetry.manager import TelemetryManager
from lab.telemetry.opnet_workloads import SLAMonitor, SLARule, generate_latex_report
from lab.telemetry.tcp_info_collector import TCPInfoCollector


GOOD = dict(rtt_ms=10, jitter_ms=1, loss_pct=0, throughput_bps=2000000)


class SLAObservationTests(unittest.TestCase):
    def setUp(self):
        self.monitor = SLAMonitor()

    def test_empty_monitor_has_no_compliance_percentage(self):
        summary = self.monitor.get_summary()
        self.assertIsNone(summary["compliance_pct"])
        self.assertIsNone(summary["observed_compliance_pct"])
        self.assertEqual(summary["coverage_status"], "no_data")
        self.assertEqual(summary["total_evaluations"], 0)

    def test_missing_metrics_do_not_become_zero_or_a_complete_pass(self):
        self.assertEqual(self.monitor.evaluate_stream("partial", rtt_ms=10, source="kernel"), [])
        summary = self.monitor.get_summary()
        self.assertEqual(summary["coverage_status"], "partial")
        self.assertEqual(summary["partial_evaluations"], 1)
        self.assertIsNone(summary["compliance_pct"])
        self.assertEqual(summary["observed_compliance_pct"], 100)
        self.assertEqual(summary["metric_coverage"]["jitter_ms"]["evaluations"], 0)
        self.assertEqual(summary["metric_coverage"]["loss_pct"]["evaluations"], 0)
        self.assertEqual(summary["source_evaluations"]["kernel"], 1)

    def test_complete_observation_checks_real_zero_loss_and_optional_mos(self):
        self.assertEqual(self.monitor.evaluate_stream("good", **GOOD), [])
        summary = self.monitor.get_summary()
        self.assertEqual(summary["coverage_status"], "complete")
        self.assertEqual(summary["compliance_pct"], 100)
        self.assertEqual(summary["metric_coverage"]["loss_pct"]["evaluations"], 1)
        self.assertEqual(summary["metric_coverage"]["mos"]["evaluations"], 0)

    def test_explicit_zero_throughput_is_a_violation_not_missing_data(self):
        values = {**GOOD, "throughput_bps": 0}
        violations = self.monitor.evaluate_stream("stalled", **values)
        self.assertEqual([v.metric for v in violations], ["throughput_bps"])
        self.assertEqual(self.monitor.get_summary()["compliance_pct"], 0)

    def test_partial_observations_do_not_dilute_complete_compliance(self):
        self.monitor.evaluate_stream("partial", rtt_ms=1000)
        self.monitor.evaluate_stream("complete", **GOOD)
        summary = self.monitor.get_summary()
        self.assertEqual(summary["coverage_status"], "partial")
        self.assertEqual(summary["complete_evaluations"], 1)
        self.assertEqual(summary["partial_evaluations"], 1)
        self.assertEqual(summary["compliance_pct"], 100)
        self.assertEqual(summary["observed_compliance_pct"], 50)

    def test_complete_good_and_bad_observations_produce_expected_ratio(self):
        self.monitor.evaluate_stream("good", **GOOD)
        self.monitor.evaluate_stream("bad", **{**GOOD, "loss_pct": 10})
        self.assertEqual(self.monitor.get_summary()["compliance_pct"], 50)

    def test_mos_only_evaluated_when_present(self):
        self.monitor.evaluate_stream("voice", **GOOD, mos=2, source="model")
        summary = self.monitor.get_summary()
        self.assertEqual(summary["metric_coverage"]["mos"], {"evaluations": 1, "violations": 1})
        self.assertEqual(summary["recent_violations"][0]["source"], "model")

    def test_invalid_or_missing_values_are_skipped_and_summary_stays_json_safe(self):
        invalid = (None, True, False, -1, float("nan"), float("inf"), "nan", "bad", 10**1000)
        for value in invalid:
            with self.subTest(value=value):
                self.assertEqual(self.monitor.evaluate_stream("unknown", rtt_ms=value), [])
        summary = self.monitor.get_summary()
        self.assertEqual(summary["total_evaluations"], 0)
        self.assertEqual(summary["skipped_evaluations"], len(invalid))
        json.dumps(summary, allow_nan=False)

    def test_out_of_domain_loss_and_mos_are_not_counted_as_measurements(self):
        self.monitor.evaluate_stream("invalid", loss_pct=101, mos=6)
        self.assertEqual(self.monitor.get_summary()["coverage_status"], "no_data")

    def test_numeric_strings_are_normalized_and_unknown_source_is_bounded(self):
        self.monitor.evaluate_stream("strings", **{key: str(value) for key, value in GOOD.items()}, source=[])
        self.assertEqual(self.monitor.get_summary()["compliance_pct"], 100)
        self.assertEqual(self.monitor.get_summary()["source_evaluations"]["unspecified"], 1)

    def test_total_violation_count_is_not_the_capped_recent_log_length(self):
        for index in range(150):
            self.monitor.evaluate_stream(str(index), loss_pct=10)
        summary = self.monitor.get_summary()
        self.assertEqual(summary["total_violations"], 150)
        self.assertEqual(summary["retained_violations"], 100)
        self.assertEqual(len(summary["recent_violations"]), 15)
        self.assertEqual(summary["metric_coverage"]["loss_pct"]["violations"], 150)

    def test_reset_clears_coverage_sources_and_counts_but_preserves_rule(self):
        rule = SLARule("custom", max_rtt_ms=100)
        monitor = SLAMonitor(rule)
        monitor.evaluate_stream("bad", rtt_ms=999, source="kernel")
        monitor.reset()
        summary = monitor.get_summary()
        self.assertIs(monitor.rule, rule)
        self.assertEqual(summary["total_violations"], 0)
        self.assertEqual(summary["metric_coverage"]["rtt_ms"]["evaluations"], 0)
        self.assertEqual(summary["source_evaluations"]["kernel"], 0)
        self.assertIsNone(summary["compliance_pct"])

    def test_summary_is_a_detached_snapshot(self):
        summary = self.monitor.get_summary()
        summary["metric_coverage"]["rtt_ms"]["evaluations"] = 999
        summary["source_evaluations"]["kernel"] = 999
        self.assertEqual(self.monitor.get_summary()["metric_coverage"]["rtt_ms"]["evaluations"], 0)
        self.assertEqual(self.monitor.get_summary()["source_evaluations"]["kernel"], 0)

    def test_manager_does_not_turn_retransmissions_or_rtt_variance_into_loss_or_jitter(self):
        manager = TelemetryManager()
        manager.ingest_tcp_sample({"stream_id": "kernel-flow", "source": "kernel", "rtt_ms": 100,
                                   "rttvar_ms": 300, "delivery_rate_bps": 2000000,
                                   "retrans_total": 999, "total_retrans": 999})
        summary = manager.get_sla_report()
        self.assertEqual([v["metric"] for v in summary["recent_violations"]], ["rtt_ms"])
        self.assertEqual(summary["metric_coverage"]["jitter_ms"]["evaluations"], 0)
        self.assertEqual(summary["metric_coverage"]["loss_pct"]["evaluations"], 0)
        self.assertIsNone(summary["compliance_pct"])

    def test_manager_evaluates_explicit_jitter_and_loss_with_source(self):
        manager = TelemetryManager()
        manager.ingest_tcp_sample({"stream_id": "known", "source": "model", "rtt_ms": 10,
                                   "jitter_ms": 30, "loss_pct": 5, "delivery_rate_bps": 2000000})
        summary = manager.get_sla_report()
        self.assertEqual({v["metric"] for v in summary["recent_violations"]}, {"jitter_ms", "loss_pct"})
        self.assertEqual(summary["compliance_pct"], 0)
        self.assertEqual(summary["source_evaluations"]["model"], 1)

    def test_ss_parser_defaults_are_not_observations_for_sla(self):
        collector = TCPInfoCollector()
        parsed = collector.collect_from_output("ESTAB 0 0 192.0.2.1:1000 192.0.2.2:80 cubic cwnd:10")
        self.assertEqual(parsed[0]["observed_metrics"], [])
        manager = TelemetryManager()
        manager.ingest_tcp_sample({**parsed[0], "source": "kernel"})
        self.assertEqual(manager.get_sla_report()["total_evaluations"], 0)
        self.assertIsNone(manager.get_sla_report()["compliance_pct"])

    def test_ss_observed_rtt_and_rate_do_not_imply_observed_loss(self):
        collector = TCPInfoCollector()
        parsed = collector.collect_from_output("ESTAB 0 0 192.0.2.1:1000 192.0.2.2:80 cubic rtt:5/1 delivery_rate 2Mbps retrans:1/30")
        self.assertEqual(set(parsed[0]["observed_metrics"]), {"rtt_ms", "delivery_rate_bps"})
        manager = TelemetryManager()
        manager.ingest_tcp_sample(parsed[0])
        summary = manager.get_sla_report()
        self.assertEqual(summary["coverage_status"], "partial")
        self.assertEqual(summary["total_violations"], 0)

    def test_latex_does_not_invent_a_percentage_when_not_assessed(self):
        text = generate_latex_report(sla_summary=self.monitor.get_summary())
        self.assertIn("Not assessed", text)
        self.assertNotIn("99.8", text)
        self.assertNotIn("None", text)
        self.assertNotIn("network achieved an overall SLA", text)

    def test_latex_preserves_an_available_percentage(self):
        self.monitor.evaluate_stream("good", **GOOD)
        self.monitor.evaluate_stream("bad", **{**GOOD, "loss_pct": 10})
        text = generate_latex_report(sla_summary=self.monitor.get_summary())
        self.assertIn("50.0", text)
        self.assertNotIn("Not assessed", text)

    def test_http_summary_keeps_null_and_metric_coverage(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch("lab.server.PROJECTS_DIR", str(Path(directory) / "projects")), \
                patch("lab.engines.manager.RESULTS_DIR", str(Path(directory) / "results")):
            app = create_app("demo")
            with TestClient(app) as client:
                response = client.get("/api/telemetry/l4/sla")
                self.assertIsNone(response.json()["compliance_pct"])
                self.assertEqual(response.json()["coverage_status"], "no_data")
                app.state.telemetry.ingest_tcp_sample({"stream_id": "partial", "source": "kernel", "rtt_ms": 5})
                summary = client.get("/api/telemetry/l4/sla").json()
                self.assertIsNone(summary["compliance_pct"])
                self.assertEqual(summary["coverage_status"], "partial")
                self.assertEqual(summary["metric_coverage"]["rtt_ms"]["evaluations"], 1)


if __name__ == "__main__":
    unittest.main()
