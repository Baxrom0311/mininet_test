"""OPNET framework slice: convergence rule, route monitor, statistic registry, collection modes,
scalar/vector export, diff, lint, failure schedules, probes, trace, seeds, effective config."""

import copy
import csv
import glob
import io
import json
import math
import os
import re
import subprocess
import unittest
import warnings
import zipfile

from fastapi.testclient import TestClient

from lab import failures
from lab.engines import analytic
from lab.engines.nodestats import RouteTracker, convergence, quiet_from_scenario
from lab.opnet import stats
from lab.opnet.framework import collect as col
from lab.opnet.framework import environment, routemon, views
from lab.opnet.framework.diff import diff_projects
from lab.opnet.framework.lint import lint
from lab.opnet.framework.probes import apply_probes, validate_probes
from lab.opnet.framework.run_hooks import finalize_run
from lab.opnet.framework.schedules import resolve
from lab.opnet.framework.seeds import entity_rng, seed_record
from lab.opnet.framework.trace import first_divergence, trace_digest
from lab.report_export import csv_bundle
from lab.server import create_app

LAB = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def example(name):
    with open(os.path.join(LAB, "examples", name + ".json")) as f:
        return json.load(f)


def rev(t, dev, added=(), removed=()):
    return {"t": t, "dev": dev, "added": list(added), "removed": list(removed)}


class ConvergenceRuleTests(unittest.TestCase):
    EVENTS = [{"t": 10, "action": "link_down", "link": "l4"}]
    ROUTES = [rev(10.5, "r1", ["a"], ["b"]), rev(11.0, "r2", [], ["c"]), rev(12.2, "r1", ["d"])]

    def test_activity_first_change_and_per_router(self):
        c = convergence(self.EVENTS, self.ROUTES, 30, quiet_s=1.0, source="analytic")[0]
        self.assertEqual((c["trigger_t"], c["first_change_s"], c["converged_s"]), (10.0, 0.5, 2.2))
        self.assertEqual((c["activity"], c["route_changes"]), (3, 4))
        self.assertEqual((c["first_burst_s"], c["late_changes"]), (1.0, 1))
        self.assertTrue(c["settled"])
        self.assertEqual(c["source"], "analytic")
        self.assertEqual(c["per_router"]["r1"], {"first_change_s": 0.5, "converged_s": 2.2, "activity": 2})
        self.assertEqual(c["per_router"]["r2"], {"first_change_s": 1.0, "converged_s": 1.0, "activity": 1})
        self.assertEqual(c["devices"], ["r1", "r2"])

    def test_quiet_period_required_before_declaring_settled(self):
        c = convergence(self.EVENTS, self.ROUTES, 12.5, quiet_s=1.0)[0]
        self.assertFalse(c["settled"])          # 0.3 s of silence < 1 s quiet period
        self.assertTrue(convergence(self.EVENTS, self.ROUTES, 12.5, quiet_s=0.2)[0]["settled"])

    def test_wide_quiet_period_merges_waves(self):
        c = convergence(self.EVENTS, self.ROUTES, 30, quiet_s=2.0)[0]
        self.assertEqual((c["first_burst_s"], c["late_changes"]), (2.2, 0))

    def test_no_change_and_window_split(self):
        events = self.EVENTS + [{"t": 20, "action": "link_up", "link": "l4"}]
        out = convergence(events, self.ROUTES, 30)
        self.assertEqual(out[1]["converged_s"], None)
        self.assertEqual(out[1]["activity"], 0)
        self.assertEqual(out[0]["converged_s"], 2.2)

    def test_quiet_from_scenario(self):
        self.assertEqual(quiet_from_scenario({}), 1.0)
        self.assertEqual(quiet_from_scenario({"convergence_quiet_s": 2.5}), 2.5)
        self.assertEqual(quiet_from_scenario({"convergence_quiet_s": -1}), 1.0)
        self.assertEqual(quiet_from_scenario({"convergence_quiet_s": "x"}), 1.0)

    def test_analytic_engine_reports_new_fields(self):
        project = example("rip_ring")
        sc = copy.deepcopy(next(iter(project["scenarios"].values())))
        sc["events"] = [{"t": 5, "action": "link_down", "link": next(iter(project["links"]))}]
        res = analytic.run(project, sc)
        for c in res["convergence"]:
            self.assertEqual(c["source"], "analytic")
            self.assertIn("per_router", c)
            self.assertIn("activity", c)


