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


# ───────────────── Path traversal, symlinks, DoS, Origin/Token audit tests ─────────────────
class SymlinkAndPathContainmentTests(unittest.TestCase):
    """Loyiha, blueprint, automation va export endpointlarda symlink/traversal himoyasi."""

    def test_project_symlink_outside_root_rejected_and_not_listed(self):
        import os
        import tempfile
        from pathlib import Path
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            proj_dir = root / "projects"
            proj_dir.mkdir()
            outside = root / "secret.json"
            outside.write_text('{"secret": true}', encoding="utf-8")
            sym = proj_dir / "escape.json"
            os.symlink(outside, sym)

            with patch("lab.server.PROJECTS_DIR", str(proj_dir)), \
                    TestClient(create_app("demo")) as client:
                listed = client.get("/api/projects").json()["projects"]
                self.assertEqual([p["name"] for p in listed], [])
                self.assertEqual(client.get("/api/projects/escape").status_code, 400)
                self.assertEqual(client.put("/api/projects/escape", json={"devices": {}, "links": {}}).status_code, 400)
                self.assertEqual(client.delete("/api/projects/escape").status_code, 400)
                # Outside file must remain untouched
                self.assertEqual(outside.read_text(encoding="utf-8"), '{"secret": true}')

    def test_project_trailing_newline_rejected(self):
        with TestClient(create_app("demo")) as client:
            resp = client.get("/api/projects/valid_name%0A")
            self.assertEqual(resp.status_code, 400)

    def test_automation_resolve_project_rejects_symlink_escape(self):
        import os
        import tempfile
        from pathlib import Path
        from unittest.mock import patch
        from fastapi import HTTPException

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            proj_dir = root / "projects"
            ex_dir = root / "examples"
            proj_dir.mkdir()
            ex_dir.mkdir()
            outside = root / "secret.json"
            outside.write_text('{"leak": 1}', encoding="utf-8")
            os.symlink(outside, proj_dir / "leak.json")

            with patch("lab.automation.api.PROJECTS_DIR", str(proj_dir)), \
                    patch("lab.automation.api.EXAMPLES_DIR", str(ex_dir)):
                with self.assertRaises(HTTPException) as ctx:
                    _resolve_project(None, "leak")
                self.assertEqual(ctx.exception.status_code, 400)

    def test_ansible_and_terraform_export_reject_invalid_project_name(self):
        with TestClient(create_app("demo")) as client:
            for url in ("/api/automation/ansible?name=../evil", "/api/automation/terraform?name=../evil"):
                r = client.get(url)
                self.assertEqual(r.status_code, 400, url)

    def test_geo_blueprint_and_scale_load_reject_symlink_overwrite(self):
        import os
        import tempfile
        from pathlib import Path
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            proj_dir = root / "projects"
            proj_dir.mkdir()
            outside = root / "outside.json"
            outside.write_text("KEEP", encoding="utf-8")
            os.symlink(outside, proj_dir / "global_transcontinental.json")
            os.symlink(outside, proj_dir / "tashkent_metro_64.json")

            with patch("lab.server.PROJECTS_DIR", str(proj_dir)), \
                    TestClient(create_app("demo")) as client:
                r1 = client.post("/api/geo/blueprints/global_transcontinental/load?start=false")
                self.assertEqual(r1.status_code, 400)
                r2 = client.post("/api/geo/scale/load?start=false", json={"topology": "tashkent_metro_64"})
                # scale/load catches driver/save error into driver_note OR fails cleanly; outside file must NOT be overwritten
                self.assertEqual(outside.read_text(encoding="utf-8"), "KEEP")


