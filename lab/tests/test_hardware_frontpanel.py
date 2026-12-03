import unittest
from fastapi.testclient import TestClient

from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.drivers.mininet_driver import MininetDriver
from lab.server import create_app


def get_sample_project():
    return {
        "version": 1,
        "name": "test_proj",
        "devices": {
            "pc1": {
                "id": 1,
                "type": "host",
                "x": 100,
                "y": 100,
                "config": {
                    "interfaces": {
                        "pc1-eth1": {"ip": "10.0.1.10/24"}
                    }
                }
            },
            "r1": {
                "id": 2,
                "type": "router",
                "x": 250,
                "y": 100,
                "config": {
                    "interfaces": {
                        "r1-eth1": {"ip": "10.0.1.1/24"},
                        "r1-eth2": {"ip": "10.0.2.1/24"}
                    }
                }
            },
            "s1": {
                "id": 3,
                "type": "switch",
                "x": 400,
                "y": 100,
                "config": {}
            },
            "pc2": {
                "id": 4,
                "type": "host",
                "x": 550,
                "y": 100,
                "config": {
                    "interfaces": {
                        "pc2-eth1": {"ip": "10.0.2.10/24"}
                    }
                }
            }
        },
        "links": {
            "l1": {
                "a": {"dev": "pc1", "port": 1},
                "b": {"dev": "r1", "port": 1},
                "params": {"bw": 50, "delay": "1ms", "loss": 0, "jitter": "0ms", "queue": 1000, "medium": "wire", "qdisc": "fifo"}
            },
            "l2": {
                "a": {"dev": "r1", "port": 2},
                "b": {"dev": "s1", "port": 1},
                "params": {"bw": 100, "delay": "2ms", "loss": 0, "jitter": "0ms", "queue": 1000, "medium": "wire", "qdisc": "fifo"}
            },
            "l3": {
                "a": {"dev": "s1", "port": 2},
                "b": {"dev": "pc2", "port": 1},
                "params": {"bw": 50, "delay": "1ms", "loss": 0, "jitter": "0ms", "queue": 1000, "medium": "wire", "qdisc": "fifo"}
            }
        }
    }



