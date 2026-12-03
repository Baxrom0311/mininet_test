"""Coverage tests for lab.survivability — survivability / N-1 failure impact analysis.

Covers: steady_scenario, _demand, _is_access, _targets, _down_links, _fail,
        _fail_set, srlg_groups, validate_srlg.
(Full _evaluate/analyze require the analytic engine and are tested via smoke_survivability.)
"""

import copy
import json
import pytest
from lab import survivability as sv


# ─── steady_scenario ─────────────────────────────────────────────────────────

class TestSteadyScenario:
    def _base_sc(self):
        return {"duration": 100, "events": [{"t": 10, "action": "link_down"}],
                "failures": [{"kind": "link", "name": "l1"}],
                "apps": []}

    def test_duration_set_to_steady(self):
        sc = self._base_sc()
        out = sv.steady_scenario(sc)
        assert out["duration"] == sv.STEADY_S

    def test_events_cleared(self):
        sc = self._base_sc()
        out = sv.steady_scenario(sc)
        assert out["events"] == []

    def test_failures_removed(self):
        sc = self._base_sc()
        out = sv.steady_scenario(sc)
        assert "failures" not in out

    def test_udp_app_preserved_with_time_reset(self):
        sc = dict(self._base_sc(),
                  apps=[{"id": "u1", "type": "udp", "src": "h1", "dst": "h2",
                          "start": 5, "stop": 90, "rate": "1Mbps"}])
        out = sv.steady_scenario(sc)
        assert len(out["apps"]) == 1
        a = out["apps"][0]
        assert a["start"] == 0
        assert a["stop"] == sv.STEADY_S
        assert a["type"] == "udp"

    def test_http_converted_to_tcp_reversed(self):
        sc = dict(self._base_sc(),
                  apps=[{"id": "web", "type": "http", "src": "h1", "dst": "srv1",
                          "start": 1, "stop": 90, "page": 1024, "think": 2}])
        out = sv.steady_scenario(sc)
        a = out["apps"][0]
        assert a["type"] == "tcp"
        # src/dst reversed for HTTP (server sends to client)
        assert a["src"] == "srv1"
        assert a["dst"] == "h1"
        assert "page" not in a
        assert "think" not in a

    def test_ftp_download_converted_to_tcp_reversed(self):
        sc = dict(self._base_sc(),
                  apps=[{"id": "ftp1", "type": "ftp", "src": "h1", "dst": "srv1",
                          "direction": "download", "start": 0, "stop": 90, "file": "big.iso"}])
        out = sv.steady_scenario(sc)
        a = out["apps"][0]
        assert a["type"] == "tcp"
        assert a["src"] == "srv1"
        assert a["dst"] == "h1"
        assert "file" not in a

    def test_ftp_upload_converted_to_tcp_same_direction(self):
        sc = dict(self._base_sc(),
                  apps=[{"id": "ftp2", "type": "ftp", "src": "h1", "dst": "srv1",
                          "direction": "upload", "start": 0, "stop": 90, "file": "data.tar"}])
        out = sv.steady_scenario(sc)
        a = out["apps"][0]
        assert a["type"] == "tcp"
        assert a["src"] == "h1"
        assert a["dst"] == "srv1"


# ─── _demand ─────────────────────────────────────────────────────────────────

class TestDemand:
    def test_nonzero_thr_returned(self):
        f = {"type": "udp", "thr_bps": 1000000}
        assert sv._demand(f) == 1000000

    def test_zero_thr_nonping_returns_zero(self):
        f = {"type": "tcp", "thr_bps": 0}
        assert sv._demand(f) == 0.0

    def test_zero_thr_ping_returns_minimum(self):
        f = {"type": "ping", "thr_bps": 0}
        assert sv._demand(f) == 1000.0

    def test_ping_thr_larger_than_min(self):
        f = {"type": "ping", "thr_bps": 5000}
        assert sv._demand(f) == 5000


# ─── _is_access ──────────────────────────────────────────────────────────────