class ContentDispositionSanitizationTests(unittest.TestCase):
    """Export va report endpointlarida Content-Disposition header injection'ga qarshi testlar."""

    def test_converter_export_sanitizes_filename(self):
        with TestClient(create_app("demo")) as client:
            proj = {"name": '../../evil"\r\nX-Injected: 1', "devices": {"r1": {"type": "router"}}, "links": {}}
            for url in ("/api/convert/export/cml", "/api/convert/export/cisco", "/api/convert/export/clab"):
                r = client.post(url, json=proj)
                self.assertEqual(r.status_code, 200, url)
                cd = r.headers.get("content-disposition", "")
                self.assertNotIn("..", cd)
                self.assertNotIn("\r", cd)
                self.assertNotIn("\n", cd)
                self.assertEqual(cd.count('"'), 2)
                self.assertNotIn("x-injected", {k.lower() for k in r.headers})

    def test_automation_pyats_post_sanitizes_filename(self):
        with TestClient(create_app("demo")) as client:
            proj = {"name": '../../bad"\nInjected', "devices": {"r1": {"type": "router"}}, "links": {}}
            r = client.post("/api/automation/pyats/testbed", json=proj)
            self.assertEqual(r.status_code, 200)
            cd = r.headers.get("content-disposition", "")
            self.assertNotIn("..", cd)
            self.assertNotIn("\n", cd)

    def test_report_latex_and_pcap_sanitize_filename(self):
        with TestClient(create_app("demo")) as client:
            r1 = client.post("/api/reports/latex", json={"run": {"run_id": '../../evil"\r\nX', "status": "done", "flows": {}}})
            self.assertEqual(r1.status_code, 200)
            cd1 = r1.headers.get("content-disposition", "")
            self.assertNotIn("..", cd1)
            self.assertNotIn("\r", cd1)

            r2 = client.get('/api/telemetry/pcap/link/l1";evil=1')
            self.assertEqual(r2.status_code, 200)
            cd2 = r2.headers.get("content-disposition", "")
            self.assertNotIn(";", cd2.split("filename=")[-1])


class RequestBodySizeDoSTests(unittest.TestCase):
    """Katta so'rov tanalari (DoS) 413 bilan rad etilishini tekshiradi."""

    def test_server_rejects_oversized_body_with_and_without_content_length(self):
        app = create_app("demo", max_body_bytes=512)
        with TestClient(app) as client:
            # 1. Oversized payload (TestClient sets Content-Length)
            r1 = client.post("/api/validate", json={"pad": "x" * 1024})
            self.assertEqual(r1.status_code, 413)
            # 2. Invalid Content-Length
            r2 = client.post("/api/validate", content=b"{}", headers={"content-length": "not-a-number"})
            self.assertEqual(r2.status_code, 400)
            # 3. Small valid payload passes
            r3 = client.post("/api/validate", json={"devices": {}, "links": {}})
            self.assertEqual(r3.status_code, 200)

    def test_converter_rejects_oversized_upload_standalone(self):
        from unittest.mock import patch
        from fastapi import FastAPI
        from lab.converters.api import converters_router

        standalone = FastAPI()
        standalone.include_router(converters_router)
        with patch("lab.converters.api.MAX_CONVERTER_BODY_BYTES", 256), \
                TestClient(standalone) as client:
            r1 = client.post("/api/convert/import/cml", content=b"nodes:\n" + b"x" * 512)
            self.assertEqual(r1.status_code, 413)
            r2 = client.post("/api/convert/import/cml", files={"file": ("topo.yaml", b"x" * 512, "application/x-yaml")})
            self.assertEqual(r2.status_code, 413)
            r3 = client.post("/api/convert/export/cml", json={"devices": {"r1": {"type": "router"}}, "pad": "x" * 512})
            self.assertEqual(r3.status_code, 413)

    def test_qos_policy_rejects_oversized_body_standalone(self):
        from unittest.mock import patch
        from fastapi import FastAPI
        from lab.qos.api import qos_router

        standalone = FastAPI()
        standalone.include_router(qos_router)
        with patch("lab.qos.api.MAX_QOS_BODY_BYTES", 128), \
                TestClient(standalone) as client:
            r = client.post("/api/qos/policy", json={"name": "P", "description": "x" * 300})
            self.assertEqual(r.status_code, 413)


