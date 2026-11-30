"""Xavfsizlik auditi topilmalari uchun regressiya testlari."""
import ast
import re
import unittest

from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from lab.automation.api import _resolve_project
from lab.chaos import ChaosManager
from lab.firewall import validate_firewall, iptables_cmds, iptables_argv, _safe_field
from lab.server import create_app

ORIGIN = {"origin": "http://testserver"}


class WebSocketOriginTests(unittest.TestCase):
    def setUp(self):
        self.client = TestClient(create_app("demo", None))

    def test_missing_origin_rejected(self):
        with self.assertRaises(WebSocketDisconnect) as ctx:
            with self.client.websocket_connect("/ws/device/R1/cli"):
                pass
        self.assertEqual(ctx.exception.code, 1008)

    def test_foreign_origin_rejected(self):
        with self.assertRaises(WebSocketDisconnect) as ctx:
            with self.client.websocket_connect("/ws/device/R1/cli", headers={"origin": "http://evil.example"}):
                pass
        self.assertEqual(ctx.exception.code, 1008)

    def test_same_origin_accepted(self):
        with self.client.websocket_connect("/ws/device/R1/cli", headers=ORIGIN):
            pass

    def test_token_checked_before_origin(self):
        client = TestClient(create_app("demo", "secret"))
        with self.assertRaises(WebSocketDisconnect) as ctx:
            with client.websocket_connect("/ws/device/R1/cli", headers=ORIGIN):
                pass
        self.assertEqual(ctx.exception.code, 4401)


class ProjectNameTests(unittest.TestCase):
    def test_path_traversal_rejected(self):
        from fastapi import HTTPException
        for bad in ("../secret", "a/b", "..", "x.json", "a b"):
            with self.assertRaises(HTTPException) as ctx:
                _resolve_project(None, bad)
            self.assertEqual(ctx.exception.status_code, 400, bad)

    def test_safe_unknown_name_is_404(self):
        from fastapi import HTTPException
        with self.assertRaises(HTTPException) as ctx:
            _resolve_project(None, "no_such_project_xyz")
        self.assertEqual(ctx.exception.status_code, 404)


class ChaosBoundsTests(unittest.TestCase):
    def test_interval_and_duration_bounds(self):
        mgr = ChaosManager.__new__(ChaosManager)  # chegara tekshiruvi holatga bog'liq emas
        for interval, duration in ((0.001, 10), (1, 10**7), (-1, 10), (7200, 10)):
            with self.assertRaises(ValueError, msg=(interval, duration)):
                mgr.link_flapping(interval_s=interval, duration_s=duration)


class MacValidationTests(unittest.TestCase):
    def test_driver_validates_mac_before_shell(self):
        src = open("lab/drivers/mininet_driver.py", encoding="utf-8").read()
        ast.parse(src)
        block = src[src.index("# Live MAC update"):]
        block = block[:block.index("hardware MAC update failed")]
        self.assertLess(block.index("fullmatch"), block.index("node.cmd"))

    def test_mac_regex(self):
        rx = r"^([0-9a-f]{2}:){5}[0-9a-f]{2}$"
        self.assertTrue(re.fullmatch(rx, "02:00:00:11:22:33"))
        for bad in ("02:00:00:11:22:33; reboot", "02:00:00:11:22", "$(id)", "zz:00:00:11:22:33"):
            self.assertFalse(re.fullmatch(rx, bad), bad)


class FirewallValidationTests(unittest.TestCase):
    def test_bad_network_is_reported(self):
        project = {"devices": {"r1": {"type": "router", "config": {"firewall": {
            "default": "drop",
            "rules": [{"chain": "forward", "action": "accept", "proto": "tcp",
                       "src": "1.1.1.1; rm -rf /", "dst": "10.0.0.1/32", "dport": 80}]}}}}}
        self.assertTrue(any("src" in e and "noto'g'ri" in e for e in validate_firewall(project)))


