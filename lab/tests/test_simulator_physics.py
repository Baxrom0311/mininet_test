"""Physical realism & sanity regression tests for NetLab simulators and telemetry.

Verifies across demo_driver, traffic_gen, impairments, and lab/telemetry/* (excluding manager.py):
- Throughput never exceeds link capacity
- RTT >= propagation delay (round-trip)
- Loss in 0..100% and dropped packets are not counted as received/delivered
- Monotonic counters never decrease
- Queue occupancy never exceeds configured queue limit and INT timestamps are causal
"""

import json
import tempfile
import types
import unittest
from pathlib import Path
from unittest.mock import patch

from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.telemetry.comparison import TelemetryComparator
from lab.telemetry.dpi_dissector import UDPJitterTracker
from lab.telemetry.int_collector import INTSimulator, INTTelemetryCollector
from lab.telemetry.pcap_exporter import PCAPWriter
from lab.telemetry.prometheus_exporter import generate_metrics
from lab.telemetry.queue_tracker import QueueTracker
from lab.telemetry.tcp_info_collector import TCPInfoCollector


def _demo_project(delay="10ms", bw=1, loss=0):
    return {
        "version": 1,
        "name": "phys_test",
        "devices": {
            "pc1": {
                "id": 1,
                "type": "host",
                "x": 0,
                "y": 0,
                "config": {
                    "gateway": "10.0.1.1",
                    "interfaces": {"pc1-eth1": {"ip": "10.0.1.10/24"}},
                },
            },
            "r1": {
                "id": 2,
                "type": "router",
                "x": 100,
                "y": 0,
                "config": {
                    "interfaces": {
                        "r1-eth1": {"ip": "10.0.1.1/24"},
                        "r1-eth2": {"ip": "10.0.2.1/24"},
                    }
                },
            },
            "pc2": {
                "id": 3,
                "type": "host",
                "x": 200,
                "y": 0,
                "config": {
                    "gateway": "10.0.2.1",
                    "interfaces": {"pc2-eth1": {"ip": "10.0.2.10/24"}},
                },
            },
        },
        "links": {
            "l1": {
                "a": {"dev": "pc1", "port": 1},
                "b": {"dev": "r1", "port": 1},
                "up": True,
                "params": {"bw": bw, "delay": delay, "loss": loss, "jitter": "0ms", "queue": 100, "medium": "wire", "qdisc": "fifo"},
            },
            "l2": {
                "a": {"dev": "r1", "port": 2},
                "b": {"dev": "pc2", "port": 1},
                "up": True,
                "params": {"bw": bw, "delay": delay, "loss": 0, "jitter": "0ms", "queue": 100, "medium": "wire", "qdisc": "fifo"},
            },
        },
    }


