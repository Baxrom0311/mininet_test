import unittest
from fastapi.testclient import TestClient

from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.server import create_app
from lab.server_roles import (
    DEFAULT_PRESETS,
    SEVERITY_NAMES,
    SERVER_ROLES,
    apply_server_role,
    get_server_services,
    get_syslog_logs,
    log_syslog_message,
    process_aaa_auth,
    process_dns_query,
    process_http_request,
    process_mail_list,
    process_mail_send,
    process_ntp_query,
    process_tftp_transfer,
    server_inspect_sections,
)
from lab.services import resolve_dhcp, validate_services


def get_enterprise_server_project():
    return {
        "version": 1,
        "name": "enterprise_server_suite",
        "devices": {
            "srv1": {
                "id": 1,
                "type": "server",
                "x": 100,
                "y": 100,
                "config": {
                    "interfaces": {
                        "srv1-eth1": {"ip": "10.0.1.10/24"}
                    }
                }
            },
            "pc1": {
                "id": 2,
                "type": "host",
                "x": 300,
                "y": 100,
                "config": {
                    "interfaces": {
                        "pc1-eth1": {"ip": "dhcp"}
                    }
                }
            }
        },
        "links": {
            "l1": {
                "a": {"dev": "srv1", "port": 1},
                "b": {"dev": "pc1", "port": 1},
                "params": {"bw": 100, "delay": "1ms", "loss": 0, "jitter": "0ms", "queue": 1000, "medium": "wire", "qdisc": "fifo"}
            }
        }
    }