class RouteMonitorTests(unittest.TestCase):
    SAMPLE = """[2026-11-11T12:00:00.123456] 10.0.2.0/24 via 10.0.12.2 dev r1-eth2 proto ospf metric 20
Timestamp: Wed Nov 11 12:00:00 2026 123456 usec
[2026-11-11T12:00:01.000001]Deleted 10.0.3.0/24 via 10.0.12.2 dev r1-eth2 proto ospf metric 20
default via 10.0.1.254 dev r1-eth1
local 10.0.1.1 dev r1-eth1 table local proto kernel scope host src 10.0.1.1

broadcast 10.0.1.255 dev r1-eth1 table local
"""

    def test_parser_on_captured_sample(self):
        kinds = [routemon.parse_monitor_line(x) for x in self.SAMPLE.splitlines()]
        self.assertEqual(kinds, ["add", None, "del", "add", None, None, None])

    def test_monitor_triggers_subsecond_updates(self):
        clock = iter([10.137, 10.4216])
        tracker = RouteTracker()
        tables = {7: [{"a"}, {"a"}, {"a", "b"}, {"a", "b"}]}
        reads = []

        def read(pid):
            reads.append(pid)
            return tables[pid][len(reads) - 1]
        mon = routemon.RouteMonitor(tracker, read, clock=lambda: next(clock))
        mon.baseline("r1", 7)                     # baseline is stamped t=0
        captured = {}

        class FakeProc:
            def poll(self):
                return None
        started = mon.attach("r1", 7, lambda argv: (captured.update(argv=argv), FakeProc())[1],
                             lambda proc, fn: captured.update(fn=fn))
        self.assertTrue(started)
        self.assertEqual(captured["argv"][:3], ["mnexec", "-a", "7"])
        self.assertEqual(captured["argv"][3:], routemon.MONITOR_ARGV)
        captured["fn"]("[x] 10.0.9.0/24 via 1.1.1.1 dev r1-eth1")    # table unchanged: no event
        captured["fn"]("[x] 10.0.9.0/24 via 1.1.1.1 dev r1-eth1")    # change visible at t=10.4216
        captured["fn"]("")                                           # ignored
        self.assertEqual(mon.triggers, 2)
        self.assertEqual(tracker.events, [{"t": 10.422, "dev": "r1", "added": ["b"], "removed": []}])
        self.assertEqual(mon.summary(), {"mode": "ip-monitor", "triggers": 2})

    def test_failed_monitor_falls_back_to_polling(self):
        mon = routemon.RouteMonitor(RouteTracker(), lambda pid: set())

        def boom(argv):
            raise OSError("no mnexec")
        self.assertFalse(mon.attach("r1", 1, boom, lambda p, f: None))
        self.assertEqual(mon.summary()["mode"], "poll")

        class Dead:
            def poll(self):
                return 2
        mon.attach("r1", 1, lambda argv: Dead(), lambda p, f: None)
        self.assertEqual(mon.summary()["mode"], "poll")


