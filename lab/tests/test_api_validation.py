"""API kirish validatsiyasi testlari.

Har bir POST/PUT endpoint uchun:
  - To'g'ri (valid) so'rov → 200 qaytishi
  - Noto'g'ri (invalid) so'rov → 422 yoki 400 qaytishi (500 emas)

Qamrovlar:
  lab/server.py  — /api/net/ping, /api/net/traceroute,
                   /api/device/{name}/syslog/send,
                   /api/device/{name}/http/request,
                   /api/device/{name}/dns/query,
                   /api/device/{name}/tftp/transfer,
                   /api/device/{name}/aaa/auth
  lab/qos/api.py — /api/qos/attach, /api/qos/simulate, /api/qos/process
  lab/routing/api.py — /api/routing/bgp/inject, /api/routing/bgp/traceroute
  lab/geo/api.py — /api/geo/distance, /api/geo/attack/inject
"""

import pytest
from fastapi.testclient import TestClient
from lab.server import create_app


@pytest.fixture(scope="module")
def client():
    app = create_app("demo", token="")
    return TestClient(app, raise_server_exceptions=False)


# ─────────────────────────────────────────────────────────────────────────────
# Yordamchi funksiya
# ─────────────────────────────────────────────────────────────────────────────
def _assert_error(resp, msg=""):
    """Javob 400 yoki 422 bo'lishini tekshiradi (500 emas)."""
    assert resp.status_code in (400, 422), (
        f"{msg}: Expected 400/422, got {resp.status_code}. Body: {resp.text[:300]}"
    )


def _assert_ok(resp, msg=""):
    """Javob 2xx bo'lishini tekshiradi."""
    assert resp.status_code in (200, 201, 204), (
        f"{msg}: Expected 2xx, got {resp.status_code}. Body: {resp.text[:300]}"
    )


# ─────────────────────────────────────────────────────────────────────────────
# /api/net/ping — NetPingBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestNetPingValidation:
    def test_ping_missing_src_and_dst(self, client):
        """src va dst majburiy — yo'q bo'lsa 422 qaytishi kerak."""
        resp = client.post("/api/net/ping", json={})
        _assert_error(resp, "ping missing both")

    def test_ping_missing_dst(self, client):
        resp = client.post("/api/net/ping", json={"src": "h1"})
        _assert_error(resp, "ping missing dst")

    def test_ping_missing_src(self, client):
        resp = client.post("/api/net/ping", json={"dst": "h2"})
        _assert_error(resp, "ping missing src")

    def test_ping_count_too_large(self, client):
        """count > 100 → 422."""
        resp = client.post("/api/net/ping", json={"src": "h1", "dst": "h2", "count": 9999})
        _assert_error(resp, "ping count too large")

    def test_ping_count_zero(self, client):
        """count=0 → 422 (ge=1)."""
        resp = client.post("/api/net/ping", json={"src": "h1", "dst": "h2", "count": 0})
        _assert_error(resp, "ping count=0")

    def test_ping_timeout_too_large(self, client):
        """timeout > 30 → 422."""
        resp = client.post("/api/net/ping", json={"src": "h1", "dst": "h2", "timeout": 999.0})
        _assert_error(resp, "ping timeout too large")

    def test_ping_timeout_too_small(self, client):
        """timeout < 0.1 → 422."""
        resp = client.post("/api/net/ping", json={"src": "h1", "dst": "h2", "timeout": 0.0})
        _assert_error(resp, "ping timeout too small")

    def test_ping_empty_src_string(self, client):
        """src boş string → 422 (min_length=1)."""
        resp = client.post("/api/net/ping", json={"src": "", "dst": "h2"})
        _assert_error(resp, "ping empty src")

    def test_ping_valid_defaults(self, client):
        """To'g'ri so'rov count/timeout default bilan — 400/422 bo'lmasin.

        (Tarmoq ishga tushmagan bo'lgani uchun 400 kelishi mumkin, lekin 422 emas.)
        """
        resp = client.post("/api/net/ping", json={"src": "h1", "dst": "h2"})
        # 422 kelmasa — validatsiya to'g'ri ishlagan
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/net/traceroute — NetTracerouteBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestNetTracerouteValidation:
    def test_traceroute_missing_both(self, client):
        resp = client.post("/api/net/traceroute", json={})
        _assert_error(resp, "traceroute missing both")

    def test_traceroute_missing_dst(self, client):
        resp = client.post("/api/net/traceroute", json={"src": "h1"})
        _assert_error(resp, "traceroute missing dst")

    def test_traceroute_missing_src(self, client):
        resp = client.post("/api/net/traceroute", json={"dst": "h2"})
        _assert_error(resp, "traceroute missing src")

    def test_traceroute_empty_src(self, client):
        resp = client.post("/api/net/traceroute", json={"src": "", "dst": "h2"})
        _assert_error(resp, "traceroute empty src")

    def test_traceroute_valid_no_422(self, client):
        resp = client.post("/api/net/traceroute", json={"src": "h1", "dst": "h2"})
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/qos/simulate — SimulateRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestQosSimulateValidation:
    def test_simulate_voip_negative(self, client):
        """voip_count < 0 → 422."""
        resp = client.post("/api/qos/simulate", json={"voip_count": -1})
        _assert_error(resp, "qos simulate voip_count negative")

    def test_simulate_video_too_large(self, client):
        """video_count > 100_000 → 422."""
        resp = client.post("/api/qos/simulate", json={"video_count": 200_000})
        _assert_error(resp, "qos simulate video_count too large")

    def test_simulate_be_negative(self, client):
        """be_count < 0 → 422."""
        resp = client.post("/api/qos/simulate", json={"be_count": -5})
        _assert_error(resp, "qos simulate be_count negative")

    def test_simulate_empty_device(self, client):
        """device boş string → 422 (min_length=1)."""
        resp = client.post("/api/qos/simulate", json={"device": "", "voip_count": 10})
        _assert_error(resp, "qos simulate empty device")

    def test_simulate_device_too_long(self, client):
        """device > 64 belgi → 422."""
        resp = client.post("/api/qos/simulate", json={"device": "R" * 65, "voip_count": 10})
        _assert_error(resp, "qos simulate device too long")

    def test_simulate_valid_defaults(self, client):
        """Default qiymatlar bilan to'g'ri so'rov."""
        resp = client.post("/api/qos/simulate", json={})
        _assert_ok(resp, "qos simulate valid defaults")


