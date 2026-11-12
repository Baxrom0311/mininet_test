import unittest
from fastapi.testclient import TestClient

from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.drivers.mininet_driver import MininetDriver
from lab.server import create_app
from lab.server_roles import (
    DEFAULT_PRESETS,
    SERVER_ROLES,
    apply_server_role,
    get_server_services,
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


def get_server_project():
    return {
        "version": 1,
        "name": "enterprise_server_lab",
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



class TestServerRoles(unittest.TestCase):

    def test_server_roles_definition_and_presets(self):
        roles = ["web", "dns", "dhcp", "syslog", "ntp", "tftp", "aaa", "mail", "multi"]
        for r in roles:
            assert r in SERVER_ROLES

        # Test presets
        cfg = {"interfaces": {"srv1-eth1": {"ip": "10.0.1.10/24"}}}
        apply_server_role(cfg, "web")
        assert cfg["server_role"] == "web"
        assert cfg["services"]["web"]["enabled"] is True
        assert "/index.html" in cfg["services"]["web"]["files"]
        assert cfg["services"]["dns"]["enabled"] is False

        info = get_server_services(cfg)
        assert info["role"] == "web"
        assert "web" in info["active_services"]
        assert 80 in info["open_ports"]
        assert 443 in info["open_ports"]

        # Test multi role
        apply_server_role(cfg, "multi")
        info_multi = get_server_services(cfg)
        assert info_multi["role"] == "multi"
        for expected_svc in ["web", "dns", "dhcp", "syslog", "ntp", "tftp", "aaa", "mail"]:
            assert expected_svc in info_multi["active_services"]
        for expected_port in [80, 443, 53, 67, 514, 123, 69, 1812, 25, 110]:
            assert expected_port in info_multi["open_ports"]


    def test_http_request_processing(self):
        cfg = {}
        apply_server_role(cfg, "web")

        # 200 OK
        resp = process_http_request(cfg, url="/index.html", method="GET", client_ip="10.0.1.50")
        assert resp["status"] == 200
        assert "NetLab Web Server" in resp["body"]
        assert "text/html" in resp["headers"]["Content-Type"]

        # 404 Not Found
        resp_404 = process_http_request(cfg, url="/missing.html", method="GET", client_ip="10.0.1.50")
        assert resp_404["status"] == 404
        assert "404 Not Found" in resp_404["body"]

        # Access log check
        logs = cfg["services"]["web"]["logs"]
        assert len(logs) == 2
        assert logs[0]["client_ip"] == "10.0.1.50"
        assert logs[0]["status"] == 200
        assert logs[1]["status"] == 404


    def test_dns_query_processing(self):
        cfg = {}
        apply_server_role(cfg, "dns")

        res_a = process_dns_query(cfg, domain="web.lab", qtype="A", client_ip="10.0.1.25")
        assert res_a["status"] == "NOERROR"
        assert len(res_a["answers"]) == 1
        assert res_a["answers"][0]["target"] == "10.0.1.10"

        res_nx = process_dns_query(cfg, domain="unknown.domain.lab", qtype="A", client_ip="10.0.1.25")
        assert res_nx["status"] == "NXDOMAIN"
        assert len(res_nx["answers"]) == 0

        logs = cfg["services"]["dns"]["logs"]
        assert len(logs) == 2
        assert logs[0]["domain"] == "web.lab"
        assert logs[0]["status"] == "NOERROR"


    def test_syslog_and_ntp(self):
        cfg = {}
        apply_server_role(cfg, "syslog")

        entry = log_syslog_message(
            cfg,
            source="r1",
            severity=4,
            facility="SYS",
            message="LINEPROTO-5-UPDOWN: Line protocol on Interface GigabitEthernet0/1, changed state to up"
        )
        assert entry["severity"] == 4
        assert entry["severity_name"] == "WARNING"
        assert entry["source"] == "r1"
        assert len(cfg["services"]["syslog"]["buffer"]) == 1

        # NTP
        apply_server_role(cfg, "ntp")
        ntp_res = process_ntp_query(cfg, client_ip="10.0.1.15")
        assert ntp_res["ok"] is True
        assert ntp_res["stratum"] == 1
        assert ntp_res["reference"] == "GPS"


    def test_tftp_transfers(self):
        cfg = {}
        apply_server_role(cfg, "tftp")

        # Download IOS image
        ios_get = process_tftp_transfer(cfg, action="GET", filename="c2900-universalk9-mz.SPA.151-4.M4.bin")
        assert ios_get["ok"] is True
        assert ios_get["size"] == 33591452

        # Download missing
        missing = process_tftp_transfer(cfg, action="GET", filename="non-existent.bin")
        assert missing["ok"] is False
        assert "not found" in missing["error"]

        # Upload backup config
        put_res = process_tftp_transfer(cfg, action="PUT", filename="switch-running-config.cfg", data="hostname switch1\n!")
        assert put_res["ok"] is True
        assert put_res["size"] > 0

        # Read back uploaded file
        read_back = process_tftp_transfer(cfg, action="GET", filename="switch-running-config.cfg")
        assert read_back["ok"] is True
        assert read_back["data"] == "hostname switch1\n!"


    def test_aaa_authentication(self):
        cfg = {}
        apply_server_role(cfg, "aaa")

        # Success
        auth_ok = process_aaa_auth(cfg, username="admin", password="Cisco123!", secret="cisco123")
        assert auth_ok["authenticated"] is True
        assert auth_ok["privilege"] == 15
        assert auth_ok["role"] == "admin"

        # Wrong password
        auth_bad_pass = process_aaa_auth(cfg, username="admin", password="WrongPassword!", secret="cisco123")
        assert auth_bad_pass["authenticated"] is False

        # Wrong secret
        auth_bad_secret = process_aaa_auth(cfg, username="admin", password="Cisco123!", secret="wrong_secret")
        assert auth_bad_secret["authenticated"] is False
        assert "shared secret" in auth_bad_secret["reason"]


    def test_mail_services(self):
        cfg = {}
        apply_server_role(cfg, "mail")

        send_res = process_mail_send(
            cfg,
            sender="engineer@corp.lab",
            recipient="admin@corp.lab",
            subject="Maintenance Alert",
            body="Core switch reboot scheduled at midnight."
        )
        assert send_res["ok"] is True

        inbox = process_mail_list(cfg, "admin@corp.lab")
        assert len(inbox) >= 2
        assert any(m["subject"] == "Maintenance Alert" for m in inbox)


    def test_dhcp_services_and_option_6(self):
        server_project = get_server_project()
        # Setup DHCP on srv1 under services.dhcp with Option 6 DNS
        cfg = server_project["devices"]["srv1"]["config"]
        apply_server_role(cfg, "dhcp")
        cfg["services"]["dhcp"]["pools"] = [{
            "iface": "srv1-eth1",
            "start": "10.0.1.100",
            "end": "10.0.1.150",
            "gateway": "10.0.1.1",
            "dns": "10.0.1.10",
            "lease": 7200
        }]

        # Validate
        errors = validate_services(server_project)
        assert errors == []

        # Resolve
        resolved_proj, leases = resolve_dhcp(server_project)
        assert len(leases) == 1
        lease = leases[0]
        assert lease["client"] == "pc1"
        assert lease["ip"] == "10.0.1.100"
        assert lease["dns"] == "10.0.1.10"
        assert lease["gateway"] == "10.0.1.1"

        # Check client got IP and DNS
        pc_cfg = resolved_proj["devices"]["pc1"]["config"]
        assert pc_cfg["interfaces"]["pc1-eth1"]["ip"] == "10.0.1.100/24"
        assert pc_cfg["gateway"] == "10.0.1.1"
        assert pc_cfg["dns"] == "10.0.1.10"


    def test_demo_driver_inspect_server_sections(self):
        server_project = get_server_project()
        bus = EventBus()
        drv = DemoDriver(bus)
        drv.start(server_project)
        try:
            res = drv.inspect("srv1")
            titles = [s["title"] for s in res["sections"]]

            expected_titles = [
                "Xizmatlar: Faol server profili va holati",
                "Web: HTTP so'rovlar jurnali (Access Log)",
                "DNS: Domen yozuvlari va so'rovlar",
                "DHCP: Faol lizinglar va manzillar hovuzi",
                "Syslog: Qabul qilingan tizim jurnallari (UDP 514)",
                "TFTP: Fayllar va IOS obrazlar ombori",
                "AAA: Foydalanuvchilar va autentifikatsiya",
            ]
            for et in expected_titles:
                assert et in titles, f"Missing section: {et}"

            # Verify profile table has columns and rows
            prof_sec = next(s for s in res["sections"] if s["title"] == "Xizmatlar: Faol server profili va holati")
            assert prof_sec["kind"] == "table"
            assert len(prof_sec["rows"]) >= 8

            # TFTP section
            tftp_sec = next(s for s in res["sections"] if s["title"] == "TFTP: Fayllar va IOS obrazlar ombori")
            assert any("c2900" in row[0] for row in tftp_sec["rows"])
        finally:
            drv.stop()


    def test_server_rest_api_endpoints(self):
        server_project = get_server_project()
        app = create_app("demo")
        with TestClient(app) as c:
            # Start net
            c.post("/api/net/start", json={"project": server_project})

            # 1. GET services
            r = c.get("/api/device/srv1/services")
            assert r.status_code == 200
            data = r.json()
            assert "role" in data
            assert "active_services" in data

            # 2. POST preset
            r_preset = c.post("/api/device/srv1/services/preset", json={"role": "web"})
            assert r_preset.status_code == 200
            assert r_preset.json()["role"] == "web"
            assert "web" in r_preset.json()["services"]["active_services"]

            # 3. POST HTTP request
            r_http = c.post("/api/device/srv1/services/http/request", json={"url": "/index.html", "method": "GET"})
            assert r_http.status_code == 200
            assert r_http.json()["status"] == 200
            assert "NetLab Web Server" in r_http.json()["body"]

            # 4. POST DNS query
            r_dns = c.post("/api/device/srv1/services/dns/query", json={"domain": "web.lab", "qtype": "A"})
            assert r_dns.status_code == 200
            assert r_dns.json()["status"] == "NOERROR"

            # 5. POST Syslog send
            r_syslog_send = c.post("/api/device/srv1/services/syslog/send", json={
                "source": "sw1",
                "severity": 3,
                "facility": "SYS",
                "message": "Power supply redundant failure"
            })
            assert r_syslog_send.status_code == 200
            assert r_syslog_send.json()["ok"] is True

            # 6. GET Syslog logs
            r_syslog_logs = c.get("/api/device/srv1/services/syslog/logs")
            assert r_syslog_logs.status_code == 200
            assert len(r_syslog_logs.json()["logs"]) >= 1
            assert r_syslog_logs.json()["logs"][-1]["source"] == "sw1"

            # 7. POST TFTP transfer
            r_tftp = c.post("/api/device/srv1/services/tftp/transfer", json={
                "action": "GET",
                "filename": "router-running-config.cfg"
            })
            assert r_tftp.status_code == 200
            assert r_tftp.json()["ok"] is True
            assert "hostname router" in r_tftp.json()["data"]

            # 8. POST AAA auth
            r_aaa = c.post("/api/device/srv1/services/aaa/auth", json={
                "username": "admin",
                "password": "Cisco123!",
                "secret": "cisco123"
            })
            assert r_aaa.status_code == 200
            assert r_aaa.json()["authenticated"] is True
            assert r_aaa.json()["privilege"] == 15

            # 9. POST services update
            r_update = c.post("/api/device/srv1/services", json={
                "role": "multi",
                "web": {"enabled": True, "port": 8080, "files": {"/test": "hello"}}
            })
            assert r_update.status_code == 200
            assert r_update.json()["ok"] is True

            c.post("/api/net/stop")


if __name__ == "__main__":
    unittest.main()