class MutationAuthAndWebSocketSecurityTests(unittest.TestCase):
    """Mutatsiya qiluvchi endpointlar va WebSocket'larda Origin/Host/Token himoyasi."""

    def test_sec_fetch_site_cross_site_rejected(self):
        with TestClient(create_app("demo")) as client:
            r = client.post("/api/net/stop", headers={"sec-fetch-site": "cross-site"})
            self.assertEqual(r.status_code, 403)

    def test_same_origin_rejects_empty_target_hostname(self):
        from lab.web_security import same_origin
        self.assertFalse(same_origin("http://:80", "ws://:80/ws/events"))

    def test_ipv6_host_allowed_in_no_token_mode(self):
        app = create_app("demo", None, allowed_hosts={"::1", "localhost"})
        with TestClient(app) as client:
            self.assertEqual(client.get("/api/info", headers={"host": "[::1]:8000"}).status_code, 200)
            self.assertEqual(client.get("/api/info", headers={"host": "evil.example"}).status_code, 400)

    def test_websockets_enforce_allowed_hosts_and_token_order(self):
        # DNS rebinding protection on WebSockets in --no-token mode
        app_no_tok = create_app("demo", None, allowed_hosts={"localhost", "testserver"})
        with TestClient(app_no_tok) as client:
            for endpoint in ("/ws/events", "/ws/telemetry", "/ws/term/pc1"):
                with self.assertRaises(WebSocketDisconnect) as ctx:
                    with client.websocket_connect(
                        endpoint,
                        headers={"host": "evil.attacker.com:8000", "origin": "http://evil.attacker.com:8000"},
                    ):
                        pass
                self.assertEqual(ctx.exception.code, 1008, endpoint)

        # Token checked before Origin on all server WebSockets (4401)
        app_tok = create_app("demo", "secret-tok")
        with TestClient(app_tok) as client:
            for endpoint in ("/ws/events", "/ws/telemetry", "/ws/term/pc1"):
                with self.assertRaises(WebSocketDisconnect) as ctx:
                    with client.websocket_connect(endpoint, headers={"origin": "http://evil.example"}):
                        pass
                self.assertEqual(ctx.exception.code, 4401, endpoint)

    def test_subrouter_mutations_require_token_and_origin(self):
        with TestClient(create_app("demo", token="sub-secret")) as client:
            for method, url, payload in (
                ("post", "/api/qos/simulate", {}),
                ("post", "/api/routing/bgp/traceroute", {}),
                ("post", "/api/geo/distance", {"city_a": "Tashkent", "city_b": "Frankfurt"}),
                ("post", "/api/automation/pyats/testbed", {"devices": {}}),
                ("post", "/api/convert/export/cml", {"devices": {}}),
            ):
                # Without token -> 401
                r_no_tok = getattr(client, method)(url, json=payload)
                self.assertEqual(r_no_tok.status_code, 401, url)
                # Foreign origin -> 403
                r_bad_orig = getattr(client, method)(url, json=payload, headers={"origin": "http://evil.example"})
                self.assertEqual(r_bad_orig.status_code, 403, url)


