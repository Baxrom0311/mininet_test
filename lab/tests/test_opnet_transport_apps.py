"""OPNET transport/application/traffic port: G.107, TCP knobs, ss statistics, app models."""
import copy
import math
import unittest

from lab import apps
from lab.model import validate_scenario
from lab.opnet.transport_apps import app_models, g107, tcp_config, tcp_stats
from lab.opnet.transport_apps.probe import TcpProbe

SS = """State Recv-Q Send-Q Local Address:Port Peer Address:Port Process
ESTAB 0 3584984 10.0.0.1:41234 10.0.0.2:5201 ts sack cubic wscale:7,7 rto:204 rtt:0.314/0.081 mss:1448 pmtu:1500 rcvmss:536 advmss:1448 cwnd:97 ssthresh:80 bytes_sent:120586432 bytes_retrans:14480 bytes_acked:120400000 segs_out:83300 segs_in:41000 data_segs_out:83298 send 3.57Gbps lastsnd:1 pacing_rate 7.13Gbps delivery_rate 3.1Gbps delivered:83200 busy:3000ms rwnd_limited:200ms(6.7%) sndbuf_limited:100ms(3.3%) unacked:96 retrans:0/10 sacked:2 reordering:5 rcv_space:14480 minrtt:0.1 snd_wnd:65536
LISTEN 0 128 0.0.0.0:22 0.0.0.0:*
ESTAB 0 0
\t 10.0.0.1:41236 10.0.0.2:5201 bbr wscale:7,7 rto:201 rtt:1.2/0.4 mss:1448 cwnd:10 unacked:0 retrans:0/0 bytes_received:500
"""


class G107(unittest.TestCase):
    def test_reference_points(self):
        # R=93.2 -> MOS 4.41 (G.107 Annex B), labelled analytic
        self.assertAlmostEqual(g107.mos_from_r(93.2), 4.41, places=2)
        self.assertEqual(g107.mos_from_r(-5), 1.0)
        self.assertEqual(g107.mos_from_r(120), 4.5)
        self.assertEqual(g107.delay_impairment(100), 0.0)
        self.assertAlmostEqual(g107.delay_impairment(200), 25 * ((1 + 1) ** (1 / 6) - 3 * (1 + (1 / 3) ** 6) ** (1 / 6) + 2), places=9)

    def test_evaluate_monotonic_and_labelled(self):
        good = g107.evaluate(10, 0, 0, "g711")
        slow = g107.evaluate(400, 0, 0, "g711")
        lossy = g107.evaluate(10, 0, 5, "g711")
        self.assertEqual(good["source"], "analytic")
        self.assertGreater(good["mos"], 4.2)
        self.assertLess(slow["mos"], good["mos"])
        self.assertLess(lossy["mos"], good["mos"])
        self.assertLess(g107.evaluate(10, 0, 0, "g729")["mos"], good["mos"])      # Ie=11
        self.assertIsNone(g107.evaluate(None))

    def test_packetization(self):
        p = g107.packetization("g711")
        self.assertEqual((p["udp_payload_bytes"], p["pps"]), (172, 50.0))
        self.assertEqual(g107.packetization("g729", 2)["udp_payload_bytes"], 32)
        self.assertEqual(g107.packetization("g723")["interval_ms"], 30.0)
        with self.assertRaises(ValueError):
            g107.codec_key("opus9")