# ───────────────── Firewall iptables injection ─────────────────
class FirewallIptablesInjectionTests(unittest.TestCase):
    """iptables_cmds va iptables_argv shell/argument injection'ga qarshi tekshiruv."""

    def _dev(self, rules):
        return {"type": "router", "config": {"firewall": {"default": "drop", "rules": rules}}}

    def test_shell_metachar_in_src(self):
        """Shell metabelgilari (;, |, $, `, ...) src/dst/in/out maydonlarida rad etiladi."""
        for bad_src in ("10.0.0.0/24; rm -rf /", "$(reboot)", "`whoami`", "10.0.0.0/24 | cat /etc/passwd"):
            dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                              "src": bad_src, "dst": "10.0.0.1/32", "dport": 80}])
            with self.assertRaises(ValueError, msg=f"src={bad_src!r} rad etilishi kerak"):
                iptables_cmds(dev)
            with self.assertRaises(ValueError, msg=f"src={bad_src!r} argv da ham rad"):
                iptables_argv(dev)

    def test_shell_metachar_in_dst(self):
        for bad_dst in ("10.0.0.1; reboot", "10.0.0.1$(id)"):
            dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                              "src": "10.0.0.0/24", "dst": bad_dst, "dport": 80}])
            with self.assertRaises(ValueError):
                iptables_cmds(dev)

    def test_argument_injection_in_interface(self):
        """Interfeys nomi '-' bilan boshlanishi argument injection bo'lishi mumkin."""
        dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                          "in": "--help", "dst": "10.0.0.1/32", "dport": 80}])
        with self.assertRaises(ValueError):
            iptables_cmds(dev)

    def test_space_in_field_rejected(self):
        dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                          "src": "10.0.0.0/24 -j ACCEPT", "dst": "10.0.0.1/32", "dport": 80}])
        with self.assertRaises(ValueError):
            iptables_cmds(dev)

    def test_bad_interface_name(self):
        for bad_if in ("eth0; ls", "eth0$(id)", "a b"):
            dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                              "in": bad_if, "dst": "10.0.0.1/32", "dport": 80}])
            with self.assertRaises(ValueError, msg=f"in={bad_if!r}"):
                iptables_cmds(dev)

    def test_bad_proto_rejected(self):
        dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp;ls"}])
        with self.assertRaises(ValueError):
            iptables_cmds(dev)

    def test_bad_state_rejected(self):
        dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                          "state": "new;reboot"}])
        with self.assertRaises(ValueError):
            iptables_cmds(dev)

    def test_valid_rule_passes(self):
        """To'g'ri qoida xatosiz ishlaydi."""
        dev = self._dev([{"chain": "forward", "action": "accept", "proto": "tcp",
                          "src": "10.0.0.0/24", "dst": "10.0.1.0/24", "dport": 80,
                          "in": "r1-eth0", "out": "r1-eth1", "state": "new"}])
        cmds = iptables_cmds(dev)
        self.assertTrue(any("NETLAB-FWD" in c for c in cmds))

    def test_argv_returns_lists(self):
        """iptables_argv har buyruqni argv ro'yxati sifatida qaytaradi."""
        dev = self._dev([{"chain": "forward", "action": "drop", "proto": "udp",
                          "src": "192.168.0.0/16", "dport": 53}])
        argv_list = iptables_argv(dev)
        for argv in argv_list:
            self.assertIsInstance(argv, list)
            self.assertTrue(all(isinstance(a, str) for a in argv))
        # Qoida argv sida bo'shliq yo'q (har element alohida)
        rule_argvs = [a for a in argv_list if "-A" in a and "NETLAB-FWD" in a]
        self.assertTrue(len(rule_argvs) >= 1)
        for argv in rule_argvs:
            for elem in argv:
                self.assertNotIn(" -", elem[1:] if len(elem) > 1 else "")

    def test_safe_field_rejects_metachar(self):
        for bad in ("a;b", "a|b", "$(cmd)", "`cmd`", "a&b", "a\nb"):
            with self.assertRaises(ValueError, msg=bad):
                _safe_field(bad, "test")

    def test_safe_field_rejects_leading_dash(self):
        with self.assertRaises(ValueError):
            _safe_field("--help", "test")

    def test_safe_field_rejects_space(self):
        with self.assertRaises(ValueError):
            _safe_field("a b", "test")

    def test_safe_field_accepts_valid(self):
        self.assertEqual(_safe_field("10.0.0.1/24", "test"), "10.0.0.1/24")
        self.assertEqual(_safe_field("r1-eth0.9", "test"), "r1-eth0.9")