# ───────────────── FirewallGenerator, netlab --no-token, argv execution audit tests ─────────────────
class FirewallGeneratorSecurityTests(unittest.TestCase):
    """FirewallGenerator va lab/firewall.py qoida maydonlarida qat'iy validatsiya va argv."""

    def test_firewall_generator_rejects_injection_in_rule_fields(self):
        from lab.security.firewall_generator import FirewallGenerator, FirewallRule

        bad_cases = [
            {"src": "10.0.0.0/24; rm -rf /"},
            {"src": "--help"},
            {"dst": "10.0.0.1 $(id)"},
            {"in": "eth0; id"},
            {"in": "-eth0"},
            {"out": "eth1`whoami`"},
            {"out": "eth1 eth2"},
            {"proto": "tcp; ls"},
            {"state": "new|id"},
            {"dport": "80; id"},
            {"dport": True},
            {"dport": " 80 "},
            {"sport": "-80"},
            {"port": "443;reboot"},
            {"comment": 'bad"quote'},
            {"comment": "bad$(cmd)"},
            {"reject_with": "tcp-reset; id"},
        ]
        for bad in bad_cases:
            fw = FirewallGenerator()
            rule = {"chain": "forward", "action": "accept", **bad}
            with self.assertRaises(ValueError, msg=f"FirewallGenerator.add_rule rad etishi kerak: {bad!r}"):
                fw.add_rule(rule)

        # Direct FirewallRule mutation also blocked at generate_* time
        fw2 = FirewallGenerator()
        fw2.rules.append(FirewallRule(chain="forward", action="accept", src="10.0.0.1; id"))
        for fn in (fw2.generate_iptables, fw2.generate_iptables_argv, fw2.generate_nftables):
            with self.assertRaises(ValueError):
                fn()

    def test_firewall_generator_rejects_injection_in_nat_and_port_forward(self):
        from lab.security.firewall_generator import FirewallGenerator

        fw = FirewallGenerator()
        with self.assertRaises(ValueError):
            fw.add_port_forward(ext_port=80, int_ip="10.0.0.1; id", int_port=80)
        with self.assertRaises(ValueError):
            fw.add_port_forward(ext_port=80, int_ip="10.0.0.1", int_port=80, in_if="-eth0")
        with self.assertRaises(ValueError):
            fw.add_nat(out_if="eth0; id")
        with self.assertRaises(ValueError):
            fw.add_nat(out_if="eth0", src_net="10.0.0.0/24 -j ACCEPT")
        with self.assertRaises(ValueError):
            fw.add_nat(out_if="eth0", snat_ip="1.2.3.4$(id)")

    def test_firewall_generator_argv_and_api_400_on_injection(self):
        from lab.security.firewall_generator import FirewallGenerator

        fw = FirewallGenerator()
        fw.add_rule({"chain": "forward", "action": "accept", "proto": "tcp", "src": "10.0.1.0/24",
                     "dst": "10.0.2.10/32", "in": "eth1", "out": "eth2", "dport": 443, "state": "new"})
        argvs = fw.generate_iptables_argv()
        self.assertTrue(len(argvs) > 0)
        self.assertTrue(all(isinstance(a, list) and all(isinstance(x, str) for x in a) for a in argvs))
        self.assertTrue(any(a[:3] == ["iptables", "-A", "FORWARD"] and "--dport" in a and "443" in a for a in argvs))

        with TestClient(create_app("demo")) as client:
            r1 = client.post("/api/security/firewall/generate", json={
                "rules": [{"chain": "forward", "action": "accept", "src": "10.0.0.1; reboot"}],
            })
            self.assertEqual(r1.status_code, 400)
            r2 = client.post("/api/security/firewall/generate", json={
                "dmz_preset": True,
                "wan_if": "eth0; id",
            })
            self.assertEqual(r2.status_code, 400)

    def test_lab_firewall_rejects_bool_spaced_port_and_null_byte(self):
        dev_bool = {"type": "router", "config": {"firewall": {"rules": [
            {"chain": "forward", "action": "accept", "proto": "tcp", "dport": True}
        ]}}}
        dev_space = {"type": "router", "config": {"firewall": {"rules": [
            {"chain": "forward", "action": "accept", "proto": "tcp", "dport": " 80 "}
        ]}}}
        dev_nul = {"type": "router", "config": {"firewall": {"rules": [
            {"chain": "forward", "action": "accept", "src": "10.0.0.1\x00"}
        ]}}}
        for dev in (dev_bool, dev_space, dev_nul):
            with self.assertRaises(ValueError):
                iptables_cmds(dev)
            with self.assertRaises(ValueError):
                iptables_argv(dev)