# ─────────────────────────────────────────────────────────────────────────────
# /api/qos/attach — AttachPolicyRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestQosAttachValidation:
    def test_attach_missing_device(self, client):
        """device majburiy."""
        resp = client.post("/api/qos/attach", json={"interface": "GigabitEthernet0/1"})
        _assert_error(resp, "qos attach missing device")

    def test_attach_missing_interface(self, client):
        """interface majburiy."""
        resp = client.post("/api/qos/attach", json={"device": "R1"})
        _assert_error(resp, "qos attach missing interface")

    def test_attach_empty_device(self, client):
        """device boş string → 422."""
        resp = client.post("/api/qos/attach", json={"device": "", "interface": "Gi0/1"})
        _assert_error(resp, "qos attach empty device")

    def test_attach_device_too_long(self, client):
        """device > 64 belgi → 422."""
        resp = client.post("/api/qos/attach", json={
            "device": "R" * 65,
            "interface": "Gi0/1",
            "direction": "output",
            "policy_name": "my-policy",
        })
        _assert_error(resp, "qos attach device too long")

    def test_attach_interface_too_long(self, client):
        """interface > 128 belgi → 422."""
        resp = client.post("/api/qos/attach", json={
            "device": "R1",
            "interface": "X" * 129,
            "direction": "output",
            "policy_name": "my-policy",
        })
        _assert_error(resp, "qos attach interface too long")

    def test_attach_invalid_direction(self, client):
        """direction 'input'/'output' dan boshqa → 422."""
        resp = client.post("/api/qos/attach", json={
            "device": "R1",
            "interface": "Gi0/1",
            "direction": "sideways",
            "policy_name": "my-policy",
        })
        _assert_error(resp, "qos attach invalid direction")

    def test_attach_missing_policy(self, client):
        """policy va policy_name ikkalasi ham yo'q → 400 (endpoint logikasida)."""
        resp = client.post("/api/qos/attach", json={
            "device": "R1",
            "interface": "Gi0/1",
            "direction": "output",
        })
        _assert_error(resp, "qos attach missing policy")


# ─────────────────────────────────────────────────────────────────────────────
# /api/qos/process — ProcessPacketRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestQosProcessValidation:
    def test_process_missing_packet(self, client):
        """packet majburiy."""
        resp = client.post("/api/qos/process", json={"device": "R1", "interface": "Gi0/1"})
        _assert_error(resp, "qos process missing packet")

    def test_process_invalid_direction(self, client):
        """direction 'input'/'output' dan boshqa → 422."""
        resp = client.post("/api/qos/process", json={
            "device": "R1",
            "interface": "Gi0/1",
            "direction": "everywhere",
            "packet": {"dscp": 46},
        })
        _assert_error(resp, "qos process invalid direction")

    def test_process_empty_device(self, client):
        resp = client.post("/api/qos/process", json={
            "device": "",
            "interface": "Gi0/1",
            "direction": "output",
            "packet": {"dscp": 0},
        })
        _assert_error(resp, "qos process empty device")

    def test_process_device_too_long(self, client):
        resp = client.post("/api/qos/process", json={
            "device": "R" * 65,
            "interface": "Gi0/1",
            "direction": "output",
            "packet": {"dscp": 0},
        })
        _assert_error(resp, "qos process device too long")


# ─────────────────────────────────────────────────────────────────────────────
# /api/routing/bgp/inject — BGPInjectRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestBGPInjectValidation:
    def test_inject_missing_prefix(self, client):
        """prefix majburiy."""
        resp = client.post("/api/routing/bgp/inject", json={})
        _assert_error(resp, "bgp inject missing prefix")

    def test_inject_empty_prefix(self, client):
        """prefix boş string → 422 (min_length=1)."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": ""})
        _assert_error(resp, "bgp inject empty prefix")

    def test_inject_prefix_too_long(self, client):
        """prefix > 50 belgi → 422."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10." + "0" * 50})
        _assert_error(resp, "bgp inject prefix too long")

    def test_inject_peer_as_zero(self, client):
        """peer_as 0 → 422 (ge=1)."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10.0.0.0/8", "peer_as": 0})
        _assert_error(resp, "bgp inject peer_as=0")

    def test_inject_peer_as_overflow(self, client):
        """peer_as > 4294967295 → 422."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10.0.0.0/8", "peer_as": 5_000_000_000})
        _assert_error(resp, "bgp inject peer_as overflow")

    def test_inject_weight_negative(self, client):
        """weight < 0 → 422."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10.0.0.0/8", "weight": -1})
        _assert_error(resp, "bgp inject weight negative")

    def test_inject_weight_too_large(self, client):
        """weight > 65535 → 422."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10.0.0.0/8", "weight": 100_000})
        _assert_error(resp, "bgp inject weight too large")

    def test_inject_local_pref_negative(self, client):
        """local_pref < 0 → 422."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10.0.0.0/8", "local_pref": -1})
        _assert_error(resp, "bgp inject local_pref negative")

    def test_inject_med_negative(self, client):
        """med < 0 → 422."""
        resp = client.post("/api/routing/bgp/inject", json={"prefix": "10.0.0.0/8", "med": -100})
        _assert_error(resp, "bgp inject med negative")

    def test_inject_valid(self, client):
        """To'g'ri so'rov 200 qaytishi kerak."""
        resp = client.post("/api/routing/bgp/inject", json={
            "prefix": "192.168.100.0/24",
            "peer_as": 65001,
            "weight": 100,
            "local_pref": 200,
            "med": 50,
        })
        _assert_ok(resp, "bgp inject valid")


