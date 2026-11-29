"""Xavfsizlik auditi topilmalari uchun regressiya testlari."""
import ast
import re
import unittest

from fastapi.testclient import TestClient
from starlette.websockets import WebSocketDisconnect

from lab.automation.api import _resolve_project
from lab.chaos import ChaosManager
from lab.firewall import validate_firewall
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


if __name__ == "__main__":
    unittest.main()
