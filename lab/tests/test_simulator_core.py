"""Root simulator regressions (traffic_gen, impairments, controller) — no Mininet needed."""

import json
import os
import stat
import tempfile
import time
import types
import unittest
from pathlib import Path
from unittest.mock import patch


def _host(name, ip):
    return types.SimpleNamespace(name=name, IP=lambda ip=ip: ip)


def _generator(clients=2, servers=1):
    from traffic_gen import TrafficGen
    gen = object.__new__(TrafficGen)
    gen.clients = {f"c{i}": _host(f"c{i}", f"10.0.0.{i + 1}") for i in range(clients)}
    gen.servers = {f"srv{i}": _host(f"srv{i}", f"10.0.1.{i + 1}") for i in range(servers)}
    gen._client_index = {n: i for i, n in enumerate(gen.clients)}
    gen._host_cc = {}
    gen._sim_start = time.time()
    return gen


class TrafficGenTests(unittest.TestCase):
    def test_tcp_state_count_is_not_capped_and_matches_first_column(self):
        from traffic_gen import TrafficGen
        header = "State Recv-Q Send-Q Local Address:Port Peer Address:Port"
        lines = [header] + ["ESTAB 0 0 10.0.0.1:5201 10.0.0.2:40000"] * 45 \
            + ["CLOSE-WAIT 0 0 10.0.0.1:80 10.0.0.3:5000", "LISTEN 0 128 0.0.0.0:80 0.0.0.0:*"]
        states = TrafficGen._count_tcp_states("\n".join(lines))
        self.assertEqual(states["ESTAB"], 45)
        self.assertEqual(states["CLOSE-WAIT"], 1)
        self.assertEqual(states["LISTEN"], 1)
        self.assertEqual(states["CLOSED"], 0)
        self.assertEqual(states["CLOSING"], 0)

    def test_concurrent_flows_use_distinct_iperf_ports(self):
        from traffic_gen import PORT_ABR, PORT_APP_TCP, PORT_APP_UDP, PORT_BACKGROUND, PORT_EXFIL
        gen = _generator(clients=5)
        clients = list(gen.clients.values())
        burst = [gen._burst_port(c) for c in clients]
        congestion = [gen._congestion_port(c) for c in clients]
        fixed = {PORT_APP_TCP, PORT_APP_UDP, PORT_BACKGROUND, PORT_ABR, PORT_EXFIL}
        all_ports = burst + congestion
        self.assertEqual(len(set(all_ports)), len(all_ports))
        self.assertFalse(fixed & set(all_ports))

    def test_app_loop_never_requests_unlimited_rate(self):
        gen = _generator()
        gen._running = True
        gen._get_load_factor = lambda: 0.1
        gen._iperf_connected = lambda out: False
        commands = []

        def execute(_host, command):
            commands.append(command)
            gen._running = False
            return ""
        gen._safe_cmd = execute
        # dns: (5, 20) * 0.1 -> int() == 0 before the fix ("-b 0K" = unlimited in iperf3)
        with patch("traffic_gen.TRAFFIC_MIX", [("dns", 1.0, "udp", (5, 5))]), \
                patch("traffic_gen.time.sleep"):
            gen._app_loop()
        self.assertIn("-b 1K", commands[0])

    def test_abr_failed_segment_is_logged_as_disconnected(self):
        gen = _generator(clients=1)
        gen._running = True
        gen._get_load_factor = lambda: 1.0
        events, commands = [], []
        gen._log_event = lambda *a, **kw: events.append((a, kw))

        def execute(_host, command):
            commands.append(command)
            if len(commands) >= 3:
                gen._running = False
            return "iperf3: error - unable to connect to server: Connection refused"
        gen._safe_cmd = execute
        with patch("traffic_gen.time.sleep"), patch("traffic_gen.random.random", return_value=0), \
                patch("traffic_gen.random.randint", side_effect=lambda a, b: a):
            gen._adaptive_bitrate_loop()
        self.assertTrue(events)
        for _args, kw in events:
            self.assertFalse(kw["connected"])
            self.assertTrue(kw["rebuffer"])
        self.assertIn(" -R -n ", commands[0])