# ─────────────────────────────────────────────────────────────────────────────
# /api/routing/bgp/traceroute — BGPTracerouteRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestBGPTracerouteValidation:
    def test_traceroute_src_as_zero(self, client):
        """src_as 0 → 422 (ge=1)."""
        resp = client.post("/api/routing/bgp/traceroute", json={"src_as": 0})
        _assert_error(resp, "bgp traceroute src_as=0")

    def test_traceroute_src_as_overflow(self, client):
        resp = client.post("/api/routing/bgp/traceroute", json={"src_as": 5_000_000_000})
        _assert_error(resp, "bgp traceroute src_as overflow")

    def test_traceroute_valid_defaults(self, client):
        resp = client.post("/api/routing/bgp/traceroute", json={})
        _assert_ok(resp, "bgp traceroute valid defaults")

    def test_traceroute_valid_with_target(self, client):
        resp = client.post("/api/routing/bgp/traceroute", json={"target_ip": "8.8.8.8", "src_as": 65001})
        _assert_ok(resp, "bgp traceroute with target")


# ─────────────────────────────────────────────────────────────────────────────
# /api/geo/distance — GeoDistanceRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestGeoDistanceValidation:
    def test_distance_lat_out_of_range_high(self, client):
        """lat1 > 90 → 422."""
        resp = client.post("/api/geo/distance", json={
            "lat1": 91.0, "lon1": 69.2,
            "lat2": 48.9, "lon2": 2.3,
        })
        _assert_error(resp, "geo distance lat1 > 90")

    def test_distance_lat_out_of_range_low(self, client):
        """lat1 < -90 → 422."""
        resp = client.post("/api/geo/distance", json={
            "lat1": -91.0, "lon1": 69.2,
            "lat2": 48.9, "lon2": 2.3,
        })
        _assert_error(resp, "geo distance lat1 < -90")

    def test_distance_lon_out_of_range(self, client):
        """lon1 > 180 → 422."""
        resp = client.post("/api/geo/distance", json={
            "lat1": 41.3, "lon1": 185.0,
            "lat2": 48.9, "lon2": 2.3,
        })
        _assert_error(resp, "geo distance lon1 > 180")

    def test_distance_lon2_out_of_range(self, client):
        """lon2 < -180 → 422."""
        resp = client.post("/api/geo/distance", json={
            "lat1": 41.3, "lon1": 69.2,
            "lat2": 48.9, "lon2": -181.0,
        })
        _assert_error(resp, "geo distance lon2 < -180")

    def test_distance_lat2_out_of_range(self, client):
        """lat2 > 90 → 422."""
        resp = client.post("/api/geo/distance", json={
            "lat1": 41.3, "lon1": 69.2,
            "lat2": 95.0, "lon2": 2.3,
        })
        _assert_error(resp, "geo distance lat2 > 90")

    def test_distance_no_location(self, client):
        """Na koordinata, na shahar nomi → 400 (endpoint logikasida)."""
        resp = client.post("/api/geo/distance", json={})
        _assert_error(resp, "geo distance no location")

    def test_distance_valid_coords(self, client):
        """To'g'ri koordinatalar bilan so'rov."""
        resp = client.post("/api/geo/distance", json={
            "lat1": 41.3, "lon1": 69.2,
            "lat2": 48.9, "lon2": 2.3,
        })
        _assert_ok(resp, "geo distance valid coords")

    def test_distance_valid_cities(self, client):
        """To'g'ri shahar nomlari bilan so'rov."""
        resp = client.post("/api/geo/distance", json={
            "city_a": "Tashkent",
            "city_b": "Frankfurt",
        })
        _assert_ok(resp, "geo distance valid cities")