class TestIsAccess:
    def _proj(self):
        return {
            "devices": {
                "r1": {"type": "router"},
                "r2": {"type": "router"},
                "h1": {"type": "host"},
                "srv1": {"type": "server"},
            },
            "links": {
                "l_core": {"a": {"dev": "r1", "port": "eth1"},
                            "b": {"dev": "r2", "port": "eth1"}, "up": True},
                "l_access": {"a": {"dev": "r1", "port": "eth2"},
                              "b": {"dev": "h1", "port": "eth0"}, "up": True},
                "l_server": {"a": {"dev": "r2", "port": "eth2"},
                              "b": {"dev": "srv1", "port": "eth0"}, "up": True},
            }
        }

    def test_core_link_not_access(self):
        p = self._proj()
        assert sv._is_access(p, "l_core") is False

    def test_host_link_is_access(self):
        p = self._proj()
        assert sv._is_access(p, "l_access") is True

    def test_server_link_is_access(self):
        p = self._proj()
        assert sv._is_access(p, "l_server") is True


# ─── _targets ────────────────────────────────────────────────────────────────

class TestTargets:
    def _proj(self):
        return {
            "devices": {
                "r1": {"id": 1, "type": "router"},
                "r2": {"id": 2, "type": "router"},
                "h1": {"id": 3, "type": "host"},
            },
            "links": {
                "l1": {"a": {"dev": "r1", "port": "eth1"},
                        "b": {"dev": "r2", "port": "eth1"}, "up": True},
                "l2": {"a": {"dev": "r1", "port": "eth2"},
                        "b": {"dev": "h1", "port": "eth0"}, "up": True},
            }
        }

    def test_links_only(self):
        p = self._proj()
        targets = sv._targets(p, "links")
        kinds = {k for k, _ in targets}
        assert kinds == {"link"}
        assert len(targets) == 2

    def test_devices_only_no_hosts(self):
        p = self._proj()
        targets = sv._targets(p, "devices")
        names = {n for _, n in targets}
        assert "h1" not in names  # hosts excluded by default
        assert "r1" in names
        assert "r2" in names

    def test_devices_include_hosts(self):
        p = self._proj()
        targets = sv._targets(p, "devices", include_hosts=True)
        names = {n for _, n in targets}
        assert "h1" in names

    def test_both_links_and_devices(self):
        p = self._proj()
        targets = sv._targets(p, "both")
        kinds = {k for k, _ in targets}
        assert "link" in kinds
        assert "device" in kinds

    def test_exclude_access_links(self):
        p = self._proj()
        targets = sv._targets(p, "links", exclude_access=True)
        # l2 is access (connects to h1), only l1 (core) remains
        link_names = {n for _, n in targets}
        assert "l2" not in link_names
        assert "l1" in link_names


# ─── _down_links ─────────────────────────────────────────────────────────────

class TestDownLinks:
    def _proj(self):
        return {
            "links": {
                "l1": {"a": {"dev": "r1", "port": "eth1"},
                        "b": {"dev": "r2", "port": "eth1"}},
                "l2": {"a": {"dev": "r1", "port": "eth2"},
                        "b": {"dev": "h1", "port": "eth0"}},
                "l3": {"a": {"dev": "r2", "port": "eth2"},
                        "b": {"dev": "h2", "port": "eth0"}},
            }
        }

    def test_link_kind_returns_single(self):
        p = self._proj()
        result = sv._down_links(p, "link", "l1")
        assert result == ["l1"]

    def test_srlg_kind_returns_list(self):
        p = self._proj()
        result = sv._down_links(p, "srlg", ("l1", "l2"))
        assert set(result) == {"l1", "l2"}

    def test_device_kind_returns_all_links(self):
        p = self._proj()
        result = sv._down_links(p, "device", "r1")
        assert set(result) == {"l1", "l2"}


# ─── _fail / _fail_set ───────────────────────────────────────────────────────

class TestFail:
    def _proj(self):
        return {
            "links": {
                "l1": {"a": {"dev": "r1", "port": "eth1"},
                        "b": {"dev": "r2", "port": "eth1"}, "up": True},
                "l2": {"a": {"dev": "r1", "port": "eth2"},
                        "b": {"dev": "h1", "port": "eth0"}, "up": True},
            },
            "devices": {"r1": {"type": "router"}, "r2": {"type": "router"},
                        "h1": {"type": "host"}},
        }

    def test_fail_link_marks_down(self):
        p = self._proj()
        new_p, down = sv._fail(p, "link", "l1")
        assert new_p["links"]["l1"]["up"] is False
        assert down == ["l1"]

    def test_fail_does_not_mutate_original(self):
        p = self._proj()
        sv._fail(p, "link", "l1")
        assert p["links"]["l1"]["up"] is True  # original unchanged

    def test_fail_device_marks_all_links_down(self):
        p = self._proj()
        new_p, down = sv._fail(p, "device", "r1")
        assert set(down) == {"l1", "l2"}
        assert new_p["links"]["l1"]["up"] is False
        assert new_p["links"]["l2"]["up"] is False

    def test_fail_set_multiple_items(self):
        p = self._proj()
        new_p, down = sv._fail_set(p, [("link", "l1"), ("link", "l2")])
        assert set(down) == {"l1", "l2"}
        assert new_p["links"]["l1"]["up"] is False
        assert new_p["links"]["l2"]["up"] is False