class _FakeIntf:
    def __init__(self, name, node):
        self.name, self.node = name, node


class _FakeLink:
    def __init__(self, a, b):
        self.intf1 = _FakeIntf(f"{a.name}-eth1", a)
        self.intf2 = _FakeIntf(f"{b.name}-eth1", b)


class ImpairmentTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        from impairments import Impairments
        s1, s2 = types.SimpleNamespace(name="s1"), types.SimpleNamespace(name="s2")
        self.link = _FakeLink(s1, s2)
        self.imp = Impairments(types.SimpleNamespace(links=[self.link]))
        self.imp._log = str(Path(self.tmp.name, "impairments.jsonl"))

    def tearDown(self):
        self.imp._stop_evt.set()
        self.tmp.cleanup()

    def _events(self):
        p = Path(self.imp._log)
        return [json.loads(l)["event"] for l in p.read_text().splitlines()] if p.exists() else []

    def test_failed_apply_logs_nothing_and_releases_interface(self):
        from impairments import IMPAIRMENT_EVENTS
        event = next(e for e in IMPAIRMENT_EVENTS if e["name"] == "buffer_bloat")
        with patch("impairments.locked_cmd", side_effect=RuntimeError("tc failed")):
            ifnames = (self.link.intf1.name,)
            self.assertTrue(self.imp._claim(*ifnames))
            with self.assertRaises(RuntimeError):
                self.imp._apply(self.link, event, 5, ifnames)
        self.assertEqual(self._events(), [])

    def test_overlapping_event_on_busy_interface_is_skipped(self):
        self.assertTrue(self.imp._claim("s1-eth1"))
        self.assertFalse(self.imp._claim("s1-eth1"))
        self.assertFalse(self.imp._claim("s1-eth1", "s2-eth1"))
        self.imp._release("s1-eth1")
        self.assertTrue(self.imp._claim("s1-eth1", "s2-eth1"))

    def test_stop_restores_immediately_and_logs_end(self):
        from impairments import IMPAIRMENT_EVENTS
        event = next(e for e in IMPAIRMENT_EVENTS if e["name"] == "duplicate")
        cmds = []
        with patch("impairments.locked_cmd", side_effect=lambda n, c: cmds.append(c) or ""), \
                patch("impairments.get_base_netem", return_value="delay 1.0ms 0.0ms loss 0% limit 100"):
            ifnames = (self.link.intf1.name,)
            self.imp._claim(*ifnames)
            self.imp._apply(self.link, event, 60, ifnames)
            started = time.monotonic()
            self.imp.stop()
            self.assertLess(time.monotonic() - started, 5)
        self.assertEqual(self._events(), ["duplicate", "duplicate_end"])
        self.assertIn("delay 1.0ms 0.0ms loss 0% limit 100", cmds[-1])
        self.assertTrue(self.imp._claim(*ifnames), "interface released after restore")


class ControllerTests(unittest.TestCase):
    def test_controller_app_lives_in_private_directory(self):
        import controller
        captured = {}

        def fake_popen(argv, **_kw):
            captured["argv"] = argv
            return types.SimpleNamespace()
        manager = ["/usr/bin/python3", "-m", "os_ken.cmd.manager"]
        with patch("controller.find_ryu", return_value=manager), \
                patch("controller.subprocess.Popen", side_effect=fake_popen), \
                patch("controller._drain_proc"):
            controller.start_controller("ryu", port=6633)
        argv = captured["argv"]
        self.assertEqual(argv[:3], manager)
        monitor = argv[-1]
        self.assertNotEqual(monitor, "/tmp/transport_monitor.py")
        self.assertEqual(os.path.basename(monitor), "transport_monitor.py")
        ctrl_dir = os.path.dirname(monitor)
        self.assertEqual(stat.S_IMODE(os.stat(ctrl_dir).st_mode), 0o700)
        self.assertTrue(Path(monitor).exists())


if __name__ == "__main__":
    unittest.main()