# ─────────────────────────────────────────────────────────────────────────────
# /api/geo/attack/inject — GeoAttackRequest validation
# ─────────────────────────────────────────────────────────────────────────────
class TestGeoAttackValidation:
    def test_attack_rate_negative(self, client):
        """rate_gbps < 0 → 422."""
        resp = client.post("/api/geo/attack/inject", json={"rate_gbps": -1.0})
        _assert_error(resp, "geo attack rate_gbps negative")

    def test_attack_rate_too_large(self, client):
        """rate_gbps > 100_000 → 422."""
        resp = client.post("/api/geo/attack/inject", json={"rate_gbps": 999_999.0})
        _assert_error(resp, "geo attack rate_gbps too large")

    def test_attack_target_too_long(self, client):
        """target > 64 belgi → 422."""
        resp = client.post("/api/geo/attack/inject", json={
            "target": "x" * 65,
            "rate_gbps": 10.0,
        })
        _assert_error(resp, "geo attack target too long")

    def test_attack_valid_defaults(self, client):
        """Default qiymatlar bilan to'g'ri so'rov."""
        resp = client.post("/api/geo/attack/inject", json={})
        # Tashqi engine da xato bo'lishi mumkin, lekin 422 bo'lmasin
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"

    def test_attack_valid_ddos(self, client):
        resp = client.post("/api/geo/attack/inject", json={
            "attack_type": "ddos",
            "target": "10.0.0.1",
            "rate_gbps": 50.0,
        })
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/device/{name}/syslog/send — SyslogBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestSyslogSendValidation:
    """Syslog send endpoint uchun validatsiya testlari.

    Tarmoq ishga tushmagan bo'lsa 400 keladi (device topilmadi),
    lekin 422 kelmasa — validatsiya to'g'ri ishlagan.
    """

    def test_syslog_severity_too_high(self, client):
        """severity > 7 → 422."""
        resp = client.post("/api/device/server1/syslog/send", json={
            "source": "client",
            "severity": 100,
            "facility": "SYS",
            "message": "test",
        })
        _assert_error(resp, "syslog severity > 7")

    def test_syslog_severity_negative(self, client):
        """severity < 0 → 422."""
        resp = client.post("/api/device/server1/syslog/send", json={
            "source": "client",
            "severity": -1,
            "facility": "SYS",
            "message": "test",
        })
        _assert_error(resp, "syslog severity < 0")

    def test_syslog_message_too_long(self, client):
        """message > 4096 belgi → 422."""
        resp = client.post("/api/device/server1/syslog/send", json={
            "source": "client",
            "severity": 6,
            "facility": "SYS",
            "message": "x" * 4097,
        })
        _assert_error(resp, "syslog message too long")

    def test_syslog_source_too_long(self, client):
        """source > 128 belgi → 422."""
        resp = client.post("/api/device/server1/syslog/send", json={
            "source": "s" * 129,
            "severity": 6,
            "facility": "SYS",
            "message": "test",
        })
        _assert_error(resp, "syslog source too long")

    def test_syslog_facility_too_long(self, client):
        """facility > 32 belgi → 422."""
        resp = client.post("/api/device/server1/syslog/send", json={
            "source": "client",
            "severity": 6,
            "facility": "F" * 33,
            "message": "test",
        })
        _assert_error(resp, "syslog facility too long")

    def test_syslog_valid_no_422(self, client):
        """To'g'ri so'rov 422 qaytarmasin."""
        resp = client.post("/api/device/server1/syslog/send", json={
            "source": "client",
            "severity": 6,
            "facility": "SYS",
            "message": "Test message",
        })
        # Device topilmasa 400, lekin 422 emas
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/device/{name}/http/request — HttpRequestBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestHttpRequestValidation:
    def test_http_url_too_long(self, client):
        """url > 2048 belgi → 422."""
        resp = client.post("/api/device/server1/http/request", json={
            "url": "/" + "x" * 2048,
            "method": "GET",
        })
        _assert_error(resp, "http url too long")

    def test_http_method_invalid(self, client):
        """Noto'g'ri HTTP metod → 422."""
        resp = client.post("/api/device/server1/http/request", json={
            "url": "/",
            "method": "HACK",
        })
        _assert_error(resp, "http method invalid")

    def test_http_method_too_long(self, client):
        """method > 16 belgi → 422."""
        resp = client.post("/api/device/server1/http/request", json={
            "url": "/",
            "method": "X" * 17,
        })
        _assert_error(resp, "http method too long")

    def test_http_empty_url(self, client):
        """url boş → 422 (min_length=1)."""
        resp = client.post("/api/device/server1/http/request", json={
            "url": "",
            "method": "GET",
        })
        _assert_error(resp, "http empty url")

    def test_http_valid_no_422(self, client):
        """To'g'ri so'rov 422 qaytarmasin."""
        resp = client.post("/api/device/server1/http/request", json={
            "url": "/index.html",
            "method": "GET",
        })
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/device/{name}/dns/query — DnsQueryBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestDnsQueryValidation:
    def test_dns_domain_too_long(self, client):
        """domain > 253 belgi → 422."""
        resp = client.post("/api/device/server1/dns/query", json={
            "domain": "x" * 254,
            "qtype": "A",
        })
        _assert_error(resp, "dns domain too long")

    def test_dns_qtype_too_long(self, client):
        """qtype > 16 belgi → 422."""
        resp = client.post("/api/device/server1/dns/query", json={
            "domain": "example.com",
            "qtype": "AAAAAAAAAAAAAAAAAAA",
        })
        _assert_error(resp, "dns qtype too long")

    def test_dns_valid_no_422(self, client):
        resp = client.post("/api/device/server1/dns/query", json={
            "domain": "example.com",
            "qtype": "A",
        })
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/device/{name}/tftp/transfer — TftpTransferBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestTftpTransferValidation:
    def test_tftp_invalid_action(self, client):
        """action 'GET'/'PUT' dan boshqa → 422."""
        resp = client.post("/api/device/server1/tftp/transfer", json={
            "action": "DELETE",
            "filename": "test.txt",
        })
        _assert_error(resp, "tftp invalid action")

    def test_tftp_filename_too_long(self, client):
        """filename > 256 belgi → 422."""
        resp = client.post("/api/device/server1/tftp/transfer", json={
            "action": "GET",
            "filename": "f" * 257,
        })
        _assert_error(resp, "tftp filename too long")

    def test_tftp_valid_no_422(self, client):
        resp = client.post("/api/device/server1/tftp/transfer", json={
            "action": "GET",
            "filename": "startup-config.txt",
        })
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# /api/device/{name}/aaa/auth — AAAAuthBody validation
# ─────────────────────────────────────────────────────────────────────────────
class TestAAAAuthValidation:
    def test_aaa_username_too_long(self, client):
        """username > 128 belgi → 422."""
        resp = client.post("/api/device/server1/aaa/auth", json={
            "username": "u" * 129,
            "password": "pass",
        })
        _assert_error(resp, "aaa username too long")

    def test_aaa_password_too_long(self, client):
        """password > 256 belgi → 422."""
        resp = client.post("/api/device/server1/aaa/auth", json={
            "username": "admin",
            "password": "p" * 257,
        })
        _assert_error(resp, "aaa password too long")

    def test_aaa_valid_no_422(self, client):
        resp = client.post("/api/device/server1/aaa/auth", json={
            "username": "admin",
            "password": "secret",
        })
        assert resp.status_code != 422, f"Unexpected 422: {resp.text[:200]}"