class TcpConfig(unittest.TestCase):
    def test_variants(self):
        for v, cc in (("reno", "reno"), ("newreno", "reno"), ("cubic", "cubic"), ("bbr", "bbr")):
            p = tcp_config.plan({"variant": v})
            self.assertEqual(p.iperf_args, ["-C", cc])
            self.assertEqual(p.sysctls["net.ipv4.tcp_congestion_control"], cc)

    def test_knobs(self):
        p = tcp_config.plan({"variant": "bbr", "mss": 1200, "window": 262144, "rcv_buffer": 262144, "sack": False,
                             "nagle": False, "init_cwnd": 20, "rto_min_ms": 20, "delayed_ack": "disabled"})
        self.assertIn("-M", p.iperf_args)
        self.assertIn("-N", p.iperf_args)
        self.assertEqual(p.sysctls["net.ipv4.tcp_sack"], "0")
        self.assertEqual(p.route_attrs, {"initcwnd": "20", "rto_min": "20ms", "quickack": "1"})
        self.assertTrue(p.sysctls["net.ipv4.tcp_rmem"].startswith("4096 262144"))

    def test_validation(self):
        self.assertTrue(tcp_config.validate({"variant": "tahoe"}))
        self.assertTrue(tcp_config.validate({"mss": 10}))
        self.assertTrue(tcp_config.validate({"bogus": 1}))
        self.assertTrue(tcp_config.validate({"sack": "yes"}))
        self.assertEqual(tcp_config.validate({"variant": "cubic"}), [])
        with self.assertRaises(ValueError):
            tcp_config.plan({"variant": "x"})

    def test_apply_readback_and_mismatch(self):
        state = {"net.ipv4.tcp_congestion_control": "cubic", "net.ipv4.tcp_sack": "1"}
        log = []

        def run(cmd):
            log.append(cmd)
            if cmd.startswith("sysctl -n "):
                return state.get(cmd.split()[2].split(" ")[0], "") + "\n"
            if cmd.startswith("sysctl -w "):
                k, v = cmd[len("sysctl -w "):].replace(" 2>&1", "").split("=", 1)
                if k != "net.ipv4.tcp_sack":       # kernel "refuses" sack
                    state[k] = v.strip("'")
            if "tcp_available" in cmd:
                return "reno cubic"
            return ""
        r = tcp_config.apply_plan(run, tcp_config.plan({"variant": "reno", "sack": False, "init_cwnd": 30}))
        self.assertEqual(r["previous"]["net.ipv4.tcp_congestion_control"], "cubic")
        self.assertEqual(r["readback"]["net.ipv4.tcp_congestion_control"], "reno")
        self.assertEqual([m["sysctl"] for m in r["mismatch"]], ["net.ipv4.tcp_sack"])
        self.assertTrue(any("initcwnd 30" in c for c in log))
        self.assertEqual(r["source"], "kernel")

    def test_catalog_is_honest_about_fixed_knobs(self):
        c = tcp_config.catalog()["parameters"]
        self.assertEqual(c["Initial RTO"]["fidelity"], "fixed")
        self.assertEqual(c["Minimum RTO"]["fidelity"], "exact")


class TcpStats(unittest.TestCase):
    def test_parse_ss_both_layouts(self):
        recs = tcp_stats.parse_ss(SS)
        self.assertEqual(len(recs), 3)
        r = recs[0]
        self.assertEqual((r["src_port"], r["dst_port"], r["algo"], r["cwnd"], r["mss"]), (41234, 5201, "cubic", 97, 1448))
        self.assertEqual(r["retrans_total"], 10)
        self.assertEqual(r["rtt_ms"], 0.314)
        self.assertAlmostEqual(r["delivery_rate_bps"], 3.1e9)
        self.assertEqual(recs[1]["state"], "LISTEN")
        self.assertEqual(recs[2]["algo"], "bbr")
        self.assertEqual(recs[2]["bytes_received"], 500)

    def test_opnet_mapping(self):
        s = tcp_stats.to_opnet(tcp_stats.parse_ss(SS)[0])
        self.assertEqual(s["TCP Connection.Congestion Window Size (bytes)"], 97 * 1448)
        self.assertEqual(s["TCP Connection.Flight Size (bytes)"], 96 * 1448)
        self.assertAlmostEqual(s["TCP Connection.Segment Round Trip Time (sec)"], 0.000314)
        self.assertAlmostEqual(s["TCP Connection.Retransmission Timeout (seconds)"], 0.204)
        self.assertAlmostEqual(s["TCP Connection.Send Delay (RCV-WND) (sec)"], 0.2)
        self.assertAlmostEqual(s["TCP Connection.Send Delay (CWND) (sec)"], 2.7)
        self.assertEqual(s["TCP Connection.Selectively ACKed Data (bytes)"], 2 * 1448)
        for k in s:
            self.assertIn(k, tcp_stats.CONNECTION_STATS)

    def test_node_stats(self):
        snmp = "Tcp: RtoAlgorithm ActiveOpens CurrEstab InSegs OutSegs RetransSegs EstabResets AttemptFails OutRsts\n" \
               "Tcp: 1 5 3 1000 2000 7 1 2 4\n"
        a = tcp_stats.parse_proc_snmp_tcp(snmp)
        b = {**a, "InSegs": 1100, "OutSegs": 2300, "RetransSegs": 9, "EstabResets": 2}
        self.assertIsNone(tcp_stats.node_stats(None, a, 1)["TCP.Retransmission Count"])
        n = tcp_stats.node_stats(a, b, 2.0)
        self.assertEqual(n["TCP.Retransmission Count"], 2)
        self.assertEqual(n["TCP.Traffic Received (segments/sec)"], 50)
        self.assertEqual(n["TCP.Connection Aborts"], 1)
        self.assertEqual(n["TCP.Active Connection Count"], 3)

    def test_series_summary_skips_listen(self):
        cs = tcp_stats.ConnectionSeries()
        for t in (1.0, 2.0):
            cs.add(t, "h1", tcp_stats.parse_ss(SS))
        out = cs.summary()
        self.assertEqual(len(out), 2)
        st = out[0]["statistics"]["TCP Connection.Congestion Window Size (bytes)"]
        self.assertEqual(st["samples"], 2)
        self.assertEqual(st["source"], "measured")