# ───────────────── DNS rebinding (Host header) ─────────────────
class HostHeaderDNSRebindingTests(unittest.TestCase):
    """--no-token rejimida Host sarlavhasi tekshiriladi (DNS rebinding himoyasi)."""

    def test_evil_host_rejected_no_token(self):
        """allowed_hosts bilan yaratilgan app da yot Host sarlavhasi 400 qaytaradi."""
        app = create_app("demo", None, allowed_hosts={"localhost", "127.0.0.1"})
        client = TestClient(app, headers={"host": "evil.attacker.com"})
        r = client.get("/api/info")
        self.assertEqual(r.status_code, 400)
        self.assertIn("Host", r.text)

    def test_valid_host_accepted_no_token(self):
        """Ruxsat etilgan Host sarlavhasi bilan so'rov muvaffaqiyatli."""
        app = create_app("demo", None, allowed_hosts={"testserver", "localhost", "127.0.0.1"})
        client = TestClient(app)  # TestClient Host = testserver yuboradi
        r = client.get("/api/info")
        self.assertEqual(r.status_code, 200)

    def test_no_host_check_with_token(self):
        """Token bilan ishlayotganda Host tekshirilmaydi (token o'zi himoya)."""
        app = create_app("demo", "my-secret-token")
        client = TestClient(app, headers={"host": "evil.attacker.com"},
                            cookies={"netlab_token": "my-secret-token"})
        r = client.get("/api/info")
        self.assertEqual(r.status_code, 200)

    def test_host_with_port_stripped(self):
        """Host sarlavhasidan port olib tashlanib tekshiriladi."""
        app = create_app("demo", None, allowed_hosts={"127.0.0.1"})
        client = TestClient(app, headers={"host": "127.0.0.1:8080"})
        r = client.get("/api/info")
        self.assertEqual(r.status_code, 200)

    def test_no_allowed_hosts_allows_all_in_no_token(self):
        """allowed_hosts=None bo'lsa Host tekshirilmaydi (orqaga moslik)."""
        app = create_app("demo", None)
        client = TestClient(app, headers={"host": "anything.example.com"})
        r = client.get("/api/info")
        self.assertEqual(r.status_code, 200)


# ───────────────── Queue/TCP collector: argv safety ─────────────────
class QueueTrackerArgvTests(unittest.TestCase):
    """queue_tracker subprocess chaqiruvlari argv ro'yxati (split() emas) ishlatishini tekshiradi."""

    def test_collect_interface_queues_uses_argv_list(self):
        """collect_interface_queues subprocess.run ga ro'yxat uzatadi, f-string.split() emas."""
        import ast
        src = open("lab/telemetry/queue_tracker.py", encoding="utf-8").read()
        tree = ast.parse(src)
        # collect_interface_queues funktsiyasida subprocess.run chaqiruvlarini toping
        for node in ast.walk(tree):
            if isinstance(node, ast.Call):
                func = node.func
                if (isinstance(func, ast.Attribute) and func.attr == "run"
                        and isinstance(func.value, ast.Attribute) and func.value.attr == "subprocess"):
                    # Birinchi argument ro'yxat bo'lishi kerak
                    if node.args:
                        first_arg = node.args[0]
                        # .split() chaqiruvi bo'lmasligi kerak
                        self.assertNotIsInstance(first_arg, ast.Call,
                                                "subprocess.run ga .split() emas, argv ro'yxat bering")

    def test_no_f_string_split_in_queue_tracker(self):
        """queue_tracker.py da subprocess.run ga beriladigan f-string.split() yo'q."""
        src = open("lab/telemetry/queue_tracker.py", encoding="utf-8").read()
        # subprocess.run(cmd_qdisc.split(), ...) — bu pattern yo'q bo'lishi kerak
        import re
        pattern = re.compile(r"subprocess\.run\([^)]*\.split\(\)")
        self.assertFalse(pattern.search(src),
                         "queue_tracker.py da subprocess.run(x.split()) topildi — argv ro'yxat ishlating")

    def test_no_f_string_split_in_tcp_info(self):
        """tcp_info_collector.py da subprocess.run ga beriladigan .split() yo'q."""
        src = open("lab/telemetry/tcp_info_collector.py", encoding="utf-8").read()
        import re
        pattern = re.compile(r"subprocess\.run\([^)]*\.split\(\)")
        self.assertFalse(pattern.search(src),
                         "tcp_info_collector.py da subprocess.run(x.split()) topildi — argv ro'yxat ishlating")


if __name__ == "__main__":
    unittest.main()