# ─────────────────────────────────────────────────────────────────────────────
# QoS qo'shimcha endpointlar: /api/qos/policy, /api/qos/class-map, /api/qos/process
# ─────────────────────────────────────────────────────────────────────────────
class TestQosExtendedValidation:
    def test_policy_missing_name(self, client):
        resp = client.post("/api/qos/policy", json={"classes": []})
        _assert_error(resp, "qos policy missing name")

    def test_policy_empty_name(self, client):
        resp = client.post("/api/qos/policy", json={"name": "", "classes": []})
        _assert_error(resp, "qos policy empty name")

    def test_policy_bandwidth_out_of_range(self, client):
        resp = client.post("/api/qos/policy", json={
            "name": "PM-BAD",
            "classes": [{"class_name": "class-default", "bandwidth_percent": 150.0}],
        })
        _assert_error(resp, "qos policy bandwidth > 100")

    def test_policy_queue_limit_invalid(self, client):
        resp = client.post("/api/qos/policy", json={
            "name": "PM-BADQ",
            "classes": [{"class_name": "class-default", "queue_limit": 0}],
        })
        _assert_error(resp, "qos policy queue_limit=0")

    def test_class_map_missing_name(self, client):
        resp = client.post("/api/qos/class-map", json={"match_type": "match-all"})
        _assert_error(resp, "qos class-map missing name")

    def test_class_map_invalid_match_type(self, client):
        resp = client.post("/api/qos/class-map", json={
            "name": "CM-BAD",
            "match_type": "match-none",
        })
        _assert_error(resp, "qos class-map invalid match_type")

    def test_class_map_valid(self, client):
        resp = client.post("/api/qos/class-map", json={
            "name": "CM-VALID-TEST",
            "match_type": "match-any",
            "rules": [{"rule_type": "dscp", "value": "ef"}],
        })
        _assert_ok(resp, "qos class-map valid")

    def test_process_invalid_packet_size(self, client):
        resp = client.post("/api/qos/process", json={
            "device": "R1",
            "interface": "Gi0/1",
            "direction": "output",
            "packet": {"size": "not-an-int"},
        })
        _assert_error(resp, "qos process bad packet size")

    def test_process_negative_packet_size(self, client):
        resp = client.post("/api/qos/process", json={
            "device": "R1",
            "interface": "Gi0/1",
            "direction": "output",
            "packet": {"size": -10},
        })
        _assert_error(resp, "qos process negative packet size")


# ─────────────────────────────────────────────────────────────────────────────
# Routing qo'shimcha: /api/routing/sr/tilfa, /api/routing/sr/simulate, /api/routing/bgp/inject
# ─────────────────────────────────────────────────────────────────────────────
class TestRoutingExtendedValidation:
    def test_bgp_inject_bad_as_path_zero(self, client):
        resp = client.post("/api/routing/bgp/inject", json={
            "prefix": "10.10.0.0/16",
            "as_path": [0],
        })
        _assert_error(resp, "bgp inject as_path=0")

    def test_sr_tilfa_missing_src_dst(self, client):
        resp = client.post("/api/routing/sr/tilfa", json={})
        _assert_error(resp, "sr tilfa missing src/dst")

    def test_sr_tilfa_bad_failed_link_len(self, client):
        resp = client.post("/api/routing/sr/tilfa", json={
            "src": "R1", "dst": "R4", "failed_link": ["R1"],
        })
        _assert_error(resp, "sr tilfa failed_link len != 2")

    def test_sr_tilfa_unknown_node_not_500(self, client):
        resp = client.post("/api/routing/sr/tilfa", json={
            "src": "UNKNOWN_NODE", "dst": "R4",
        })
        _assert_error(resp, "sr tilfa unknown node")

    def test_sr_simulate_invalid_mode(self, client):
        resp = client.post("/api/routing/sr/simulate", json={
            "src": "R1", "dst": "R4", "mode": "atm",
        })
        _assert_error(resp, "sr simulate invalid mode")

    def test_sr_simulate_valid(self, client):
        resp = client.post("/api/routing/sr/simulate", json={
            "src": "R1", "dst": "R4", "mode": "mpls",
        })
        _assert_ok(resp, "sr simulate valid")