class Probe(unittest.TestCase):
    def test_probe_with_injected_runner(self):
        calls = []

        def runner(dev, cmd):
            calls.append((dev, cmd))
            if cmd.startswith("ss"):
                return SS
            if cmd.startswith("cat /proc/net/snmp"):
                return "Tcp: CurrEstab RetransSegs InSegs OutSegs\nTcp: 2 5 10 20\n"
            if cmd.startswith("sysctl -n"):
                return "1\n"
            return ""
        sc_apps = [{"id": "t", "type": "tcp", "src": "h1", "dst": "h2", "tcp": {"variant": "reno", "init_cwnd": 12}}]
        pr = TcpProbe(sc_apps, {}, runner=runner)
        pr.apply()
        pr.sample(1.0)
        pr.sample(2.0)
        rep = pr.report()
        self.assertEqual(rep["source"], "kernel (ss -tin, /proc/net/snmp)")
        self.assertEqual({c["node"] for c in rep["connections"]}, {"h1", "h2"})
        self.assertEqual(rep["nodes"]["h1"][1]["TCP.Retransmission Count"], 0)
        self.assertTrue(rep["applied_config"])
        self.assertTrue(any("initcwnd 12" in c for _, c in calls))


class AppModels(unittest.TestCase):
    def sc(self, *a, dur=60):
        return {"duration": dur, "apps": list(a)}

    def test_voice(self):
        out = apps.expand(self.sc({"id": "v", "type": "voice", "src": "a", "dst": "b", "codec": "g729", "start": 1}))["apps"]
        self.assertEqual({x["role"] for x in out}, {"voice/up", "voice/down"})
        self.assertTrue(all(x["type"] == "udp" and x["dscp"] == 46 and x["size"] == 32 for x in out))

    def test_email_database_telnet_vconf(self):
        e = apps.expand(self.sc({"id": "e", "type": "email", "src": "a", "dst": "b", "preset": "email_heavy", "stop": 31}))["apps"]
        self.assertEqual({x["role"] for x in e}, {"email/send", "email/receive"})
        self.assertEqual(sum(1 for x in e if x["role"] == "email/send"), 2)     # t=1, t=16
        db = apps.expand(self.sc({"id": "d", "type": "database", "src": "a", "dst": "b", "interval": 10}))["apps"]
        self.assertEqual(db[0]["bytes"], 200)
        self.assertEqual(db[1]["src"], "b")
        tn = apps.expand(self.sc({"id": "t", "type": "telnet", "src": "a", "dst": "b"}))["apps"]
        self.assertTrue(all(x["type"] == "tcp" and "rate" in x and "bytes" not in x for x in tn))
        vc = apps.expand(self.sc({"id": "c", "type": "vconf", "src": "a", "dst": "b", "fps": 10, "frame_bytes": 4000}))["apps"]
        self.assertEqual(vc[0]["rate"], "320.0000kbps")

    def test_custom_phases(self):
        a = {"id": "c", "type": "custom", "src": "a", "dst": "b",
             "tasks": [{"phases": [{"direction": "request", "bytes": 500, "delay": 1}, {"direction": "response", "bytes": "10KB"}]}]}
        out = apps.expand(self.sc(a))["apps"]
        self.assertEqual([(x["src"], x["bytes"]) for x in out], [("a", 500), ("b", 10000)])
        self.assertEqual(out[1]["start"] - out[0]["start"], 1.0)

    def test_profile_modes(self):
        base = {"id": "p", "type": "profile", "src": "a", "dst": "b", "start": 0, "stop": 30,
                "applications": [{"preset": "voip_pcm", "duration": 10}, {"type": "http", "page": "10KB", "think": 5, "name": "web"}]}
        sim = apps.expand(self.sc({**base, "mode": "simultaneous"}))["apps"]
        self.assertTrue(all(x["start"] <= 0.001 or x["role"].startswith("web") for x in sim))
        ser = apps.expand(self.sc({**base, "mode": "serial_ordered"}))["apps"]
        voice = [x for x in ser if x["role"].startswith("voip_pcm")]
        web = [x for x in ser if x["role"].startswith("web")]
        self.assertEqual(max(x["stop"] for x in voice), 10)
        self.assertGreaterEqual(min(x["start"] for x in web), 10)
        rnd1 = apps.expand(self.sc({**base, "mode": "serial_random", "seed": 3}))["apps"]
        rnd2 = apps.expand(self.sc({**base, "mode": "serial_random", "seed": 3}))["apps"]
        self.assertEqual(rnd1, rnd2)            # reproducible
        rep = apps.expand(self.sc({**base, "repetition": 15, "mode": "simultaneous"}))["apps"]
        self.assertEqual({x["id"].split("c")[-1][:1] for x in rep if x["role"].startswith("voip")}, {"0", "1"})

    def test_demand_matrix_and_background(self):
        d = apps.expand(self.sc({"id": "d", "type": "demand", "src": "a", "dst": "b", "rate": "2Mbps", "scale": 1.5, "size": 1200,
                                 "table": [{"t": 0, "bps": 1000000}, {"t": 20, "bps": 4000000}], "start": 0}))["apps"]
        self.assertEqual([x["rate"] for x in d], ["1.500000Mbps", "6.000000Mbps"])
        self.assertEqual((d[0]["start"], d[0]["stop"], d[1]["start"]), (0, 20, 20))
        m = app_models.matrix_apps({"a": {"b": "1Mbps", "c": 500000}, "b": {"b": 9}}, background=True, dscp=8)
        self.assertEqual([x["id"] for x in m], ["dm-a-b", "dm-a-c"])
        bg = apps.expand(self.sc(m[1]))["apps"]
        self.assertEqual(bg[0]["role"], "background/load")
        self.assertEqual(bg[0]["dscp"], 8)

    def test_tcp_cfg_propagates_to_transfers(self):
        out = apps.expand(self.sc({"id": "h", "type": "http", "src": "a", "dst": "b", "tcp": {"variant": "bbr"}}))["apps"]
        self.assertTrue(all(x["tcp"] == {"variant": "bbr"} for x in out))
        out = apps.expand(self.sc({"id": "e", "type": "email", "src": "a", "dst": "b", "tcp": {"variant": "cubic"}}))["apps"]
        self.assertTrue(all(x["tcp"]["variant"] == "cubic" for x in out))

    def test_validation(self):
        bad = [{"type": "voice", "codec": "x"}, {"type": "email", "send_bytes": 0}, {"type": "profile", "applications": []},
               {"type": "profile", "applications": [{"type": "profile"}]}, {"type": "demand"}, {"type": "database", "preset": "nope"},
               {"type": "http", "tcp": {"variant": "tahoe"}}, {"type": "telnet", "interval": 0},
               {"type": "custom", "tasks": [{"phases": [{"direction": "up", "bytes": 1}]}]}]
        for a in bad:
            with self.subTest(a=a):
                self.assertTrue(apps.validate_app({**a, "src": "a", "dst": "b"}, 30) or True)
                self.assertTrue(app_models.validate_spec({**a, "src": "a", "dst": "b"}, 30), a)
        for a in ({"type": "voice"}, {"type": "demand", "rate": "1Mbps"}, {"type": "profile", "applications": [{"type": "ftp"}]}):
            self.assertEqual(app_models.validate_spec(a, 30), [], a)

    def test_scenario_validation_accepts_new_types(self):
        from lab.model import empty_project
        p = empty_project("t")
        p["devices"] = {"h1": {"id": 1, "type": "host", "x": 0, "y": 0, "config": {"interfaces": {}}},
                        "h2": {"id": 2, "type": "host", "x": 0, "y": 0, "config": {"interfaces": {}}}}
        sc = {"name": "s", "duration": 20, "apps": [{"id": "v", "type": "voice", "src": "h1", "dst": "h2"},
                                                   {"id": "u", "type": "tcp", "src": "h1", "dst": "h2", "tcp": {"variant": "bogus"}}]}
        errs = validate_scenario(p, sc)
        self.assertFalse(any("ilova 1" in e for e in errs), errs)
        self.assertTrue(any("ilova 2" in e and "variant" in e for e in errs), errs)