class NetlabNoTokenHostHeaderTests(unittest.TestCase):
    """lab/netlab.py --no-token rejimida Host sarlavhasi himoyasini TestClient bilan tekshiradi."""

    def _run_netlab_and_get_app(self, argv):
        import sys
        from unittest.mock import patch
        import lab.netlab as netlab_mod

        captured = {}

        def fake_uvicorn_run(app, **kwargs):
            captured["app"] = app
            captured["kwargs"] = kwargs

        with patch.object(sys, "argv", argv), \
                patch("uvicorn.run", side_effect=fake_uvicorn_run):
            netlab_mod.main()
        return captured["app"]

    def test_netlab_no_token_blocks_dns_rebinding_hosts(self):
        app = self._run_netlab_and_get_app(["netlab", "--driver", "demo", "--no-token"])
        with TestClient(app) as client:
            for bad_host in (
                "evil.attacker.com",
                "evil.attacker.com:8080",
                "evil.com@localhost:8080",
                "localhost/evil",
                "localhost:badport",
            ):
                r = client.get("/api/info", headers={"host": bad_host})
                self.assertEqual(r.status_code, 400, f"Host={bad_host!r} bloklanishi kerak")

            for ok_host in ("localhost", "localhost:8080", "127.0.0.1:8080", "[::1]:8080"):
                r = client.get("/api/info", headers={"host": ok_host})
                self.assertEqual(r.status_code, 200, f"Host={ok_host!r} ruxsat etilishi kerak")

    def test_netlab_with_token_allows_arbitrary_host_when_authorized(self):
        app = self._run_netlab_and_get_app(["netlab", "--driver", "demo", "--token", "cli-tok-123"])
        self.assertIsNone(app.state.allowed_hosts)
        with TestClient(app) as client:
            r_unauth = client.get("/api/info", headers={"host": "evil.attacker.com"})
            self.assertEqual(r_unauth.status_code, 401)
        with TestClient(app, cookies={"netlab_token": "cli-tok-123"}) as auth_client:
            r_auth = auth_client.get("/api/info", headers={"host": "evil.attacker.com"})
            self.assertEqual(r_auth.status_code, 200)