class RegistryTests(unittest.TestCase):
    def test_unique_ids_and_units(self):
        items = stats.all_stats()
        self.assertEqual(len({s.id for s in items}), len(items))
        for s in items:
            self.assertTrue(s.unit and s.group and s.name and s.scope in stats.SCOPES, s)
            self.assertEqual(s.id, f"{s.group}.{s.name}")

    def test_every_prometheus_metric_is_registered(self):
        with open(os.path.join(LAB, "telemetry", "prometheus_exporter.py")) as f:
            names = set(re.findall(r'register_metric\(\s*"(netlab_[a-z0-9_]+)"', f.read()))
        self.assertGreaterEqual(len(names), 20)
        missing = sorted(n for n in names if stats.by_prom_name(n) is None)
        self.assertEqual(missing, [], f"register these in lab/opnet/builtin_stats.py: {missing}")

    def test_register_is_idempotent_and_conflicts_raise(self):
        a = stats.register("Test", "Thing", "x", "node", result_key="nodes.__t1")
        self.assertIs(stats.register("Test", "Thing", "x", "node", result_key="nodes.__t1"), a)
        with self.assertRaises(ValueError):
            stats.register("Test", "Thing", "y", "node", result_key="nodes.__t1")
        with self.assertRaises(ValueError):
            stats.register("Test", "Other", "x", "node", result_key="nodes.__t1")
        with self.assertRaises(ValueError):
            stats.register("Test", "Bad", "x", "universe")
        with self.assertRaises(ValueError):
            stats.register("Test", "Bad", "x", "node", source="guess")

    def test_result_keys_cover_exported_series(self):
        for key in ("flows.thr_bps", "links.util", "nodes.routes", "convergence.converged_s"):
            self.assertIsNotNone(stats.by_result_key(key), key)
        self.assertEqual(stats.get("Routing.Convergence Duration").unit, "s")
        self.assertEqual(stats.get("Flow.Voice MOS").source, "analytic")


class CollectTests(unittest.TestCase):
    PTS = [(1, 1.0), (2, 2.0), (3, 3.0), (4, 4.0), (5, 10.0)]

    def test_modes(self):
        self.assertEqual(col.collect(self.PTS), [(float(t), v) for t, v in self.PTS])
        self.assertEqual(col.collect(self.PTS, "sample", count=2), [(2.0, 2.0), (4.0, 4.0)])
        self.assertEqual(col.collect(self.PTS, "sample", every=2), [(2.0, 2.0), (4.0, 4.0)])
        self.assertEqual(col.collect(self.PTS, start=2, stop=4), [(2.0, 2.0), (3.0, 3.0)])

    def test_buckets(self):
        b = lambda fn: col.collect(self.PTS, "bucket", width=2, fn=fn)  # noqa: E731
        self.assertEqual(b("sum"), [(2.0, 1.0), (4.0, 5.0), (6.0, 14.0)])   # buckets [0,2) [2,4) [4,6)
        self.assertEqual(b("avg"), [(2.0, 1.0), (4.0, 2.5), (6.0, 7.0)])
        self.assertEqual(b("min"), [(2.0, 1.0), (4.0, 2.0), (6.0, 4.0)])
        self.assertEqual(b("max"), [(2.0, 1.0), (4.0, 3.0), (6.0, 10.0)])
        self.assertEqual(b("count"), [(2.0, 1), (4.0, 2), (6.0, 2)])

    def test_invalid(self):
        for kw in ({"mode": "nope"}, {"mode": "bucket"}, {"mode": "bucket", "width": 1, "fn": "median"},
                   {"mode": "sample"}):
            with self.assertRaises(ValueError):
                col.collect(self.PTS, **kw)

    def test_summarize_hand_computed(self):
        s = col.summarize([1, 2, 3, 4])
        self.assertEqual((s["n"], s["min"], s["max"], s["first"], s["last"], s["mean"]), (4, 1, 4, 1, 4, 2.5))
        self.assertAlmostEqual(s["std"], math.sqrt(5 / 3))
        self.assertIsNone(col.summarize([None, float("nan")]))
        self.assertEqual(col.summarize([5])["std"], 0.0)