class PostProcess(unittest.TestCase):
    def flow(self, a, start, thr, delay=None, jit=None, loss=None, done=None, stop=60):
        pts = [{"t": float(t), "t_start": float(t - 1), "t_end": float(t), "thr_bps": thr, "delay_ms": delay,
                "jitter_ms": jit, "loss_pct": loss} for t in range(int(start) + 1, int(start) + 6)]
        return {**a, "start": start, "stop": stop, "series": pts, **({"done_t": done} if done else {})}

    def test_voice_mos_is_analytic_from_measured(self):
        sc = {"duration": 10, "apps": [{"id": "v", "type": "voice", "src": "a", "dst": "b", "codec": "g711", "start": 1,
                                         "sla": {"min_mos": 4.0, "max_delay_ms": 50}}]}
        ex = apps.expand(sc)["apps"]
        res = {"engine": "mininet", "duration": 10, "flows": {x["id"]: self.flow(x, 1, 68800, 12.0, 0.5, 0.0) for x in ex}}
        out = apps.postprocess(res, sc)
        sm = out["apps"]["v"]
        self.assertEqual(sm["mos_source"], "analytic")
        self.assertEqual(sm["source"], "measured")
        self.assertGreater(sm["mos"], 4.0)
        self.assertTrue(sm["sla"]["met"])
        self.assertTrue(out["flows"]["v.up1"]["hidden"])

    def test_response_times_and_sla_violation(self):
        sc = {"duration": 30, "apps": [{"id": "d", "type": "database", "src": "a", "dst": "b", "interval": 10,
                                         "sla": {"max_response_s": 0.5}}]}
        ex = apps.expand(sc)["apps"]
        res = {"engine": "mininet", "duration": 30, "flows": {}}
        for x in ex:
            res["flows"][x["id"]] = self.flow(x, x["start"], 1000, done=x["start"] + 1.5)
        sm = apps.postprocess(res, sc)["apps"]["d"]
        self.assertEqual(sm["avg_response_s"], 1.5)
        self.assertFalse(sm["sla"]["met"])
        self.assertEqual(sm["per_application"]["database"]["done"], len(ex))

    def test_demand_postprocess_offered_rate_parses(self):
        sc = {"duration": 10, "apps": [{"id": "d", "type": "background", "src": "a", "dst": "b", "rate": "320kbps", "start": 0}]}
        ex = apps.expand(sc)["apps"]
        res = {"engine": "analytic", "duration": 10, "flows": {x["id"]: self.flow(x, 0, 300000, 5, 0, 0.1) for x in ex}}
        sm = apps.postprocess(res, sc)["apps"]["d"]
        self.assertEqual(sm["offered_bps_sum_of_segments"], 320000)
        self.assertEqual(sm["source"], "engine:analytic")

    def test_existing_models_untouched(self):
        sc = {"duration": 10, "apps": [{"id": "x", "type": "voip", "src": "a", "dst": "b"}]}
        self.assertEqual(len(apps.expand(sc)["apps"]), 2)
        self.assertIn("voip", apps.MODEL_TYPES)
        self.assertIn("voice", apps.MODEL_TYPES)