# ─── srlg_groups / validate_srlg ─────────────────────────────────────────────

class TestSrlg:
    def _proj(self):
        return {
            "links": {"l1": {}, "l2": {}, "l3": {}},
            "devices": {},
            "srlg": {"fiber_a": ["l1", "l2"], "fiber_b": ["l3"]},
        }

    def test_srlg_groups_from_project(self):
        p = self._proj()
        g = sv.srlg_groups(p)
        assert "fiber_a" in g
        assert g["fiber_a"] == ["l1", "l2"]

    def test_srlg_groups_from_param_overrides(self):
        p = self._proj()
        g = sv.srlg_groups(p, srlg={"custom": ["l3"]})
        assert "custom" in g
        assert "fiber_a" not in g

    def test_srlg_groups_no_srlg(self):
        p = {"links": {}, "devices": {}}
        g = sv.srlg_groups(p)
        assert g == {}

    def test_validate_srlg_valid(self):
        p = self._proj()
        errs = sv.validate_srlg(p)
        assert errs == []

    def test_validate_srlg_none(self):
        p = {"links": {}, "devices": {}}
        errs = sv.validate_srlg(p)
        assert errs == []

    def test_validate_srlg_not_dict(self):
        p = {"links": {}, "devices": {}, "srlg": ["l1", "l2"]}
        errs = sv.validate_srlg(p)
        assert any("srlg" in e for e in errs)

    def test_validate_srlg_empty_list(self):
        p = {"links": {"l1": {}}, "devices": {},
             "srlg": {"empty_grp": []}}
        errs = sv.validate_srlg(p)
        assert any("bo'sh" in e or "empty_grp" in e for e in errs)

    def test_validate_srlg_missing_link(self):
        p = {"links": {"l1": {}}, "devices": {},
             "srlg": {"grp": ["l1", "l_nonexistent"]}}
        errs = sv.validate_srlg(p)
        assert any("l_nonexistent" in e for e in errs)

    def test_validate_srlg_explicit_param(self):
        p = {"links": {"l1": {}}, "devices": {}}
        errs = sv.validate_srlg(p, srlg={"grp": ["l_missing"]})
        assert any("l_missing" in e for e in errs)


# ─── analyze / format_table / main ───────────────────────────────────────────