def fixture_run():
    return {"run_id": "r1", "engine": "analytic", "duration": 4,
            "flows": {"f": {"type": "udp", "src": "a", "dst": "b", "summary": {},
                            "series": [{"t": i, "thr_bps": v, "delay_ms": 1.0} for i, v in enumerate([1, 2, 3, 4], 1)]}},
            "links": {"l1": [{"t": 1, "util": 0.5, "ab_bps": 10}, {"t": 2, "util": 0.7, "ab_bps": 20}]},
            "nodes": {}, "route_events": [rev(2.5, "r1", ["x"])],
            "events": [{"t": 2, "action": "link_down", "link": "l1"}],
            "convergence": convergence([{"t": 2, "action": "link_down", "link": "l1"}], [rev(2.5, "r1", ["x"])], 4,
                                       source="analytic")}


class ExportTests(unittest.TestCase):
    def read(self, runs=None):
        z = zipfile.ZipFile(io.BytesIO(csv_bundle(runs or [fixture_run()])))
        return z, {n: list(csv.reader(io.StringIO(z.read(n).decode()))) for n in z.namelist() if n.endswith(".csv")}

    def test_summary_scalars(self):
        _z, files = self.read()
        header, rows = files["summary.csv"][0], files["summary.csv"][1:]
        self.assertEqual(header, ["run_id", "scope", "object", "statistic", "unit", "source", "n", "min", "max",
                                  "first", "last", "mean", "std"])
        row = next(r for r in rows if r[3] == "Flow.Throughput")
        self.assertEqual(row[:3], ["r1", "flow", "f"])
        self.assertEqual(row[4], "bit/s")
        self.assertEqual([float(x) for x in row[6:]][:6], [4, 1, 4, 1, 4, 2.5])
        self.assertAlmostEqual(float(row[12]), math.sqrt(5 / 3))
        link = next(r for r in rows if r[3] == "Link.Utilization")
        self.assertAlmostEqual(float(link[11]), 0.6)
        conv = next(r for r in rows if r[3] == "Routing.Convergence Duration")
        self.assertEqual((conv[1], float(conv[11])), ("network", 0.5))

    def test_vectors_and_router_split_and_convergence_header(self):
        _z, files = self.read()
        vec = files["vectors.csv"]
        self.assertEqual(vec[0], ["run_id", "scope", "object", "statistic", "unit", "t", "value"])
        self.assertEqual(sum(1 for r in vec[1:] if r[3] == "Flow.Throughput"), 4)
        cv = files["convergence.csv"]
        self.assertEqual(cv[0][:6], ["run_id", "t", "action", "target", "converged_s", "devices"])   # old prefix kept
        self.assertIn("first_change_s", cv[0])
        self.assertEqual(files["convergence_routers.csv"][1][4], "r1")


class DiffTests(unittest.TestCase):
    def test_single_link_bandwidth_change(self):
        a = example("ospf_lab")
        b = copy.deepcopy(a)
        b["links"]["l4"]["params"]["bw"] = 77
        d = diff_projects(a, b)
        self.assertEqual([c["path"] for c in d["changes"]], ["/links/l4/params/bw"])
        self.assertEqual(d["links"]["changed"], ["l4"])
        self.assertFalse(d["identical"])
        self.assertTrue(diff_projects(a, copy.deepcopy(a))["identical"])

    def test_startup_lines_layout_and_scenario(self):
        a = example("ospf_lab")
        b = copy.deepcopy(a)
        b["devices"]["r1"]["x"] += 50
        self.assertTrue(diff_projects(a, b)["identical"])
        self.assertFalse(diff_projects(a, b, include_layout=True)["identical"])
        b["devices"]["r1"]["config"]["startup"] = b["devices"]["r1"]["config"]["startup"].replace("dead-interval 4", "dead-interval 8")
        b["devices"].pop("pc1")
        d = diff_projects(a, b, a["scenarios"]["asosiy"], a["scenarios"]["uzilish"])
        self.assertIn("r1", d["startup"])
        self.assertTrue(any(l.startswith("+") and "dead-interval 8" in l for l in d["startup"]["r1"]))
        self.assertEqual(d["devices"]["removed"], ["pc1"])
        self.assertTrue(any(c["path"].startswith("/events") for c in d["scenario"]["changes"]))