class DemoDriverPhysicsTests(unittest.TestCase):
    def test_port_ping_test_rtt_ge_roundtrip_propagation_and_loss_respected(self):
        drv = DemoDriver(EventBus())
        drv.start(_demo_project(delay="10ms", bw=10, loss=0))
        try:
            res = drv.port_ping_test("pc1", 1)
            self.assertTrue(res["ok"])
            self.assertGreaterEqual(res["rtt_ms"], 20.0)
            self.assertEqual(res["loss"], 0)

            # 0ms delay must not be silently replaced with 1ms
            drv.port_config("pc1", 1, {"delay": "0ms"})
            res_zero = drv.port_ping_test("pc1", 1)
            self.assertTrue(res_zero["ok"])
            self.assertLess(res_zero["rtt_ms"], 1.0)

            # 100% loss must fail and not increment rx_pkts
            before_rx = drv._port_counters[("pc1", 1)]["rx_pkts"]
            before_tx = drv._port_counters[("pc1", 1)]["tx_pkts"]
            drv.port_config("pc1", 1, {"loss": 100})
            res_loss = drv.port_ping_test("pc1", 1)
            self.assertFalse(res_loss["ok"])
            self.assertEqual(res_loss["loss"], 100)
            self.assertEqual(res_loss["rx_pkts"], 0)
            self.assertEqual(drv._port_counters[("pc1", 1)]["rx_pkts"], before_rx)
            self.assertEqual(drv._port_counters[("pc1", 1)]["tx_pkts"], before_tx + 4)
        finally:
            drv.stop()

    def test_ping_and_traceroute_respect_propagation_delay_and_reverse_path(self):
        drv = DemoDriver(EventBus())
        drv.start(_demo_project(delay="25ms", bw=10))
        try:
            # 2 hops * 25ms one-way = 50ms one-way -> >= 100ms round-trip
            p = drv.ping("pc1", "pc2", count=4)
            self.assertTrue(p["ok"])
            self.assertGreaterEqual(p["rtt_min_ms"], 100.0)
            self.assertLessEqual(p["rtt_min_ms"], p["rtt_avg_ms"])
            self.assertLessEqual(p["rtt_avg_ms"], p["rtt_max_ms"])

            tr = drv.traceroute("pc1", "pc2")
            self.assertTrue(tr["ok"])
            self.assertEqual(len(tr["hops"]), 2)
            self.assertGreaterEqual(tr["hops"][0]["rtt_ms"], 50.0)
            self.assertGreaterEqual(tr["hops"][1]["rtt_ms"], 100.0)
            self.assertGreaterEqual(tr["hops"][1]["rtt_ms"], tr["hops"][0]["rtt_ms"])
            self.assertGreaterEqual(tr["total_delay_ms"], 100.0)

            # Remove reverse route on pc2 -> reply fails -> ping must fail
            drv.project["devices"]["pc2"]["config"].pop("gateway")
            p_asym = drv.ping("pc1", "pc2", count=2)
            self.assertFalse(p_asym["ok"])
            self.assertEqual(p_asym["loss_pct"], 100.0)
        finally:
            drv.stop()

    def test_dropped_packets_not_counted_as_rx_or_throughput_and_bw_capped(self):
        drv = DemoDriver(EventBus())
        # 1 Mbps link
        drv.start(_demo_project(delay="5ms", bw=1))
        try:
            # Send a dropped packet: must increment tx & drops, NOT rx or _traffic
            drv._pkt("l1", "ab", "TCP", "drop test", size=1500, dropped=True)
            self.assertEqual(drv._traffic.get("l1", [0, 0]), [0, 0])
            self.assertEqual(drv._port_counters[("pc1", 1)]["tx_pkts"], 1)
            self.assertEqual(drv._port_counters[("pc1", 1)]["drops"], 1)
            self.assertEqual(drv._port_counters[("r1", 1)]["rx_pkts"], 0)

            # Inject 300 KB (> 1 Mbps = 125 KB/s) into _traffic and verify _compute_link_stats caps it
            with drv._stats_lock:
                drv._traffic["l1"] = [300_000, 200_000]
                drv._traffic_pkts["l1"] = [200, 150]
                drv._link_drops["l1"] = 1

            stats = drv._compute_link_stats(drv.project)
            l1_stats = stats["l1"]
            self.assertLessEqual(l1_stats["ab_bps"], 1_000_000.0)
            self.assertLessEqual(l1_stats["ba_bps"], 1_000_000.0)
            self.assertLessEqual(l1_stats["util"], 1.0)
            self.assertGreater(l1_stats["drops"], 1)
        finally:
            drv.stop()


class TrafficGenPhysicsTests(unittest.TestCase):
    def test_congestion_loop_never_requests_unlimited_0k_rate(self):
        from traffic_gen import TrafficGen

        gen = object.__new__(TrafficGen)
        gen.clients = {"c0": types.SimpleNamespace(name="c0", IP=lambda: "10.0.0.1")}
        gen.servers = {"srv0": types.SimpleNamespace(name="srv0", IP=lambda: "10.0.1.1")}
        gen._client_index = {"c0": 0}
        gen._host_cc = {}
        gen._sim_start = 0.0
        gen.topo = {"links": {"l1": {"bw": 0.001}}}  # 1 Kbps -> 0.3 * 1K < 1K
        gen._running = True
        gen._get_load_factor = lambda: 0.9
        gen._log_event = lambda *a, **kw: None
        cmds = []

        def fake_cmd(_h, cmd):
            cmds.append(cmd)
            gen._running = False
            return ""

        gen._safe_cmd = fake_cmd
        with patch("traffic_gen.time.sleep"):
            gen._congestion_loop()
        self.assertTrue(cmds)
        self.assertIn("-b 1K", cmds[0])

    def test_dns_loop_stage_time_ge_base_rtt_and_failed_ping_logs_servfail(self):
        from traffic_gen import TrafficGen

        gen = object.__new__(TrafficGen)
        gen.clients = {"c0": types.SimpleNamespace(name="c0", IP=lambda: "10.0.0.1")}
        gen.servers = {"dns1": types.SimpleNamespace(name="dns1", IP=lambda: "10.0.1.53")}
        gen._dns_cache = {}
        gen._running = True
        entries = []
        gen._append_dns = entries.append

        def fake_ping(_h, _cmd):
            gen._running = False
            return "64 bytes from 10.0.1.53: icmp_seq=1 ttl=64 time=12.0 ms\nRC=0"

        gen._safe_cmd = fake_ping
        with patch("traffic_gen.time.sleep"), patch("traffic_gen.random.uniform", side_effect=lambda a, b: a):
            gen._dns_loop()
        self.assertTrue(entries)
        for e in entries:
            self.assertGreaterEqual(e["response_time_ms"], 12.0)

        # Unreachable DNS server -> SERVFAIL
        gen._dns_cache = {}
        gen._running = True
        entries.clear()

        def fake_ping_fail(_h, _cmd):
            gen._running = False
            return "100% packet loss\nRC=1"

        gen._safe_cmd = fake_ping_fail
        with patch("traffic_gen.time.sleep"):
            gen._dns_loop()
        final = [e for e in entries if e["stage"] == "authoritative"]
        self.assertTrue(final)
        self.assertEqual(final[0]["rcode"], "SERVFAIL")