# ─────────────────────────────────────────────────────────────────────────────
# Geo qo'shimcha: medium, cable-cut, anycast, scale
# ─────────────────────────────────────────────────────────────────────────────
class TestGeoExtendedValidation:
    def test_distance_invalid_medium(self, client):
        resp = client.post("/api/geo/distance", json={
            "city_a": "Tashkent", "city_b": "Frankfurt", "medium": "carrier_pigeon",
        })
        _assert_error(resp, "geo distance invalid medium")

    def test_cable_cut_empty_link_id(self, client):
        resp = client.post("/api/geo/cable-cut", json={"link_id": ""})
        _assert_error(resp, "geo cable-cut empty link_id")

    def test_anycast_query_empty_service(self, client):
        resp = client.post("/api/geo/anycast/query", json={"client": "tashkent", "service": ""})
        _assert_error(resp, "geo anycast query empty service")

    def test_anycast_failover_empty_failed_node(self, client):
        resp = client.post("/api/geo/anycast/failover", json={"failed_node": ""})
        _assert_error(resp, "geo anycast failover empty failed_node")

    def test_scale_load_empty_topology(self, client):
        resp = client.post("/api/geo/scale/load", json={"topology": ""})
        _assert_error(resp, "geo scale load empty topology")

    def test_scale_cli_missing_node(self, client):
        resp = client.post("/api/geo/scale/cli", json={"command": "show version"})
        _assert_error(resp, "geo scale cli missing node")

    def test_scale_cli_empty_node(self, client):
        resp = client.post("/api/geo/scale/cli", json={"node": ""})
        _assert_error(resp, "geo scale cli empty node")


# ─────────────────────────────────────────────────────────────────────────────
# Server.py: Port, Services, Capture, Cluster, Layout, SDN, Fabric, LPM, IPAM, SLA
# ─────────────────────────────────────────────────────────────────────────────
class TestNetworkAndPlatformValidation:
    def test_port_config_negative_bw(self, client):
        resp = client.post("/api/device/r1/port/1/config", json={"bw": -10})
        _assert_error(resp, "port config negative bw")

    def test_port_config_loss_over_100(self, client):
        resp = client.post("/api/device/r1/port/1/config", json={"loss": 150})
        _assert_error(resp, "port config loss > 100")

    def test_port_hardware_mtu_out_of_range(self, client):
        resp = client.post("/api/device/r1/port/1/hardware", json={"mtu": 10})
        _assert_error(resp, "port hardware mtu < 68")

    def test_port_hardware_invalid_duplex(self, client):
        resp = client.post("/api/device/r1/port/1/hardware", json={"duplex": "quantum"})
        _assert_error(resp, "port hardware invalid duplex")

    def test_port_hardware_negative_cable_length(self, client):
        resp = client.post("/api/device/r1/port/1/hardware", json={"cable_length_m": -5.0})
        _assert_error(resp, "port hardware negative cable length")

    def test_port_toggle_bad_up_type(self, client):
        resp = client.post("/api/device/r1/port/1/toggle", json={"up": "not-a-bool-obj"})
        _assert_error(resp, "port toggle bad up type")

    def test_services_preset_empty_role(self, client):
        resp = client.post("/api/device/srv1/services/preset", json={"role": ""})
        _assert_error(resp, "services preset empty role")

    def test_net_capture_invalid_type(self, client):
        resp = client.post("/api/net/capture", json={"on": {"bad": 1}})
        _assert_error(resp, "net capture bad type")

    def test_cluster_exec_timeout_out_of_range(self, client):
        resp = client.post("/api/net/cluster/exec", json={"command": "show ver", "timeout": 9999})
        _assert_error(resp, "cluster exec timeout > 120")

    def test_layout_apply_iterations_too_large(self, client):
        resp = client.post("/api/net/layout/apply", json={
            "project": {"devices": {}, "links": {}},
            "layout_type": "force",
            "iterations": 999_999,
        })
        _assert_error(resp, "layout apply iterations > 5000")

    def test_layout_calculate_invalid_options_radius(self, client):
        resp = client.post("/api/net/layout/calculate", json={
            "project": {"devices": {}, "links": {}},
            "layout_type": "circular",
            "options": {"radius": 1},
        })
        _assert_error(resp, "layout calculate options.radius < 10")

    def test_sdn_probe_port_out_of_range(self, client):
        resp = client.post("/api/net/sdn/probe", json={"ip": "127.0.0.1", "port": 70000})
        _assert_error(resp, "sdn probe port > 65535")

    def test_sdn_probe_timeout_negative(self, client):
        resp = client.post("/api/net/sdn/probe", json={"ip": "127.0.0.1", "port": 6653, "timeout": -1})
        _assert_error(resp, "sdn probe negative timeout")

    def test_routing_lpm_missing_target_ip(self, client):
        resp = client.post("/api/routing/lpm", json={})
        _assert_error(resp, "routing lpm missing target_ip")

    def test_fabric_ecmp_zero_paths(self, client):
        resp = client.post("/api/fabric/ecmp/hash", json={"num_paths": 0})
        _assert_error(resp, "fabric ecmp num_paths=0")

    def test_fabric_ecmp_port_overflow(self, client):
        resp = client.post("/api/fabric/ecmp/hash", json={"src_port": 70000})
        _assert_error(resp, "fabric ecmp src_port > 65535")

    def test_fabric_ecmp_proto_out_of_range(self, client):
        resp = client.post("/api/fabric/ecmp/hash", json={"proto": 300})
        _assert_error(resp, "fabric ecmp proto > 255")

    def test_ipam_vlsm_missing_cidr(self, client):
        resp = client.post("/api/ipam/vlsm/calculate", json={})
        _assert_error(resp, "ipam vlsm missing root_cidr")

    def test_sla_invalid_loss_pct(self, client):
        resp = client.post("/api/analysis/sla", json={
            "run": {"flows": {}},
            "max_loss_pct": 150.0,
        })
        _assert_error(resp, "sla max_loss_pct > 100")

    def test_sla_invalid_min_mos(self, client):
        resp = client.post("/api/analysis/sla", json={
            "run": {"flows": {}},
            "min_mos": 10.0,
        })
        _assert_error(resp, "sla min_mos > 5")