class LintTests(unittest.TestCase):
    @staticmethod
    def proj(**cfg):
        def router(i, ip, startup="", daemons=("ospfd",)):
            return {"id": i, "type": "router", "config": {"daemons": list(daemons),
                    "interfaces": {f"r{i}-eth1": {"ip": ip}}, "startup": startup}}
        return {"devices": {"r1": router(1, "10.0.0.1/30"), "r2": router(2, "10.0.0.2/30")},
                "links": {"l1": {"a": {"dev": "r1", "port": 1}, "b": {"dev": "r2", "port": 1}, "params": {}}}}

    def rules(self, p, sc=None):
        return sorted(f["rule"] for f in lint(p, sc)["findings"])

    def test_clean_examples_and_score(self):
        r = lint(example("ospf_lab"))
        self.assertEqual((r["score"], r["findings"]), (100, []))
        for path in glob.glob(os.path.join(LAB, "examples", "*.json")):
            with open(path) as f:
                p = json.load(f)
            res = lint(p, next(iter((p.get("scenarios") or {}).values()), None))
            self.assertEqual(res["counts"]["error"], 0, (path, res["findings"]))

    def test_duplicate_ip_and_overlap(self):
        p = self.proj()
        p["devices"]["r2"]["config"]["interfaces"]["r2-eth1"]["ip"] = "10.0.0.1/30"
        self.assertIn("duplicate_ip", self.rules(p))
        p["devices"]["r2"]["config"]["interfaces"]["r2-eth1"]["ip"] = "10.0.0.5/24"
        self.assertEqual(self.rules(p).count("overlapping_subnet"), 1)

    def test_ospf_rules(self):
        t = lambda h, d: f"interface r{{i}}-eth1\n ip ospf hello-interval {h}\n ip ospf dead-interval {d}\n!\nrouter ospf\n ospf router-id 1.1.1.{{i}}\n network 10.0.0.0/30 area 0\n"  # noqa: E731
        p = self.proj()
        p["devices"]["r1"]["config"]["startup"] = t(1, 4).format(i=1)
        p["devices"]["r2"]["config"]["startup"] = t(2, 8).format(i=2)
        self.assertEqual(self.rules(p).count("ospf_timer_mismatch"), 2)
        p["devices"]["r2"]["config"]["startup"] = t(1, 4).format(i=2)
        self.assertEqual(self.rules(p), [])
        p["devices"]["r1"]["config"]["startup"] = t(5, 10).format(i=1)
        p["devices"]["r2"]["config"]["startup"] = t(5, 10).format(i=2)
        self.assertEqual(self.rules(p), ["ospf_dead_lt_3x_hello"] * 2)
        p["devices"]["r1"]["config"]["startup"] = "router ospf\n network 10.0.0.0/30 area 0\n"
        self.assertIn("missing_router_id", self.rules(p))
        p["devices"]["r1"]["config"]["startup"] = "router ospf\n ospf router-id 1.1.1.1\n network 10.0.0.0/30 area 1\n"
        p["devices"]["r2"]["config"]["startup"] = "router ospf\n ospf router-id 1.1.1.2\n network 10.0.0.0/30 area 1\n"
        self.assertIn("ospf_no_backbone", self.rules(p))

    def test_mtu_no_routing_and_unreachable_flow(self):
        p = self.proj()
        p["devices"]["r1"]["config"]["interfaces"]["r1-eth1"]["mtu"] = 1500
        p["devices"]["r2"]["config"]["interfaces"]["r2-eth1"]["mtu"] = 9000
        self.assertIn("mtu_mismatch", self.rules(p))
        p["devices"]["r2"]["config"].update(daemons=[], startup="")
        self.assertIn("link_no_routing", self.rules(p))
        p["links"]["l1"]["up"] = False
        sc = {"apps": [{"src": "r1", "dst": "r2"}]}
        self.assertIn("unreachable_flow", self.rules(p, sc))

    def test_score_penalties(self):
        p = self.proj()
        p["devices"]["r2"]["config"]["interfaces"]["r2-eth1"]["ip"] = "10.0.0.1/30"
        r = lint(p)
        self.assertEqual(r["score"], 100 - 15 * r["counts"]["error"] - 5 * r["counts"]["warning"] - r["counts"]["info"])