class TestHardwareFrontpanel(unittest.TestCase):

    def test_demo_driver_inspect_pc_hardware_sections(self):
        sample_project = get_sample_project()
        bus = EventBus()
        drv = DemoDriver(bus)
        drv.start(sample_project)
        try:
            res = drv.inspect("pc1")
            assert res["device"] == "pc1"
            assert res["type"] == "host"

            titles = [s["title"] for s in res["sections"]]
            assert "Hardware: Old panel va portlar (NIC / PHY)" in titles
            assert "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)" in titles
            assert "Hardware: Link parametrlar va kabel diagnostikasi (TDR)" in titles
            assert "Hardware: PHY hisoblagichlari va telemetriya" in titles

            # Check Old panel va portlar
            p_sec = next(s for s in res["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            assert p_sec["kind"] == "table"
            assert p_sec["columns"] == [
                "Port", "Interfeys", "Ulanish", "Holat", "MAC", "IP",
                "Transceiver", "Tezlik", "Kechikish", "MTU", "Duplex",
                "TX pkt", "RX pkt", "Drop"
            ]
            assert len(p_sec["rows"]) == 1
            row = p_sec["rows"][0]
            assert row[0] == 1
            assert row[1] == "eth1"
            assert "r1" in row[2]
            assert row[3] == "UP"
            assert "1000BASE-T RJ45" in row[6]
            assert row[7] == "50 Mbps"
            assert row[8] == "1.0 ms"
            assert row[10] == "Full"

            # Check tc netem / qdisc
            tc_sec = next(s for s in res["sections"] if s["title"] == "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)")
            assert tc_sec["kind"] == "text"
            assert "qdisc netem 1: dev eth1 root refcnt 2" in tc_sec["text"]
            assert "delay 1.0ms" in tc_sec["text"]
            assert "rate 50Mbit" in tc_sec["text"]
            assert "token bucket rate: 50.0Mbit" in tc_sec["text"]
            assert "netem: latency 1.0ms loss 0% jitter 0.0ms" in tc_sec["text"]

            # Check TDR
            tdr_sec = next(s for s in res["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            assert tdr_sec["kind"] == "table"
            assert tdr_sec["columns"] == [
                "Link ID", "Bog'langan", "Kabel turi", "Kechikish", "O'tkazish qobiliyati", "Loss", "Kabel holati"
            ]
            assert len(tdr_sec["rows"]) == 1
            t_row = tdr_sec["rows"][0]
            assert t_row[0] == "l1"
            assert "r1" in t_row[1]
            assert t_row[2] == "Cat6 UTP"
            assert t_row[3] == "1.0 ms"
            assert t_row[4] == "50 Mbps"
            assert t_row[5] == "0%"
            assert "NORMAL (Pins 1-8 OK)" in t_row[6]

            # Verify UI tab filtering: which === 'hw' vs which === 'tables'
            import re
            hw_re = re.compile(r"hardware|pipeline|navbat|qdisc|port|trace|STP|radio", re.IGNORECASE)
            hw_secs = [s for s in res["sections"] if s.get("kind") == "pipeline" or hw_re.search(s["title"])]
            table_secs = [s for s in res["sections"] if s.get("kind") != "pipeline" and not re.search(r"hardware|trace", s["title"], re.IGNORECASE)]

            hw_titles = [s["title"] for s in hw_secs]
            assert "Hardware: Old panel va portlar (NIC / PHY)" in hw_titles
            assert "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)" in hw_titles
            assert "Hardware: Link parametrlar va kabel diagnostikasi (TDR)" in hw_titles
            assert "Hardware: PHY hisoblagichlari va telemetriya" in hw_titles
            assert "Routing jadvali" not in hw_titles
            assert "Interfeyslar" not in hw_titles

            table_titles = [s["title"] for s in table_secs]
            assert "Routing jadvali" in table_titles
            assert "Interfeyslar" in table_titles
            assert "Hardware: Old panel va portlar (NIC / PHY)" not in table_titles
        finally:
            drv.stop()


    def test_demo_driver_inspect_router_and_switch(self):
        sample_project = get_sample_project()
        bus = EventBus()
        drv = DemoDriver(bus)
        drv.start(sample_project)
        try:
            # Router inspect
            r_res = drv.inspect("r1")
            r_titles = [s["title"] for s in r_res["sections"]]
            assert "Hardware: Old panel va portlar (NIC / PHY)" in r_titles
            assert "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)" in r_titles
            assert "Hardware: Link parametrlar va kabel diagnostikasi (TDR)" in r_titles
            assert "Hardware: PHY hisoblagichlari va telemetriya" in r_titles
            assert "Routing jadvali" in r_titles

            r_port_sec = next(s for s in r_res["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            assert len(r_port_sec["rows"]) == 2  # eth0 -> pc1, eth1 -> s1

            # Switch inspect
            s_res = drv.inspect("s1")
            s_titles = [s["title"] for s in s_res["sections"]]
            assert "Hardware: Old panel va portlar (NIC / PHY)" in s_titles
            assert "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)" in s_titles
            assert "Hardware: Link parametrlar va kabel diagnostikasi (TDR)" in s_titles
            assert "Hardware: PHY hisoblagichlari va telemetriya" in s_titles
            assert "Portlar" in s_titles
            assert "MAC jadvali (FDB)" in s_titles
        finally:
            drv.stop()


    def test_mininet_driver_hardware_sections(self):
        sample_project = get_sample_project()
        bus = EventBus()
        drv = MininetDriver(bus)
        drv.project = sample_project

        # Router hardware sections
        r_secs = drv._hardware_sections("r1")
        r_titles = [s["title"] for s in r_secs]
        assert "Hardware: Old panel va portlar (NIC / PHY)" in r_titles
        assert "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)" in r_titles
        assert "Hardware: Link parametrlar va kabel diagnostikasi (TDR)" in r_titles
        assert "Hardware: PHY hisoblagichlari va telemetriya" in r_titles

        p_sec = next(s for s in r_secs if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
        assert len(p_sec["rows"]) == 2
        assert p_sec["columns"] == [
            "Port", "Interfeys", "Ulanish", "Holat", "MAC", "IP",
            "Transceiver", "Tezlik", "Kechikish", "MTU", "Duplex",
            "TX pkt", "RX pkt", "Drop"
        ]

        tc_sec = next(s for s in r_secs if s["title"] == "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)")
        assert "qdisc netem 1:" in tc_sec["text"]
        assert "rate 50Mbit" in tc_sec["text"]

        # Switch hardware sections
        s_secs = drv._hardware_sections("s1")
        s_titles = [s["title"] for s in s_secs]
        assert "Hardware: Old panel va portlar (NIC / PHY)" in s_titles
        assert "Hardware: Link parametrlar va kabel diagnostikasi (TDR)" in s_titles


    def test_server_port_rest_api_endpoints(self):
        sample_project = get_sample_project()
        app = create_app(driver_name="demo")
        client = TestClient(app)

        # Start network
        start_resp = client.post("/api/net/start", json={"project": sample_project})
        assert start_resp.status_code == 200

        # 1. Ping test across port (pc1 port 1 -> r1)
        ping_resp = client.post("/api/device/pc1/port/1/ping-test")
        assert ping_resp.status_code == 200
        pdata = ping_resp.json()
        assert pdata["ok"] is True
        assert pdata["rtt_ms"] >= 2.0  # RTT >= 2 * 1ms propagation delay
        assert pdata["loss"] == 0
        assert pdata["tx_pkts"] == 4
        assert pdata["rx_pkts"] == 4
        assert "64 bytes from r1" in pdata["output"]

        # Also test via /api/net/device/... alias
        ping_alias = client.post("/api/net/device/pc1/port/eth1/ping-test")
        assert ping_alias.status_code == 200
        assert ping_alias.json()["ok"] is True

        # Inspect pc1: verify live packet counters incremented by ping tests
        ins_after_ping = client.get("/api/net/inspect/pc1").json()
        p_sec_ping = next(s for s in ins_after_ping["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
        assert p_sec_ping["rows"][0][11] >= 8  # TX pkt (4 + 4)
        assert p_sec_ping["rows"][0][12] >= 8  # RX pkt (4 + 4)

        # 2. Port toggle (pc1 port 1)
        toggle_resp = client.post("/api/device/pc1/port/1/toggle")
        assert toggle_resp.status_code == 200
        tdata = toggle_resp.json()
        assert tdata["ok"] is True
        assert tdata["up"] is False  # toggled from UP to DOWN

        # Ping test while port is DOWN
        ping_down = client.post("/api/device/pc1/port/1/ping-test")
        assert ping_down.status_code == 200
        pd_data = ping_down.json()
        assert pd_data["ok"] is False
        assert pd_data["loss"] == 100
        assert pd_data["tx_pkts"] == 4
        assert pd_data["rx_pkts"] == 0
        assert "link DOWN" in pd_data["output"]

        # Inspect pc1 while port is DOWN
        ins_down = client.get("/api/net/inspect/pc1").json()
        p_sec = next(s for s in ins_down["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
        assert p_sec["rows"][0][3] == "DOWN"
        tdr_sec = next(s for s in ins_down["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
        assert "FAULT / LINK DOWN" in tdr_sec["rows"][0][6]

        # Toggle back to UP
        toggle_up = client.post("/api/device/pc1/port/1/toggle", json={"up": True})
        assert toggle_up.status_code == 200
        assert toggle_up.json()["up"] is True

        # 3. Port config update (pc1 port 1)
        cfg_resp = client.post("/api/device/pc1/port/1/config", json={
            "bw": 80,
            "delay": "2.5ms",
            "loss": 1
        })
        assert cfg_resp.status_code == 200
        cdata = cfg_resp.json()
        assert cdata["ok"] is True
        assert cdata["params"]["bw"] == 80
        assert cdata["params"]["delay"] == "2.5ms"
        assert cdata["params"]["loss"] == 1

        # Inspect pc1 to verify updated link parameters
        ins_updated = client.get("/api/net/inspect/pc1").json()
        p_sec_upd = next(s for s in ins_updated["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
        assert p_sec_upd["rows"][0][7] == "80 Mbps"
        assert p_sec_upd["rows"][0][8] == "2.5 ms"

        tdr_upd = next(s for s in ins_updated["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
        assert tdr_upd["rows"][0][4] == "80 Mbps"
        assert tdr_upd["rows"][0][3] == "2.5 ms"
        assert tdr_upd["rows"][0][5] == "1%"

        # Stop network
        stop_resp = client.post("/api/net/stop")
        assert stop_resp.status_code == 200

        # Test error cases when network is stopped or invalid
        err_resp = client.post("/api/device/pc1/port/1/ping-test")
        assert err_resp.status_code in (400, 500)


    def test_server_port_error_handling(self):
        sample_project = get_sample_project()
        app = create_app(driver_name="demo")
        client = TestClient(app)

        # Start network
        start_resp = client.post("/api/net/start", json={"project": sample_project})
        assert start_resp.status_code == 200

        # Nonexistent device
        resp = client.post("/api/device/unknown_dev/port/1/toggle")
        assert resp.status_code in (400, 404, 500)

        # Nonexistent port
        resp2 = client.post("/api/device/pc1/port/99/toggle")
        assert resp2.status_code in (400, 404, 500)

        # Ping test on nonexistent port
        resp3 = client.post("/api/device/pc1/port/99/ping-test")
        assert resp3.status_code in (400, 404, 500)

        # Config update on nonexistent port
        resp4 = client.post("/api/device/pc1/port/99/config", json={"bw": 100})
        assert resp4.status_code in (400, 404, 500)

        client.post("/api/net/stop")


    def test_mininet_driver_inspect_complete(self):
        sample_project = get_sample_project()
        from unittest.mock import MagicMock
        bus = EventBus()
        drv = MininetDriver(bus)
        drv.project = sample_project
        drv.started_at = 1000.0

        mock_link = MagicMock()
        mock_link.intf1 = MagicMock()
        mock_link.intf2 = MagicMock()
        mock_link.intf1.params = {}
        mock_link.intf2.params = {}
        drv._links = {"l1": mock_link, "l2": mock_link, "l3": mock_link}

        # Host inspect
        host_secs = drv._hardware_sections("pc1")
        assert any("Old panel va portlar" in s["title"] for s in host_secs)
        assert any("Trafik shakllantirish" in s["title"] for s in host_secs)
        assert any("TDR" in s["title"] for s in host_secs)
        assert any("PHY hisoblagichlari" in s["title"] for s in host_secs)

        # Toggle link in MininetDriver
        toggle_res = drv.port_toggle("pc1", 1)
        assert toggle_res["ok"] is True
        assert toggle_res["up"] is False

        # Ping test when link is down
        ping_down = drv.port_ping_test("pc1", 1)
        assert ping_down["ok"] is False
        assert ping_down["loss"] == 100

        # Toggle back up
        toggle_up = drv.port_toggle("pc1", 1, up=True)
        assert toggle_up["ok"] is True
        assert toggle_up["up"] is True

        # Ping test when link is up
        ping_up = drv.port_ping_test("pc1", 1)
        assert ping_up["ok"] is True
        assert ping_up["loss"] == 0
        assert ping_up["rtt_ms"] > 0

        # Config update in MininetDriver
        cfg_res = drv.port_config("pc1", 1, {"bw": 75, "delay": "3ms"})
        assert cfg_res["ok"] is True
        assert cfg_res["params"]["bw"] == 75
        assert cfg_res["params"]["delay"] == "3ms"



if __name__ == "__main__":
    unittest.main()