class ImpairmentsPhysicsTests(unittest.TestCase):
    def test_impairment_adds_to_base_delay_and_clamps_loss(self):
        from impairments import IMPAIRMENT_EVENTS, Impairments

        tmp = tempfile.TemporaryDirectory()
        try:
            s1, s2 = types.SimpleNamespace(name="s1"), types.SimpleNamespace(name="s2")
            link = types.SimpleNamespace(
                intf1=types.SimpleNamespace(name="s1-eth1", node=s1),
                intf2=types.SimpleNamespace(name="s2-eth1", node=s2),
            )
            imp = Impairments(types.SimpleNamespace(links=[link]))
            imp._log = str(Path(tmp.name, "imp.jsonl"))

            cmds = []
            with patch("impairments.locked_cmd", side_effect=lambda _n, c: cmds.append(c) or ""), \
                 patch("impairments.get_base_netem", return_value="delay 50.0ms 2.0ms loss 1.0% limit 200"):
                for ev_name in ("congestion", "packet_reorder", "duplicate", "buffer_bloat"):
                    ev = dict(next(e for e in IMPAIRMENT_EVENTS if e["name"] == ev_name))
                    if ev_name == "congestion":
                        ev["loss"] = (150, 150)  # test upper clamping to 100%
                    cmds.clear()
                    imp._claim("s1-eth1")
                    imp._apply(link, ev, 5, ("s1-eth1",))
                    be_cmd = next(c for c in cmds if "parent 1:30" in c)
                    # Delay must remain >= 50ms base link delay
                    import re
                    m_d = re.search(r"delay\s+([\d.]+)ms", be_cmd)
                    self.assertIsNotNone(m_d, be_cmd)
                    self.assertGreaterEqual(float(m_d.group(1)), 50.0)
                    # Limit must be preserved
                    self.assertIn("limit 200", be_cmd)
                    if ev_name == "congestion":
                        m_l = re.search(r"loss\s+([\d.]+)%", be_cmd)
                        self.assertIsNotNone(m_l)
                        self.assertLessEqual(float(m_l.group(1)), 100.0)
                        self.assertGreaterEqual(float(m_l.group(1)), 0.0)
                    imp.stop()
                    imp._stop_evt.clear()
        finally:
            tmp.cleanup()