class ScheduleTests(unittest.TestCase):
    def project(self):
        p = example("ospf_lab")
        p["failure_schedules"] = {"cut": {"objects": [{"link": "l4", "fail_t": 10, "recover_t": 16},
                                                      {"device": "r2", "fail_t": 20}]}}
        p["scenarios"]["a"] = {"duration": 30, "apps": [], "failure_schedule": "cut"}
        p["scenarios"]["b"] = {"duration": 30, "apps": [], "failures": {"ref": "cut"}}
        return p

    def test_two_scenarios_expand_identically(self):
        p = self.project()
        ea = failures.expand(p, p["scenarios"]["a"])["events"]
        eb = failures.expand(p, p["scenarios"]["b"])["events"]
        self.assertEqual(ea, eb)
        self.assertEqual([(e["t"], e["action"], e["link"]) for e in ea][:2], [(10, "link_down", "l4"), (16, "link_up", "l4")])
        r2_links = {l for l, v in p["links"].items() if "r2" in (v["a"]["dev"], v["b"]["dev"])}
        self.assertEqual({e["link"] for e in ea if e["t"] == 20}, r2_links)
        self.assertTrue(all(e["source"] == "schedule" and e["cause"] == ["cut"] for e in ea))

    def test_unknown_ref_and_bad_object(self):
        p = self.project()
        p["scenarios"]["a"]["failure_schedule"] = "nope"
        self.assertTrue(any("nope" in e for e in failures.validate(p, p["scenarios"]["a"])))
        with self.assertRaises(ValueError):
            failures.expand(p, p["scenarios"]["a"])
        p["failure_schedules"]["cut"]["objects"][0]["recover_t"] = 5
        p["scenarios"]["a"]["failure_schedule"] = "cut"
        self.assertTrue(failures.validate(p, p["scenarios"]["a"]))
        p["failure_schedules"]["cut"]["objects"] = [{"link": "zz", "fail_t": 1}]
        self.assertTrue(failures.validate(p, p["scenarios"]["a"]))

    def test_inline_form_unchanged_and_mtbf_spec(self):
        p = self.project()
        inline = {"duration": 30, "failures": {"seed": 3, "links": {"mtbf_s": 10, "mttr_s": 2, "targets": ["l4"]}}}
        self.assertIs(resolve(p, inline), inline)
        p["failure_schedules"]["mt"] = {"failures": inline["failures"]}
        viaref = {"duration": 30, "failure_schedule": "mt"}
        self.assertEqual(failures.expand(p, viaref)["events"], failures.expand(p, inline)["events"])
        self.assertTrue(failures.expand(p, viaref)["events"])

    def test_analytic_run_with_schedule(self):
        p = self.project()
        res = analytic.run(p, failures.expand(p, p["scenarios"]["a"]))
        self.assertEqual(sum(1 for e in res["events"] if e["action"] == "link_down"), 1 + len(
            [1 for v in p["links"].values() if "r2" in (v["a"]["dev"], v["b"]["dev"])]))