class TestServerServices(unittest.TestCase):

    def test_server_roles_and_presets_completeness(self):
        expected_roles = ["web", "dns", "dhcp", "syslog", "ntp", "tftp", "aaa", "mail", "multi"]
        for r in expected_roles:
            assert r in SERVER_ROLES
            cfg = {"interfaces": {"srv1-eth1": {"ip": "10.0.1.10/24"}}}
            apply_server_role(cfg, r)
            assert cfg["server_role"] == r
            info = get_server_services(cfg)
            assert info["role"] == r
            if r != "multi":
                assert r in info["active_services"]
            else:
                assert len(info["active_services"]) >= 8

        # Invalid role raises ValueError
        with self.assertRaises(ValueError):
            apply_server_role({}, "invalid_role")

    def test_http_request_processing_and_logging(self):
        cfg = {}
        apply_server_role(cfg, "web")

        # GET /
        res_root = process_http_request(cfg, url="/", method="GET", client_ip="10.0.1.20")
        assert res_root["status"] == 200
        assert "NetLab Web Server" in res_root["body"]

        # Custom HTML file
        cfg["services"]["web"]["files"]["/custom.html"] = "<h1>Custom Page</h1>"
        res_custom = process_http_request(cfg, url="/custom.html", method="GET", client_ip="10.0.1.21")
        assert res_custom["status"] == 200
        assert res_custom["body"] == "<h1>Custom Page</h1>"

        # POST / upload file or data endpoint
        cfg["services"]["web"]["files"]["/api/data"] = '{"ok": true}'
        res_post = process_http_request(cfg, url="/api/data", method="POST", body='{"key": "value"}', client_ip="10.0.1.22")
        assert res_post["status"] == 200

        # HEAD request
        res_head = process_http_request(cfg, url="/index.html", method="HEAD")
        assert res_head["status"] == 200
        assert res_head["body"] == ""
        assert "Content-Length" in res_head["headers"]

        # 404 Not Found
        res_404 = process_http_request(cfg, url="/notfound.html")
        assert res_404["status"] == 404

        # Access logs verification
        logs = cfg["services"]["web"]["logs"]
        assert len(logs) == 5
        assert logs[0]["client_ip"] == "10.0.1.20"
        assert logs[0]["method"] == "GET"

    def test_dns_queries_a_cname_and_reverse_ptr(self):
        cfg = {}
        apply_server_role(cfg, "dns")
        # Add CNAME and PTR
        cfg["services"]["dns"]["records"].extend([
            {"domain": "alias.lab", "type": "CNAME", "target": "web.lab", "ttl": 300},
            {"domain": "10.0.1.10.in-addr.arpa", "type": "PTR", "target": "web.lab", "ttl": 3600},
            {"domain": "corp.lab", "type": "MX", "target": "mail.corp.lab", "ttl": 3600},
            {"domain": "corp.lab", "type": "TXT", "target": "v=spf1 include:mail.corp.lab ~all", "ttl": 3600},
        ])

        # 1. A Record
        res_a = process_dns_query(cfg, domain="web.lab", qtype="A")
        assert res_a["status"] == "NOERROR"
        assert res_a["answers"][0]["target"] == "10.0.1.10"

        # 2. CNAME Record
        res_cname = process_dns_query(cfg, domain="alias.lab", qtype="A")
        assert res_cname["status"] == "NOERROR"
        types = [ans["type"] for ans in res_cname["answers"]]
        assert "CNAME" in types
        assert "A" in types

        # 3. PTR Reverse Lookup
        res_ptr = process_dns_query(cfg, domain="10.0.1.10", qtype="PTR")
        assert res_ptr["status"] == "NOERROR"
        assert any("web.lab" in ans["target"] or "dns.lab" in ans["target"] for ans in res_ptr["answers"])

        # 4. MX Record
        res_mx = process_dns_query(cfg, domain="corp.lab", qtype="MX")
        assert res_mx["status"] == "NOERROR"
        assert res_mx["answers"][0]["target"] == "mail.corp.lab"

        # 5. TXT Record
        res_txt = process_dns_query(cfg, domain="corp.lab", qtype="TXT")
        assert res_txt["status"] == "NOERROR"
        assert "v=spf1" in res_txt["answers"][0]["target"]

        # 6. NXDOMAIN
        res_nx = process_dns_query(cfg, domain="nonexistent.lab", qtype="A")
        assert res_nx["status"] == "NXDOMAIN"

    def test_dhcp_pools_and_option_6_resolution(self):
        enterprise_server_project = get_enterprise_server_project()
        cfg = enterprise_server_project["devices"]["srv1"]["config"]
        apply_server_role(cfg, "dhcp")
        cfg["services"]["dhcp"]["pools"] = [
            {
                "iface": "srv1-eth1",
                "start": "10.0.1.100",
                "end": "10.0.1.150",
                "gateway": "10.0.1.1",
                "dns": "10.0.1.10",
                "lease": 86400
            }
        ]

        errs = validate_services(enterprise_server_project)
        assert errs == []

        proj_res, leases = resolve_dhcp(enterprise_server_project)
        assert len(leases) == 1
        l = leases[0]
        assert l["client"] == "pc1"
        assert l["ip"] == "10.0.1.100"
        assert l["dns"] == "10.0.1.10"
        assert l["gateway"] == "10.0.1.1"

        # Check client config updated with DHCP lease
        pc = proj_res["devices"]["pc1"]["config"]
        assert pc["dns"] == "10.0.1.10"
        assert pc["gateway"] == "10.0.1.1"

    def test_syslog_severity_and_filtering(self):
        cfg = {}
        apply_server_role(cfg, "syslog")

        # Verify all severity levels 0 through 7
        for sev in range(8):
            assert sev in SEVERITY_NAMES
            log_syslog_message(
                cfg,
                source=f"dev{sev}",
                severity=sev,
                facility="LOCAL7" if sev % 2 == 0 else "SYS",
                message=f"System event severity {sev} ({SEVERITY_NAMES[sev]})"
            )

        assert len(cfg["services"]["syslog"]["buffer"]) == 8

        # Filter by min_severity (e.g. <= 3 for Critical/Error/Alert/Emerg)
        crit_logs = get_syslog_logs(cfg, min_severity=3)
        assert len(crit_logs) == 4
        for l in crit_logs:
            assert l["severity"] <= 3

        # Filter by facility
        sys_logs = get_syslog_logs(cfg, facility="SYS")
        assert len(sys_logs) == 4
        for l in sys_logs:
            assert l["facility"] == "SYS"

        # Filter by source
        dev0_logs = get_syslog_logs(cfg, source="dev0")
        assert len(dev0_logs) == 1
        assert dev0_logs[0]["source"] == "dev0"

    def test_tftp_file_transfer_simulation(self):
        cfg = {}
        apply_server_role(cfg, "tftp")

        # Pre-populated images
        c2900 = process_tftp_transfer(cfg, action="GET", filename="c2900-universalk9-mz.SPA.151-4.M4.bin")
        assert c2900["ok"] is True
        assert c2900["size"] == 33591452

        c3750 = process_tftp_transfer(cfg, action="GET", filename="c3750-ipservicesk9-mz.122-55.SE10.bin")
        assert c3750["ok"] is True
        assert c3750["size"] == 12845056

        cfg_file = process_tftp_transfer(cfg, action="GET", filename="router-running-config.cfg")
        assert cfg_file["ok"] is True
        assert "hostname router" in cfg_file["data"]

        # PUT new config
        put_ok = process_tftp_transfer(cfg, action="PUT", filename="backup-ios.cfg", data="service password-encryption\n!")
        assert put_ok["ok"] is True

        # Read back
        read_back = process_tftp_transfer(cfg, action="GET", filename="backup-ios.cfg")
        assert read_back["ok"] is True
        assert "service password-encryption" in read_back["data"]

        # Nonexistent file
        missing = process_tftp_transfer(cfg, action="GET", filename="not-found.bin")
        assert missing["ok"] is False

    def test_aaa_radius_authentication(self):
        cfg = {}
        apply_server_role(cfg, "aaa")

        # Admin user
        auth_admin = process_aaa_auth(cfg, username="admin", password="Cisco123!", secret="cisco123")
        assert auth_admin["authenticated"] is True
        assert auth_admin["privilege"] == 15

        # Operator user
        auth_op = process_aaa_auth(cfg, username="operator", password="Operator123!", secret="cisco123")
        assert auth_op["authenticated"] is True
        assert auth_op["privilege"] == 1

        # Bad password
        auth_bad = process_aaa_auth(cfg, username="admin", password="wrong", secret="cisco123")
        assert auth_bad["authenticated"] is False

        # Bad secret
        auth_secret = process_aaa_auth(cfg, username="admin", password="Cisco123!", secret="badsecret")
        assert auth_secret["authenticated"] is False

        # Unknown user
        auth_unknown = process_aaa_auth(cfg, username="nobody", password="Cisco123!", secret="cisco123")
        assert auth_unknown["authenticated"] is False

    def test_ntp_and_mail_simulation(self):
        cfg = {}
        apply_server_role(cfg, "multi")

        # NTP query
        ntp_res = process_ntp_query(cfg, client_ip="10.0.1.50")
        assert ntp_res["ok"] is True
        assert ntp_res["stratum"] == 1
        assert "reference" in ntp_res
        assert "timestamp" in ntp_res
        assert ntp_res["client_ip"] == "10.0.1.50"

        # Mail send and list
        mail_res = process_mail_send(
            cfg,
            sender="alice@corp.lab",
            recipient="admin@corp.lab",
            subject="Test Mail",
            body="Hello from enterprise lab."
        )
        assert mail_res["ok"] is True

        inbox = process_mail_list(cfg, recipient="admin@corp.lab")
        assert len(inbox) >= 2
        assert any(m["subject"] == "Test Mail" for m in inbox)

    def test_server_inspect_all_seven_sections(self):
        enterprise_server_project = get_enterprise_server_project()
        bus = EventBus()
        drv = DemoDriver(bus)
        drv.start(enterprise_server_project)
        try:
            insp = drv.inspect("srv1")
            titles = [s["title"] for s in insp["sections"]]

            required = [
                "Xizmatlar: Faol server profili va holati",
                "Web: HTTP so'rovlar jurnali (Access Log)",
                "DNS: Domen yozuvlari va so'rovlar",
                "DHCP: Faol lizinglar va manzillar hovuzi",
                "Syslog: Qabul qilingan tizim jurnallari (UDP 514)",
                "TFTP: Fayllar va IOS obrazlar ombori",
                "AAA: Foydalanuvchilar va autentifikatsiya",
            ]
            for req in required:
                assert req in titles, f"Section '{req}' not in inspect output"
        finally:
            drv.stop()

    def test_server_api_full_flow(self):
        enterprise_server_project = get_enterprise_server_project()
        app = create_app("demo")
        with TestClient(app) as c:
            c.post("/api/net/start", json={"project": enterprise_server_project})

            # 1. Services status
            r = c.get("/api/device/srv1/services")
            assert r.status_code == 200
            assert "active_services" in r.json()

            # 2. Preset (/services/preset)
            r = c.post("/api/device/srv1/services/preset", json={"role": "web"})
            assert r.status_code == 200
            assert r.json()["role"] == "web"

            # 3. HTTP Request (/services/http/request)
            r = c.post("/api/device/srv1/services/http/request", json={"url": "/index.html"})
            assert r.status_code == 200
            assert "NetLab Web Server" in r.json()["body"]

            # 4. DNS Query (/services/dns/query)
            r = c.post("/api/device/srv1/services/dns/query", json={"domain": "router.lab"})
            assert r.status_code == 200
            assert r.json()["status"] == "NOERROR"

            # 5. Syslog Send & Logs (/services/syslog/send and /services/syslog/logs)
            r = c.post("/api/device/srv1/services/syslog/send", json={
                "source": "router1",
                "severity": 2,
                "facility": "KERN",
                "message": "Kernel panic avoided"
            })
            assert r.status_code == 200
            assert r.json()["entry"]["severity"] == 2

            r_logs = c.get("/api/device/srv1/services/syslog/logs?min_severity=3")
            assert r_logs.status_code == 200
            assert len(r_logs.json()["logs"]) >= 1

            # 6. TFTP (/services/tftp/transfer)
            r = c.post("/api/device/srv1/services/tftp/transfer", json={
                "action": "GET",
                "filename": "c2900-universalk9-mz.SPA.151-4.M4.bin"
            })
            assert r.status_code == 200
            assert r.json()["ok"] is True

            # 7. AAA Auth (/services/aaa/auth)
            r = c.post("/api/device/srv1/services/aaa/auth", json={
                "username": "operator",
                "password": "Operator123!",
                "secret": "cisco123"
            })
            assert r.status_code == 200
            assert r.json()["authenticated"] is True

            c.post("/api/net/stop")

    def test_server_api_direct_endpoints(self):
        """Tests the direct REST API endpoint paths: /preset, /http/request, /dns/query, /syslog/send, /tftp/transfer, /aaa/auth."""
        enterprise_server_project = get_enterprise_server_project()
        app = create_app("demo")
        with TestClient(app) as c:
            c.post("/api/net/start", json={"project": enterprise_server_project})

            # /preset
            r_preset = c.post("/api/device/srv1/preset", json={"role": "multi"})
            assert r_preset.status_code == 200
            assert r_preset.json()["role"] == "multi"

            # /http/request
            r_http = c.post("/api/device/srv1/http/request", json={"url": "/index.html", "method": "GET"})
            assert r_http.status_code == 200
            assert "NetLab Web Server" in r_http.json()["body"]

            # /dns/query
            r_dns = c.post("/api/device/srv1/dns/query", json={"domain": "web.lab", "qtype": "A"})
            assert r_dns.status_code == 200
            assert r_dns.json()["status"] == "NOERROR"
            assert r_dns.json()["answers"][0]["target"] == "10.0.1.10"

            # /syslog/send and /syslog/logs
            r_syslog = c.post("/api/device/srv1/syslog/send", json={
                "source": "firewall1",
                "severity": 1,
                "facility": "SECURITY",
                "message": "Direct alert logged"
            })
            assert r_syslog.status_code == 200
            assert r_syslog.json()["ok"] is True

            r_logs = c.get("/api/device/srv1/syslog/logs?source=firewall1")
            assert r_logs.status_code == 200
            assert len(r_logs.json()["logs"]) == 1

            # /tftp/transfer
            r_tftp = c.post("/api/device/srv1/tftp/transfer", json={
                "action": "GET",
                "filename": "router-running-config.cfg"
            })
            assert r_tftp.status_code == 200
            assert r_tftp.json()["ok"] is True

            # /aaa/auth
            r_aaa = c.post("/api/device/srv1/aaa/auth", json={
                "username": "admin",
                "password": "Cisco123!",
                "secret": "cisco123"
            })
            assert r_aaa.status_code == 200
            assert r_aaa.json()["authenticated"] is True
            assert r_aaa.json()["privilege"] == 15

            c.post("/api/net/stop")


if __name__ == "__main__":
    unittest.main()