# ─────────────────────────────────────────────────────────────────────────────
# Telemetry, Security, P4 INT, Overlay, Twin, Education, Chaos, Internet
# ─────────────────────────────────────────────────────────────────────────────
class TestTelemetrySecurityOverlayTwinEduValidation:
    def test_telemetry_simulate_bad_port(self, client):
        resp = client.post("/api/telemetry/simulate", json={"src_port": 70000})
        _assert_error(resp, "telemetry simulate src_port > 65535")

    def test_pcap_export_empty_filename(self, client):
        resp = client.post("/api/telemetry/pcap/export", json={"filename": ""})
        _assert_error(resp, "pcap export empty filename")

    def test_security_attack_missing_type(self, client):
        resp = client.post("/api/security/attack/simulate", json={})
        _assert_error(resp, "security attack missing attack_type")

    def test_security_attack_bad_pps(self, client):
        resp = client.post("/api/security/attack/simulate", json={
            "attack_type": "syn_flood", "pps": -5,
        })
        _assert_error(resp, "security attack negative pps")

    def test_security_attack_bad_port(self, client):
        resp = client.post("/api/security/attack/simulate", json={
            "attack_type": "syn_flood", "target_port": 99999,
        })
        _assert_error(resp, "security attack target_port > 65535")

    def test_firewall_rules_invalid_action(self, client):
        resp = client.post("/api/security/firewall/rules", json={"action": "destroy"})
        _assert_error(resp, "firewall rules invalid action")

    def test_firewall_rules_invalid_syntax(self, client):
        resp = client.post("/api/security/firewall/rules", json={"action": "generate", "syntax": "ufw"})
        _assert_error(resp, "firewall rules invalid syntax")

    def test_firewall_generate_invalid_policy(self, client):
        resp = client.post("/api/security/firewall/generate", json={"default_input": "allow_all"})
        _assert_error(resp, "firewall generate invalid default_input")

    def test_firewall_generate_malformed_port_forward_not_500(self, client):
        resp = client.post("/api/security/firewall/generate", json={
            "port_forwards": [{"bad_key": 1}],
        })
        _assert_error(resp, "firewall generate malformed port_forward")

    def test_ids_match_missing_packet(self, client):
        resp = client.post("/api/security/ids/match", json={})
        _assert_error(resp, "ids match missing packet")

    def test_p4_int_simulate_empty_path(self, client):
        resp = client.post("/api/telemetry/p4/int/simulate", json={"path": []})
        _assert_error(resp, "p4 int simulate empty path")

    def test_p4_int_simulate_load_over_100(self, client):
        resp = client.post("/api/telemetry/p4/int/simulate", json={"traffic_load_pct": 120.0})
        _assert_error(resp, "p4 int simulate load > 100")

    def test_p4_int_decode_missing_hex(self, client):
        resp = client.post("/api/telemetry/p4/int/decode", json={})
        _assert_error(resp, "p4 int decode missing hex")

    def test_sdwan_steer_empty_app_class(self, client):
        resp = client.post("/api/overlay/sdwan/steer", json={"app_class": ""})
        _assert_error(resp, "sdwan steer empty app_class")

    def test_sdwan_impair_missing_tunnel_id(self, client):
        resp = client.post("/api/overlay/sdwan/impair", json={"add_latency_ms": 10.0})
        _assert_error(resp, "sdwan impair missing tunnel_id")

    def test_sdwan_impair_loss_over_100(self, client):
        resp = client.post("/api/overlay/sdwan/impair", json={
            "tunnel_id": "lte_backup", "add_loss_pct": 150.0,
        })
        _assert_error(resp, "sdwan impair loss > 100")

    def test_sdwan_impair_invalid_status(self, client):
        resp = client.post("/api/overlay/sdwan/impair", json={
            "tunnel_id": "lte_backup", "set_status": "exploded",
        })
        _assert_error(resp, "sdwan impair invalid status")

    def test_sdwan_evaluate_bad_nested_impairment(self, client):
        resp = client.post("/api/overlay/sdwan/evaluate", json={
            "simulate_impairment": {"tunnel_id": "lte_backup", "add_loss_pct": -5.0},
        })
        _assert_error(resp, "sdwan evaluate negative nested loss")

    def test_vxlan_encap_vni_zero(self, client):
        resp = client.post("/api/overlay/vxlan/encap", json={"vni": 0})
        _assert_error(resp, "vxlan encap vni=0")

    def test_vxlan_configure_vni_overflow(self, client):
        resp = client.post("/api/overlay/vxlan/configure", json={"vni": 20_000_000})
        _assert_error(resp, "vxlan configure vni > 16777215")

    def test_vxlan_configure_port_overflow(self, client):
        resp = client.post("/api/overlay/vxlan/configure", json={"vni": 100, "udp_port": 70000})
        _assert_error(resp, "vxlan configure udp_port > 65535")

    def test_wireguard_peer_missing_pubkey(self, client):
        resp = client.post("/api/overlay/wireguard/peer", json={})
        _assert_error(resp, "wireguard peer missing public_key")

    def test_wireguard_peer_negative_keepalive(self, client):
        resp = client.post("/api/overlay/wireguard/peer", json={
            "public_key": "A" * 44, "persistent_keepalive_s": -1,
        })
        _assert_error(resp, "wireguard peer negative keepalive")

    def test_twin_surge_zero_multiplier(self, client):
        resp = client.post("/api/twin/what-if/surge", json={"multiplier": 0.0})
        _assert_error(resp, "twin surge multiplier=0")

    def test_twin_link_down_missing_link_id(self, client):
        resp = client.post("/api/twin/what-if/link-down", json={})
        _assert_error(resp, "twin link-down missing link_id")

    def test_education_grade_missing_lab_id(self, client):
        resp = client.post("/api/education/grade", json={})
        _assert_error(resp, "education grade missing lab_id")

    def test_education_guided_check_missing_step_id(self, client):
        resp = client.post("/api/education/guided/check", json={"lab_id": "lab1"})
        _assert_error(resp, "education guided check missing step_id")

    def test_education_guided_certificate_bad_score(self, client):
        resp = client.post("/api/education/guided/certificate", json={
            "lab_id": "lab1", "score": -10.0,
        })
        _assert_error(resp, "education certificate negative score")

    def test_education_guided_certificate_zero_max_score(self, client):
        resp = client.post("/api/education/guided/certificate", json={
            "lab_id": "lab1", "score": 50.0, "max_score": 0.0,
        })
        _assert_error(resp, "education certificate max_score=0")

    def test_chaos_start_empty_preset(self, client):
        resp = client.post("/api/chaos/start", json={"preset": ""})
        _assert_error(resp, "chaos start empty preset")

    def test_internet_bgp_path_zero_as(self, client):
        resp = client.post("/api/internet/bgp-path", json={"source_as": 0})
        _assert_error(resp, "internet bgp-path source_as=0")

    def test_internet_dns_trace_domain_too_long(self, client):
        resp = client.post("/api/internet/dns-trace", json={"domain": "a" * 254})
        _assert_error(resp, "internet dns-trace domain > 253")