class ProbeTests(unittest.TestCase):
    def run_result(self):
        p = example("ospf_lab")
        sc = copy.deepcopy(p["scenarios"]["asosiy"])
        return analytic.run(p, sc), p

    def test_probe_selects_one_link_and_shrinks_result(self):
        res, p = self.run_result()
        n_links = len(res["links"])
        before = len(json.dumps(res))
        lid = next(iter(res["links"]))
        sc = {"probes": [{"stat": "Link.Utilization", "object": lid, "start_s": 2, "stop_s": 10}]}
        self.assertEqual(validate_probes(sc), [])
        apply_probes(res, sc)
        self.assertGreater(n_links, 1)
        self.assertEqual(list(res["links"]), [lid])
        self.assertTrue(all(set(pt) == {"t", "util"} and 2 <= pt["t"] < 10 for pt in res["links"][lid]))
        self.assertLess(len(json.dumps(res)), before)
        self.assertIn("flows", res)                  # sections without probes are untouched
        self.assertTrue(res["probes"])

    def test_bucket_probe_on_flow(self):
        res, _ = self.run_result()
        fid = next(iter(res["flows"]))
        raw = [pt["thr_bps"] for pt in res["flows"][fid]["series"] if 0 <= pt["t"] < 5 and pt.get("thr_bps") is not None]
        apply_probes(res, {"probes": [{"stat": "flows.thr_bps", "object": fid, "mode": "bucket", "width": 5, "fn": "sum"}]})
        self.assertEqual(list(res["flows"]), [fid])
        self.assertAlmostEqual(res["flows"][fid]["series"][0]["thr_bps"], sum(raw))

    def test_validation(self):
        for bad in ([{"stat": "nope"}], [{"stat": "Link.Utilization", "mode": "bucket"}], "x",
                    [{"stat": "Routing.Convergence Duration"}]):
            self.assertTrue(validate_probes({"probes": bad}), bad)
        self.assertEqual(validate_probes({}), [])
        res, _ = self.run_result()
        keys = set(res["links"])
        apply_probes(res, {})
        self.assertEqual(set(res["links"]), keys)    # default: keep everything


class TraceSeedEnvTests(unittest.TestCase):
    def test_first_divergence(self):
        a = fixture_run()
        b = copy.deepcopy(a)
        self.assertIsNone(first_divergence(a, b))
        self.assertEqual(trace_digest(a), trace_digest(b))
        b["route_events"][0]["t"] = 2.9
        d = first_divergence(a, b)
        self.assertEqual((d["index"], d["a"]["kind"]), (1, "route"))
        self.assertIsNone(first_divergence(a, b, tol_t=0.5))
        self.assertNotEqual(trace_digest(a), trace_digest(b))
        b["events"].append({"t": 3, "action": "link_up", "link": "l1"})
        self.assertIsNotNone(first_divergence(a, b, tol_t=0.5))

    def test_entity_streams_independent_of_other_entities(self):
        a = [entity_rng(1, "failure", "l4").random() for _ in range(3)]
        entity_rng(1, "failure", "l9").random()
        self.assertEqual(a, [entity_rng(1, "failure", "l4").random() for _ in range(3)])
        self.assertNotEqual(a[0], entity_rng(2, "failure", "l4").random())

    def test_adding_a_link_does_not_change_other_links_failures(self):
        p = example("ospf_lab")
        sc = {"duration": 300, "failures": {"seed": 5, "links": {"mtbf_s": 20, "mttr_s": 3, "targets": ["l4"]}}}
        before = failures.link_down_map(p, sc)["l4"]
        p2 = copy.deepcopy(p)
        p2["links"]["lx"] = copy.deepcopy(p["links"]["l4"])
        self.assertEqual(failures.link_down_map(p2, sc)["l4"], before)

    def test_seed_record_and_finalize(self):
        rec = seed_record({"failures": {"seed": 4}, "rng_run": 2}, "mininet")
        self.assertEqual((rec["failures_seed"], rec["rng_run"], rec["bit_identical_expected"]), (4, 2, False))
        self.assertTrue(seed_record({}, "analytic")["bit_identical_expected"])
        res = finalize_run(fixture_run(), {})
        self.assertEqual(res["result_schema"], 2)
        self.assertEqual(len(res["trace_sha256"]), 64)
        err = {"status": "error"}
        self.assertEqual(finalize_run(err, {}), {"status": "error"})

    def test_environment_capture_never_raises(self):
        def run(argv, **kw):
            if argv[0] == "mn":
                return subprocess.CompletedProcess(argv, 0, "2.3.0\n", "")
            if argv[0] == "ovs-vsctl":
                raise FileNotFoundError(argv[0])
            return subprocess.CompletedProcess(argv, 1, "", "")
        env = environment.capture_environment(run)
        self.assertEqual((env["mininet"], env["ovs"], env["frr"]), ("2.3.0", None, None))
        self.assertTrue(env["kernel"])
        self.assertIn("environment", __import__("lab.reproducibility", fromlist=["x"])._runtime_base())