class TelemetryPhysicsTests(unittest.TestCase):
    def test_tcp_synthetic_stream_monotonic_retrans_and_rtt_ge_base(self):
        prev_retrans = 0
        for step in range(120):
            t = step * 0.5
            s = TCPInfoCollector.generate_synthetic_stream("s1", t=t, base_rtt_ms=40.0, bottleneck_bps=10_000_000.0)
            self.assertGreaterEqual(s["rtt_ms"], 40.0)
            self.assertGreaterEqual(s["total_retrans"], prev_retrans)
            self.assertLessEqual(s["delivery_rate_bps"], 10_000_000.0)
            self.assertGreaterEqual(s["bytes_acked"], 0)
            prev_retrans = s["total_retrans"]

        neg = TCPInfoCollector.simulate_sample(step=-5, base_rtt=-3.0)
        self.assertGreater(neg.rtt_ms, 0.0)
        self.assertGreaterEqual(neg.bytes_acked, 0)

    def test_queue_tracker_monotonic_counters_and_backlog_within_limit(self):
        qt = QueueTracker()
        prev_by_qid = {}
        for step in range(40):
            samples = qt.simulate_step(elapsed=step * 0.8)
            for s in samples:
                # Backlog must never exceed configured limit
                if s.limit is not None and s.limit > 0:
                    if s.limit_unit == "b":
                        self.assertLessEqual(s.backlog_bytes, s.limit)
                    else:
                        self.assertLessEqual(s.backlog_packets, s.limit)
                self.assertLessEqual(s.occupancy_pct, 100.0)
                self.assertGreaterEqual(s.occupancy_pct, 0.0)

                prev = prev_by_qid.get(s.queue_id)
                if prev is not None:
                    self.assertGreaterEqual(s.bytes_sent, prev.bytes_sent)
                    self.assertGreaterEqual(s.packets_sent, prev.packets_sent)
                    self.assertGreaterEqual(s.dropped, prev.dropped)
                    self.assertGreaterEqual(s.overlimits, prev.overlimits)
                    self.assertGreaterEqual(s.early_drops, prev.early_drops)
                    self.assertGreaterEqual(s.ecn_marks, prev.ecn_marks)
                prev_by_qid[s.queue_id] = s

    def test_int_simulator_causal_timestamps_and_bounded_utilization(self):
        sim = INTSimulator(INTTelemetryCollector())
        hdr, rep = sim.simulate_path(
            path=["s1", "s2", "s3"],
            base_hop_latency_us=10.0,
            burst_switch="s1",
            burst_size_pkts=200,
            traffic_load_pct=150.0,
        )
        self.assertTrue(hdr.d_flag)
        for i, hop in enumerate(rep.hops):
            self.assertGreaterEqual(hop.tx_utilization_pct, 0.0)
            self.assertLessEqual(hop.tx_utilization_pct, 100.0)
            self.assertLessEqual(hop.queue_occupancy_pkts, 150)
            self.assertGreaterEqual(hop.egress_tstamp_ns, hop.ingress_tstamp_ns)
            if i > 0:
                self.assertGreaterEqual(hop.ingress_tstamp_ns, rep.hops[i - 1].egress_tstamp_ns)

        # Negative inputs must not yield negative utilization or latency
        _, rep_neg = sim.simulate_path(["s1", "s2"], base_hop_latency_us=-5.0, burst_size_pkts=-10, traffic_load_pct=-25.0)
        for hop in rep_neg.hops:
            self.assertGreaterEqual(hop.tx_utilization_pct, 0.0)
            self.assertGreater(hop.hop_latency_us, 0.0)

    def test_comparison_100pct_loss_zero_throughput_and_10g_queuing(self):
        for algo in ("bbr", "cubic", "reno"):
            res = TelemetryComparator._model_algorithm_metrics(algo, 100_000_000.0, 20.0, 100.0, 200)
            self.assertEqual(res["delivery_rate_bps"], 0.0)

        q10g = TelemetryComparator.compare_queuing("pfifo", "fq_codel", link_bps=10_000_000_000.0, load_pct=130.0)
        self.assertGreater(q10g["comparison"]["sojourn_time_ms"]["reduction_pct"], 0.0)

    def test_prometheus_uses_monotonic_port_counters_on_demo_driver(self):
        proj = _demo_project(delay="2ms", bw=50)
        drv = DemoDriver(EventBus())
        drv.start(proj)
        try:
            drv.port_ping_test("pc1", 1)
            # Even after _traffic 1s window resets to {}, Prometheus counters must persist monotonically
            drv._traffic = {}
            out1 = generate_metrics(proj, driver=drv)
            self.assertIn('netlab_interface_tx_bytes_total{device="pc1",interface="pc1-eth1"} 336', out1)
            self.assertIn('netlab_interface_rx_bytes_total{device="pc1",interface="pc1-eth1"} 336', out1)

            drv.port_ping_test("pc1", 1)
            drv._traffic = {}
            out2 = generate_metrics(proj, driver=drv)
            self.assertIn('netlab_interface_tx_bytes_total{device="pc1",interface="pc1-eth1"} 672', out2)
        finally:
            drv.stop()

    def test_udp_jitter_reordering_does_not_double_count_losses_and_pcap_negative_ts(self):
        jt = UDPJitterTracker()
        jt.update("s1", 1.00, seq=1, transit_ms=10.0)
        jt.update("s1", 1.02, seq=2, transit_ms=10.0)
        jt.update("s1", 1.04, seq=5, transit_ms=10.0)  # lost = 2 (3,4)
        jt.update("s1", 1.05, seq=3, transit_ms=10.0)  # out of order
        r_next = jt.update("s1", 1.06, seq=6, transit_ms=10.0)  # must NOT count seq=5 as lost again!
        self.assertEqual(r_next["lost_pkts"], 2)

        w = PCAPWriter()
        w.write_packet(b"\x00" * 60, timestamp=-10.0)
        self.assertGreater(len(w.to_bytes()), 24)


if __name__ == "__main__":
    unittest.main()