# ─────────────────────────────────────────────────────────────────────────────
# Qolgan POST/PUT/PATCH endpointlar uchun Pydantic validatsiya testlari
# ─────────────────────────────────────────────────────────────────────────────
class TestRemainingMutationValidation:
    def test_project_save_invalid_version(self, client):
        resp = client.put("/api/projects/valid_proj_test", json={"version": 9999, "devices": {}, "links": {}})
        _assert_error(resp, "project save version > 100")

    def test_project_save_non_dict_devices(self, client):
        resp = client.put("/api/projects/valid_proj_test", json={"devices": ["bad"]})
        _assert_error(resp, "project save non-dict devices")

    def test_run_label_too_long(self, client):
        resp = client.patch("/api/runs/proj/run1", json={"label": "x" * 300})
        _assert_error(resp, "run label > 256")

    def test_run_label_non_string(self, client):
        resp = client.patch("/api/runs/proj/run1", json={"label": ["bad"]})
        _assert_error(resp, "run label non-string")

    def test_reports_compare_empty_run_ids(self, client):
        resp = client.post("/api/reports/compare", json={"project": "ospf_lab", "run_ids": []})
        _assert_error(resp, "reports compare empty run_ids")

    def test_reports_compare_too_many_run_ids(self, client):
        resp = client.post("/api/reports/compare", json={
            "project": "ospf_lab",
            "run_ids": [f"r{i}" for i in range(21)],
        })
        _assert_error(resp, "reports compare > 20 run_ids")

    def test_reports_latex_too_many_runs(self, client):
        resp = client.post("/api/reports/latex", json={"runs": [{"run_id": f"r{i}"} for i in range(21)]})
        _assert_error(resp, "reports latex > 20 runs")

    def test_reports_latex_empty_project(self, client):
        resp = client.post("/api/reports/latex", json={"project": "", "run_ids": ["r1"]})
        _assert_error(resp, "reports latex empty project")

    def test_experiments_compare_negative_start(self, client):
        resp = client.post("/api/experiments/compare", json={
            "project": "ospf_lab", "baseline_id": "e1", "candidate_id": "e2", "start_s": -5.0,
        })
        _assert_error(resp, "experiments compare negative start_s")

    def test_experiments_compare_missing_candidate(self, client):
        resp = client.post("/api/experiments/compare", json={"project": "ospf_lab", "baseline_id": "e1"})
        _assert_error(resp, "experiments compare missing candidate_id")

    def test_survivability_invalid_targets(self, client):
        resp = client.post("/api/analysis/survivability", json={
            "project": {"devices": {}, "links": {}}, "scenario": "s", "targets": "invalid",
        })
        _assert_error(resp, "survivability invalid targets")

    def test_survivability_max_cases_overflow(self, client):
        resp = client.post("/api/analysis/survivability", json={
            "project": {"devices": {}, "links": {}}, "scenario": "s", "max_cases": 50000,
        })
        _assert_error(resp, "survivability max_cases > 20000")

    def test_net_link_patch_strict_bool(self, client):
        resp = client.patch("/api/net/link/l1", json={"up": "false"})
        _assert_error(resp, "net link patch string up")

    def test_experiments_repetitions_overflow(self, client):
        resp = client.post("/api/experiments", json={
            "project": {"devices": {}, "links": {}}, "scenario": "s", "repetitions": 1000,
        })
        _assert_error(resp, "experiments repetitions > 500")

    def test_campaigns_too_many_values(self, client):
        resp = client.post("/api/campaigns", json={
            "project": {"devices": {}, "links": {}}, "scenario": "s",
            "param": {"kind": "link", "link": "l1", "field": "bw"},
            "values": list(range(12)),
        })
        _assert_error(resp, "campaigns values > 8")

    def test_automation_pyats_post_non_dict_devices(self, client):
        resp = client.post("/api/automation/pyats/testbed", json={"devices": ["bad"]})
        _assert_error(resp, "automation pyats non-dict devices")

    def test_converter_export_empty_name(self, client):
        resp = client.post("/api/convert/export/cml", json={"name": "", "devices": {}})
        _assert_error(resp, "converter export empty name")