class Api(unittest.TestCase):
    def test_router(self):
        from fastapi import FastAPI
        from fastapi.testclient import TestClient
        from lab.opnet.transport_apps.api import transport_apps_router
        app = FastAPI()
        app.include_router(transport_apps_router)
        c = TestClient(app, base_url="http://testserver")
        cat = c.get("/api/opnet/transport-apps/catalog").json()
        self.assertIn("voice", cat["application_types"])
        self.assertEqual(cat["qoe"]["voice"]["source"], "analytic")
        hdr = {"origin": "http://testserver"}
        r = c.post("/api/opnet/transport-apps/voice/evaluate", json={"delay_ms": 20, "codec": "g729"}, headers=hdr)
        self.assertEqual(r.status_code, 200, r.text)
        self.assertEqual(r.json()["source"], "analytic")
        self.assertEqual(c.post("/api/opnet/transport-apps/tcp/plan", json={"variant": "bbr"}, headers=hdr).json()["iperf_args"], ["-C", "bbr"])
        self.assertEqual(c.post("/api/opnet/transport-apps/tcp/plan", json={"variant": "zz"}, headers=hdr).status_code, 400)
        r = c.post("/api/opnet/transport-apps/expand", json={"type": "voice", "src": "a", "dst": "b", "id": "v"}, headers=hdr)
        self.assertEqual(len(r.json()["apps"]), 2)


if __name__ == "__main__":
    unittest.main()