class ViewTests(unittest.TestCase):
    def test_matrix_duplicate_effective(self):
        p = example("ospf_lab")
        p["name"] = "ospf_lab"
        runs = [{"run_id": "a", "scenario_name": "asosiy", "engine": "analytic", "status": "done", "created": 1},
                {"run_id": "b", "scenario_name": "asosiy", "engine": "analytic", "status": "error", "created": 2},
                {"run_id": "c", "scenario_name": "asosiy", "engine": "mininet", "status": "done", "created": 3}]
        rows = {r["scenario"]: r for r in views.scenario_matrix(p, runs, "analytic")["scenarios"]}
        self.assertEqual(rows["asosiy"]["last_run"]["run_id"], "b")
        self.assertEqual(rows["asosiy"]["runs"], 3)
        self.assertIsNone(rows["uzilish"]["last_run"])
        q = views.duplicate_scenario(p, "asosiy", "copy")
        self.assertEqual(q["scenarios"]["copy"], p["scenarios"]["asosiy"])
        self.assertNotIn("copy", p["scenarios"])
        with self.assertRaises(ValueError):
            views.duplicate_scenario(p, "asosiy", "uzilish")
        eff = views.effective_config(p, "uzilish")
        self.assertEqual(eff["defaults_applied"]["sample"], 1)
        self.assertEqual(eff["counts"]["events"], eff["counts"]["effective_events"])


class ApiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.c = TestClient(create_app("demo", token=""), raise_server_exceptions=False)

    def test_statistics_endpoint(self):
        r = self.c.get("/api/telemetry/statistics").json()["statistics"]
        s = next(x for x in r if x["id"] == "Link.Utilization")
        self.assertEqual((s["unit"], s["scope"], s["label"]), ("ratio", "link", "Link.Utilization (ratio)"))

    def test_diff_lint_effective_matrix_trace(self):
        a = example("ospf_lab")
        b = copy.deepcopy(a)
        b["links"]["l4"]["params"]["bw"] = 3
        d = self.c.post("/api/opnet/diff", json={"a": a, "b": b}).json()
        self.assertEqual([x["path"] for x in d["changes"]], ["/links/l4/params/bw"])
        self.assertEqual(self.c.post("/api/opnet/lint", json={"project": a, "scenario": "asosiy"}).json()["score"], 100)
        self.assertEqual(self.c.post("/api/opnet/lint", json={"project": 1}).status_code, 400)
        e = self.c.post("/api/opnet/effective-config", json={"project": a, "scenario": "uzilish"})
        self.assertEqual(e.status_code, 200)
        self.assertEqual(self.c.post("/api/opnet/effective-config", json={"project": a, "scenario": "zzz"}).status_code, 400)
        m = self.c.post("/api/opnet/matrix", json={"project": {**a, "name": "no_such_project_xyz"}}).json()
        self.assertEqual({r["scenario"] for r in m["scenarios"]}, set(a["scenarios"]))
        t = self.c.post("/api/opnet/trace/diff", json={"a": fixture_run(), "b": fixture_run()}).json()
        self.assertTrue(t["identical"])


class DeprecationTests(unittest.TestCase):
    def test_heuristic_convergence_engine_is_flagged(self):
        from lab.engines.convergence_engine import RoutingConvergenceTracker
        with warnings.catch_warnings(record=True) as w:
            warnings.simplefilter("always")
            rep = RoutingConvergenceTracker().calculate_failover("link_down", "x", 5, 5)
        self.assertTrue(any(issubclass(x.category, DeprecationWarning) for x in w))
        self.assertIn("heuristic", rep.to_dict()["source"])


if __name__ == "__main__":
    unittest.main()