class ArgvExecutionRegressionTests(unittest.TestCase):
    """MininetDriver, cluster_cli, queue_tracker, routing_lpm shell emas argv ro'yxati ishlatadi."""

    def test_mininet_driver_apply_firewall_uses_iptables_argv(self):
        from types import SimpleNamespace
        from unittest.mock import MagicMock, patch
        from lab.drivers.mininet_driver import MininetDriver

        drv = MininetDriver.__new__(MininetDriver)
        drv.bus = MagicMock()
        node = MagicMock()
        node.pid = 4242
        drv.net = {"r1": node}
        dev = {"type": "router", "config": {"firewall": {"default": "drop", "rules": [
            {"chain": "forward", "action": "accept", "proto": "tcp", "dport": 80}
        ]}}}

        calls = []

        def fake_run(argv, **kwargs):
            calls.append((argv, kwargs))
            # Simulate -C returning 0 (jump rule already exists) so -I is skipped
            rc = 0 if len(argv) >= 5 and argv[3] == "iptables" and argv[4] == "-C" else 0
            return SimpleNamespace(returncode=rc, stdout="", stderr="")

        with patch("lab.drivers.mininet_driver._which", return_value="/usr/bin/mnexec"), \
                patch("lab.drivers.mininet_driver.subprocess.run", side_effect=fake_run):
            drv._apply_firewall("r1", dev)

        node.cmd.assert_not_called()
        self.assertTrue(len(calls) > 0)
        for argv, kwargs in calls:
            self.assertIsInstance(argv, list)
            self.assertEqual(argv[:3], ["/usr/bin/mnexec", "-a", "4242"])
            self.assertEqual(argv[3], "iptables")
            self.assertNotIn("shell", kwargs)
        self.assertFalse(any(a[4] == "-I" for a, _ in calls))

    def test_mininet_driver_nat_cmds_rejects_injection(self):
        from lab.drivers.mininet_driver import MininetDriver

        for bad in ("eth0; rm -rf /", "--help", "eth0 $(id)"):
            with self.assertRaises(ValueError, msg=bad):
                MininetDriver._nat_cmds({"nat": {"outside": bad}})

    def test_mininet_driver_ping_and_traceroute_use_argv(self):
        from types import SimpleNamespace
        from unittest.mock import MagicMock, patch
        from lab.drivers.mininet_driver import MininetDriver

        drv = MininetDriver.__new__(MininetDriver)
        drv.lock = __import__("threading").RLock()
        drv.project = {"devices": {"h1": {"config": {}}, "h2": {"config": {}}}}
        h1 = MagicMock()
        h1.pid = 1001
        h2 = MagicMock()
        h2.IP.return_value = "10.0.0.2"
        drv.net = {"h1": h1, "h2": h2}

        calls = []

        def fake_run(argv, **kwargs):
            calls.append(argv)
            return SimpleNamespace(returncode=0, stdout="", stderr="")

        with patch("lab.drivers.mininet_driver._which", return_value="/usr/bin/mnexec"), \
                patch("lab.drivers.mininet_driver.subprocess.run", side_effect=fake_run):
            drv.ping("h1", "h2", count=2, timeout=1.0)
            drv.traceroute("h1", "h2")

        h1.cmd.assert_not_called()
        self.assertEqual(calls[0], ["/usr/bin/mnexec", "-a", "1001", "ping", "-c", "2", "-W", "1", "10.0.0.2"])
        self.assertEqual(calls[1], ["/usr/bin/mnexec", "-a", "1001", "traceroute", "-n", "-w", "1", "-q", "1", "10.0.0.2"])

    def test_cluster_cli_no_bash_c_and_uses_argv(self):
        from types import SimpleNamespace
        from unittest.mock import MagicMock, patch
        from lab.cluster_cli import exec_single_device

        src = open("lab/cluster_cli.py", encoding="utf-8").read()
        self.assertNotIn('"bash", "-c"', src)

        node = MagicMock()
        node.pid = 4321
        driver = SimpleNamespace(
            running=True,
            name="real",
            project={"devices": {"r1": {"type": "router"}, "s1": {"type": "switch"}}},
            net={"r1": node, "s1": node},
        )

        calls = []

        def fake_run(argv, **kwargs):
            calls.append(argv)
            return SimpleNamespace(returncode=0, stdout="ok\n", stderr="")

        with patch("lab.cluster_cli.shutil.which", return_value="/usr/bin/mnexec"), \
                patch("lab.cluster_cli.subprocess.run", side_effect=fake_run):
            res1 = exec_single_device(driver, "r1", "show ip route $(whoami); id")
            res2 = exec_single_device(driver, "s1", "flows")
            res3 = exec_single_device(driver, "r1", 'echo "unclosed')

        self.assertTrue(res1["ok"])
        self.assertTrue(res2["ok"])
        self.assertFalse(res3["ok"])
        self.assertEqual(calls[0], ["/usr/bin/mnexec", "-a", "4321", "vtysh", "-N", "r1", "-c", "show ip route $(whoami); id"])
        self.assertEqual(calls[1], ["/usr/bin/mnexec", "-a", "4321", "ovs-ofctl", "-O", "OpenFlow13", "dump-flows", "s1"])

    def test_queue_tracker_and_routing_lpm_use_argv_with_mnexec(self):
        from types import SimpleNamespace
        from unittest.mock import MagicMock, patch
        from lab.routing_lpm import get_device_routes
        from lab.telemetry.queue_tracker import QueueTracker

        qt = QueueTracker()
        node = MagicMock()
        node.pid = 777
        # Unsafe dev name must be ignored without invoking subprocess/cmd
        self.assertEqual(qt.collect_interface_queues("eth0; id", node_obj=node), [])
        node.cmd.assert_not_called()

        qt_calls = []

        def fake_qt_run(argv, **kwargs):
            qt_calls.append(argv)
            return SimpleNamespace(returncode=0, stdout="", stderr="")

        with patch("lab.telemetry.queue_tracker.shutil.which", return_value="/usr/bin/mnexec"), \
                patch("lab.telemetry.queue_tracker.subprocess.run", side_effect=fake_qt_run):
            qt.collect_interface_queues("r1-eth0", node_obj=node)

        self.assertEqual(qt_calls[0], ["/usr/bin/mnexec", "-a", "777", "tc", "-s", "qdisc", "show", "dev", "r1-eth0"])
        self.assertEqual(qt_calls[1], ["/usr/bin/mnexec", "-a", "777", "tc", "-s", "class", "show", "dev", "r1-eth0"])

        lpm_calls = []

        def fake_lpm_run(argv, **kwargs):
            lpm_calls.append(argv)
            return SimpleNamespace(returncode=0, stdout="[]", stderr="")

        drv = SimpleNamespace(net={"r1": node})
        with patch("lab.routing_lpm.shutil.which", return_value="/usr/bin/mnexec"), \
                patch("lab.routing_lpm.subprocess.run", side_effect=fake_lpm_run):
            get_device_routes(None, drv, "r1")

        self.assertEqual(lpm_calls[0], ["/usr/bin/mnexec", "-a", "777", "vtysh", "-N", "r1", "-c", "show ip route json"])


if __name__ == "__main__":
    unittest.main()