def _diamond_ospf_project():
    """h1 -- r1 == (r2, r3) == r4 -- h2 with OSPF so N-1 survives and N-2 core breaks."""
    return {
        "devices": {
            "h1": {"id": 1, "type": "host", "config": {
                "interfaces": {"h1-eth1": {"ip": "10.0.1.10/24"}},
                "routes": [{"prefix": "0.0.0.0/0", "via": "10.0.1.1"}],
            }},
            "r1": {"id": 2, "type": "router", "config": {
                "daemons": ["ospfd"],
                "interfaces": {
                    "r1-eth1": {"ip": "10.0.1.1/24"},
                    "r1-eth2": {"ip": "10.0.12.1/30"},
                    "r1-eth3": {"ip": "10.0.13.1/30"},
                },
            }},
            "r2": {"id": 3, "type": "router", "config": {
                "daemons": ["ospfd"],
                "interfaces": {
                    "r2-eth1": {"ip": "10.0.12.2/30"},
                    "r2-eth2": {"ip": "10.0.24.1/30"},
                },
            }},
            "r3": {"id": 4, "type": "router", "config": {
                "daemons": ["ospfd"],
                "interfaces": {
                    "r3-eth1": {"ip": "10.0.13.2/30"},
                    "r3-eth2": {"ip": "10.0.34.1/30"},
                },
            }},
            "r4": {"id": 5, "type": "router", "config": {
                "daemons": ["ospfd"],
                "interfaces": {
                    "r4-eth1": {"ip": "10.0.24.2/30"},
                    "r4-eth2": {"ip": "10.0.34.2/30"},
                    "r4-eth3": {"ip": "10.0.2.1/24"},
                },
            }},
            "h2": {"id": 6, "type": "host", "config": {
                "interfaces": {"h2-eth1": {"ip": "10.0.2.10/24"}},
                "routes": [{"prefix": "0.0.0.0/0", "via": "10.0.2.1"}],
            }},
        },
        "links": {
            "l_acc1": {"a": {"dev": "h1", "port": 1}, "b": {"dev": "r1", "port": 1}, "up": True, "params": {"bw": 100}},
            "l_12": {"a": {"dev": "r1", "port": 2}, "b": {"dev": "r2", "port": 1}, "up": True, "params": {"bw": 10}},
            "l_13": {"a": {"dev": "r1", "port": 3}, "b": {"dev": "r3", "port": 1}, "up": True, "params": {"bw": 10}},
            "l_24": {"a": {"dev": "r2", "port": 2}, "b": {"dev": "r4", "port": 1}, "up": True, "params": {"bw": 10}},
            "l_34": {"a": {"dev": "r3", "port": 2}, "b": {"dev": "r4", "port": 2}, "up": True, "params": {"bw": 10}},
            "l_acc2": {"a": {"dev": "r4", "port": 3}, "b": {"dev": "h2", "port": 1}, "up": True, "params": {"bw": 100}},
        },
        "scenarios": {
            "base": {
                "duration": 20,
                "apps": [
                    {"id": "flow1", "type": "udp", "src": "h1", "dst": "h2", "rate": "8Mbps", "size": 1000, "start": 0, "stop": 20},
                    {"id": "web1", "type": "tcp", "src": "h1", "dst": "h2", "start": 0, "stop": 20},
                    {"id": "p1", "type": "ping", "src": "h1", "dst": "h2", "start": 0, "stop": 20},
                ],
            }
        },
    }


class TestAnalyzeAndFormat:
    def test_analyze_n1_and_n2_with_srlg_and_exclude_access(self):
        p = _diamond_ospf_project()
        progress_vals = []
        rep = sv.analyze(
            p,
            "base",
            targets="links",
            order=2,
            exclude_access=True,
            srlg={"dual_core": ["l_12", "l_13"]},
            progress=progress_vals.append,
        )
        assert rep["scenario"] == "base"
        assert rep["exclude_access"] is True
        assert [x for x in rep["spof"] if x["kind"] == "link"] == []
        assert rep["min_cut"] == {"flow1": 2, "web1": 2, "p1": 2}
        assert "dual_core" in rep["srlg_broken"]["flow1"]
        assert any(v["target"] in ("l:l_12 + l:l_13", "l:l_12 + l:l_34")
                   for v in rep["n2"]["vulnerabilities"])
        assert progress_vals and progress_vals[-1] == pytest.approx(1.0)

        rep_both = sv.analyze(p, "base", targets="both", order=2, exclude_access=True)
        assert rep_both["n2"]["pruned"] > 0
        assert rep_both["min_cut"]["flow1"] == 1

        table = sv.format_table(rep)
        assert "Survivability: base" in table
        assert "N-2:" in table
        assert "minimal kesim:" in table

    def test_analyze_validation_errors(self):
        p = _diamond_ospf_project()
        with pytest.raises(ValueError, match="yo'q"):
            sv.analyze(p, "nonexistent")
        with pytest.raises(ValueError, match="order"):
            sv.analyze(p, "base", order=3)
        with pytest.raises(ValueError, match="srlg"):
            sv.analyze(p, "base", srlg={"bad": ["no_such_link"]})

    def test_main_json_and_table_modes(self, tmp_path, capsys):
        p = _diamond_ospf_project()
        proj_file = tmp_path / "proj.json"
        proj_file.write_text(json.dumps(p))

        sv.main([str(proj_file), "base", "links", "--exclude-access", "--json"])
        out_json = json.loads(capsys.readouterr().out)
        assert out_json["scenario"] == "base"

        sv.main([str(proj_file), "base", "links", "--n2", "--srlg", '{"g":["l_12","l_13"]}'])
        out_table = capsys.readouterr().out
        assert "Survivability: base" in out_table
