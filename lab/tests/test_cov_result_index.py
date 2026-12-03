"""Coverage tests for lab.benchmarks.result_index — synthetic I/O benchmark.

Covers: measure(), benchmark() (including edge cases and input validation),
        and fixture() / _digest() as side effects.
"""

import json
import sys
import pytest
from lab.benchmarks import result_index as ri


# ─── measure ─────────────────────────────────────────────────────────────────

class TestMeasure:
    def test_returns_dict_with_expected_keys(self):
        result = ri.measure(lambda: None, repetitions=2)
        assert "median_s" in result
        assert "samples_s" in result
        assert "full_json_reads" in result

    def test_sample_count_matches_repetitions(self):
        result = ri.measure(lambda: None, repetitions=3)
        assert len(result["samples_s"]) == 3

    def test_median_is_non_negative(self):
        result = ri.measure(lambda: None, repetitions=1)
        assert result["median_s"] >= 0.0

    def test_reads_list_length(self):
        result = ri.measure(lambda: None, repetitions=2)
        assert len(result["full_json_reads"]) == 2


# ─── benchmark validation ────────────────────────────────────────────────────

class TestBenchmarkValidation:
    def test_zero_runs_raises(self):
        with pytest.raises(ValueError, match="runs"):
            ri.benchmark(runs=0, points=10)

    def test_runs_too_high_raises(self):
        with pytest.raises(ValueError, match="runs"):
            ri.benchmark(runs=501, points=10)

    def test_zero_points_raises(self):
        with pytest.raises(ValueError, match="points"):
            ri.benchmark(runs=1, points=0)

    def test_points_too_high_raises(self):
        with pytest.raises(ValueError, match="points"):
            ri.benchmark(runs=1, points=20001)

    def test_total_product_too_high_raises(self):
        # 500 * 5000 = 2_500_000 > 2_000_000
        with pytest.raises(ValueError, match="total"):
            ri.benchmark(runs=500, points=5000)


# ─── benchmark output structure ───────────────────────────────────────────────

@pytest.fixture(scope="module")
def bench_result():
    # Small fixture so it runs fast in CI
    return ri.benchmark(runs=3, points=5)


class TestBenchmarkOutput:
    def test_kind_field(self, bench_result):
        assert "synthetic" in bench_result["kind"]

    def test_measured_at_present(self, bench_result):
        assert "measured_at" in bench_result
        assert "T" in bench_result["measured_at"]  # ISO8601

    def test_runs_field(self, bench_result):
        assert bench_result["runs"] == 3

    def test_points_per_run_field(self, bench_result):
        assert bench_result["points_per_run"] == 5

    def test_json_bytes_positive(self, bench_result):
        assert bench_result["json_bytes"] > 0

    def test_cold_index_has_median(self, bench_result):
        assert "median_s" in bench_result["cold_index"]
        assert bench_result["cold_index"]["median_s"] >= 0

    def test_warm_list_has_median(self, bench_result):
        assert "median_s" in bench_result["warm_list"]

    def test_warm_page_has_median(self, bench_result):
        assert "median_s" in bench_result["warm_page_20"]

    def test_legacy_list_has_median(self, bench_result):
        assert "median_s" in bench_result["legacy_list"]

    def test_warm_speedup_positive(self, bench_result):
        assert bench_result["warm_speedup"] > 0

    def test_runtime_dict(self, bench_result):
        assert "python" in bench_result["runtime"]
        assert "system" in bench_result["runtime"]

    def test_notes_is_list(self, bench_result):
        assert isinstance(bench_result["notes"], list)
        assert len(bench_result["notes"]) > 0

    def test_result_is_json_serializable(self, bench_result):
        # Must be able to serialise without errors
        serialized = json.dumps(bench_result)
        assert len(serialized) > 0


# ─── CLI main ────────────────────────────────────────────────────────────────

class TestMain:
    def test_main_writes_output_file_and_prints_json(self, tmp_path, monkeypatch, capsys):
        out_file = tmp_path / "bench.json"
        monkeypatch.setattr(sys, "argv", ["result_index", "--runs", "2", "--points", "4", "--output", str(out_file)])
        ri.main()
        captured = capsys.readouterr()
        parsed_stdout = json.loads(captured.out)
        parsed_file = json.loads(out_file.read_text())
        assert parsed_stdout["runs"] == 2
        assert parsed_stdout["points_per_run"] == 4
        assert parsed_file["runs"] == 2
