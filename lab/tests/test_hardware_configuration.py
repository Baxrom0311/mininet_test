"""Comprehensive unit tests for Hardware Configuration Engine and Driver Support.

Tests GET and POST hardware config endpoints, live MTU/MAC updates,
cable fault simulations, PHY loopback, and hardware inspection tables.
"""

import unittest
from unittest.mock import MagicMock, call

from fastapi.testclient import TestClient

from lab.drivers.base import EventBus
from lab.drivers.demo_driver import DemoDriver
from lab.drivers.mininet_driver import MininetDriver
from lab.server import create_app


def create_sample_project():
    return {
        "version": 1,
        "name": "hw_test_proj",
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
            }
        },
        "links": {
            "l1": {
                "a": {"dev": "pc1", "port": 1},
                "b": {"dev": "r1", "port": 1},
                "params": {"bw": 100, "delay": "1ms", "loss": 0, "jitter": "0ms", "queue": 1000, "medium": "wire", "qdisc": "fifo"}
            },
            "l2": {
                "a": {"dev": "r1", "port": 2},
                "b": {"dev": "s1", "port": 1},
                "params": {"bw": 1000, "delay": "0.5ms", "loss": 0, "jitter": "0ms", "queue": 1000, "medium": "wire", "qdisc": "fifo"}
            }
        }
    }


class TestHardwareConfiguration(unittest.TestCase):

    def setUp(self):
        self.project = create_sample_project()
        self.bus = EventBus()

    # 1. DemoDriver GET & POST Hardware Config
    def test_demo_driver_port_hardware_config_and_get(self):
        drv = DemoDriver(self.bus)
        drv.start(self.project)
        try:
            hw_config = {
                "mtu": 9000,
                "mac": "00:aa:bb:cc:dd:ee",
                "speed": 10000,
                "duplex": "Half",
                "autoneg": False,
                "transceiver": "10GBASE-SR SFP+",
                "eee": False,
                "mdix": "mdi",
                "loopback": "internal",
                "power": "normal",
                "ber": "1.0e-9",
                "cable_type": "Fiber OM3",
                "cable_length_m": 45.0,
                "cable_fault": "none"
            }
            res = drv.port_hardware_config("pc1", 1, hw_config)
            self.assertTrue(res["ok"])
            self.assertEqual(res["device"], "pc1")
            self.assertEqual(res["port"], 1)
            self.assertEqual(res["hardware"]["mtu"], 9000)
            self.assertEqual(res["hardware"]["mac"], "00:aa:bb:cc:dd:ee")
            self.assertEqual(res["hardware"]["transceiver"], "10GBASE-SR SFP+")
            self.assertFalse(res["hardware"]["eee"])

            # Verify persisted in device config
            dev = drv.project["devices"]["pc1"]
            self.assertIn("hardware", dev["config"])
            self.assertIn("1", dev["config"]["hardware"])
            self.assertEqual(dev["config"]["hardware"]["1"]["mtu"], 9000)

            # GET port hardware
            get_res = drv.get_port_hardware("pc1", 1)
            self.assertTrue(get_res["ok"])
            self.assertEqual(get_res["hardware"]["mac"], "00:aa:bb:cc:dd:ee")
            self.assertEqual(get_res["hardware"]["cable_type"], "Fiber OM3")

            # Error cases
            with self.assertRaises(Exception):
                drv.port_hardware_config("unknown_node", 1, hw_config)
            with self.assertRaises(Exception):
                drv.port_hardware_config("pc1", 99, hw_config)
        finally:
            drv.stop()

    # 2. Inspection Tables Verification with Custom Hardware Config
    def test_inspection_tables_with_custom_hardware_config(self):
        drv = DemoDriver(self.bus)
        drv.start(self.project)
        try:
            hw_config = {
                "mtu": 9000,
                "mac": "02:11:22:33:44:55",
                "speed": "10 Gbps",
                "duplex": "Half",
                "transceiver": "10GBASE-LR SFP+",
                "eee": False,
                "mdix": "mdix",
                "loopback": "internal",
                "ber": "1.0e-9",
                "cable_type": "Fiber OS2",
                "cable_length_m": 85.0,
                "cable_fault": "none"
            }
            drv.port_hardware_config("pc1", 1, hw_config)

            ins = drv.inspect("pc1")
            sections = ins["sections"]
            titles = [s["title"] for s in sections]

            self.assertIn("Hardware: Old panel va portlar (NIC / PHY)", titles)
            self.assertIn("Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)", titles)
            self.assertIn("Hardware: Link parametrlar va kabel diagnostikasi (TDR)", titles)
            self.assertIn("Hardware: PHY hisoblagichlari va telemetriya", titles)

            # Check Port Table
            port_sec = next(s for s in sections if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["kind"], "table")
            row = port_sec["rows"][0]
            self.assertEqual(row[0], 1)
            self.assertEqual(row[1], "eth1")
            self.assertEqual(row[4], "02:11:22:33:44:55")  # Custom MAC
            self.assertEqual(row[6], "10GBASE-LR SFP+")      # Custom Transceiver
            self.assertEqual(row[7], "10 Gbps")              # Custom Speed
            self.assertEqual(row[9], 9000)                  # Custom MTU
            self.assertEqual(row[10], "Half")               # Custom Duplex

            # Check TDR Table
            tdr_sec = next(s for s in sections if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            t_row = tdr_sec["rows"][0]
            self.assertEqual(t_row[2], "Fiber OS2")          # Custom Cable Type
            self.assertIn("85.0m", t_row[6])                # Cable length in TDR status
            self.assertIn("NORMAL (Pins 1-8 OK)", t_row[6])

            # Check PHY Table
            phy_sec = next(s for s in sections if s["title"] == "Hardware: PHY hisoblagichlari va telemetriya")
            phy_dict = {r[0]: r[1] for r in phy_sec["rows"]}
            self.assertIn("Internal Loopback Active", phy_dict["Link Status Register (BMSR)"])
            self.assertIn("MDI-X", phy_dict["MDI/MDI-X Holati"])
            self.assertIn("1.0e-9", phy_dict["Bit Error Rate (BER)"])
            self.assertIn("O'chirilgan", phy_dict["Energy Efficient Ethernet (EEE)"])
            self.assertIn("85.0m", phy_dict["Kabel Diagnostikasi (TDR)"])
        finally:
            drv.stop()

    # 3. Cable Fault Simulations (open, short, crosstalk, attenuation, none)
    def test_cable_fault_simulations(self):
        drv = DemoDriver(self.bus)
        drv.start(self.project)
        try:
            # 3.1 open_pair_1_2 -> Link goes DOWN
            drv.port_hardware_config("pc1", 1, {"cable_fault": "open_pair_1_2", "cable_length_m": 25.0})
            ins = drv.inspect("pc1")
            port_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["rows"][0][3], "DOWN")
            tdr_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            self.assertIn("FAULT / OPEN", tdr_sec["rows"][0][6])
            self.assertIn("25.0m", tdr_sec["rows"][0][6])
            self.assertEqual(tdr_sec["rows"][0][5], "100%")

            # 3.2 short_pair_3_6 -> Link goes DOWN
            drv.port_hardware_config("pc1", 1, {"cable_fault": "short_pair_3_6", "cable_length_m": 30.0})
            ins = drv.inspect("pc1")
            port_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["rows"][0][3], "DOWN")
            tdr_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            self.assertIn("FAULT / SHORT", tdr_sec["rows"][0][6])
            self.assertIn("30.0m", tdr_sec["rows"][0][6])

            # 3.3 cross_talk -> high loss
            drv.port_hardware_config("pc1", 1, {"cable_fault": "cross_talk", "cable_length_m": 12.0})
            ins = drv.inspect("pc1")
            tdr_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            self.assertIn("FAULT / CROSSTALK", tdr_sec["rows"][0][6])
            self.assertEqual(drv.project["links"]["l1"]["params"]["loss"], 50)

            # 3.4 attenuation -> increased loss
            drv.port_hardware_config("pc1", 1, {"cable_fault": "attenuation", "cable_length_m": 90.0})
            ins = drv.inspect("pc1")
            tdr_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            self.assertIn("FAULT / ATTENUATION", tdr_sec["rows"][0][6])
            self.assertEqual(drv.project["links"]["l1"]["params"]["loss"], 25)

            # 3.5 none -> restore normal
            drv.port_hardware_config("pc1", 1, {"cable_fault": "none", "cable_length_m": 10.0})
            ins = drv.inspect("pc1")
            port_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["rows"][0][3], "UP")
            tdr_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
            self.assertIn("NORMAL (Pins 1-8 OK)", tdr_sec["rows"][0][6])
        finally:
            drv.stop()

    # 4. PHY Loopback Modes (internal, remote, none)
    def test_phy_loopback_modes(self):
        drv = DemoDriver(self.bus)
        drv.start(self.project)
        try:
            # Internal loopback
            drv.port_hardware_config("pc1", 1, {"loopback": "internal"})
            ins = drv.inspect("pc1")
            phy_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: PHY hisoblagichlari va telemetriya")
            phy_dict = {r[0]: r[1] for r in phy_sec["rows"]}
            self.assertIn("Internal Loopback Active", phy_dict["Link Status Register (BMSR)"])

            # Remote loopback
            drv.port_hardware_config("pc1", 1, {"loopback": "remote"})
            ins = drv.inspect("pc1")
            phy_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: PHY hisoblagichlari va telemetriya")
            phy_dict = {r[0]: r[1] for r in phy_sec["rows"]}
            self.assertIn("Remote Loopback Active", phy_dict["Link Status Register (BMSR)"])

            # Normal (none)
            drv.port_hardware_config("pc1", 1, {"loopback": "none"})
            ins = drv.inspect("pc1")
            phy_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: PHY hisoblagichlari va telemetriya")
            phy_dict = {r[0]: r[1] for r in phy_sec["rows"]}
            self.assertIn("Link UP, Auto-Neg Complete", phy_dict["Link Status Register (BMSR)"])
        finally:
            drv.stop()

    # 5. Power States (standby, low_power, normal)
    def test_port_power_modes(self):
        drv = DemoDriver(self.bus)
        drv.start(self.project)
        try:
            drv.port_hardware_config("pc1", 1, {"power": "standby"})
            ins = drv.inspect("pc1")
            port_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["rows"][0][3], "STANDBY")

            drv.port_hardware_config("pc1", 1, {"power": "low_power"})
            ins = drv.inspect("pc1")
            port_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["rows"][0][3], "LOW POWER")

            drv.port_hardware_config("pc1", 1, {"power": "normal"})
            ins = drv.inspect("pc1")
            port_sec = next(s for s in ins["sections"] if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
            self.assertEqual(port_sec["rows"][0][3], "UP")
        finally:
            drv.stop()

    # 6. MininetDriver Live MTU & MAC Updates & Interface Name in tc
    def test_mininet_driver_live_mtu_and_mac_updates(self):
        drv = MininetDriver(self.bus)
        drv.project = self.project
        drv.started_at = 1000.0

        mock_node = MagicMock()
        mock_node.pid = 1234
        mock_node.cmd.return_value = ""
        drv.net = {"pc1": mock_node, "r1": mock_node, "s1": mock_node}

        mock_link = MagicMock()
        mock_link.intf1 = MagicMock()
        mock_link.intf2 = MagicMock()
        mock_link.intf1.params = {}
        mock_link.intf2.params = {}
        drv._links = {"l1": mock_link, "l2": mock_link}

        # Apply MTU and MAC
        res = drv.port_hardware_config("pc1", 1, {"mtu": 9000, "mac": "02:00:00:11:22:33"})
        self.assertTrue(res["ok"])
        self.assertEqual(res["hardware"]["mtu"], 9000)
        self.assertEqual(res["hardware"]["mac"], "02:00:00:11:22:33")

        # Verify live commands executed with actual interface name pc1-eth1
        expected_calls = [
            call("ip link set dev pc1-eth1 mtu 9000"),
            call("ip link set dev pc1-eth1 address 02:00:00:11:22:33")
        ]
        mock_node.cmd.assert_has_calls(expected_calls, any_order=True)

        # Verify _inspect_hardware does not raise and does not contain 'Cannot find device "eth1"'
        secs = drv._inspect_hardware("pc1", node=mock_node)
        tc_sec = next(s for s in secs if s["title"] == "Hardware: Trafik shakllantirish va navbatlar (tc netem / qdisc)")
        self.assertNotIn('Cannot find device "eth1"', tc_sec["text"])

        # Check port table in mininet inspection
        p_sec = next(s for s in secs if s["title"] == "Hardware: Old panel va portlar (NIC / PHY)")
        row = p_sec["rows"][0]
        self.assertEqual(row[4], "02:00:00:11:22:33")  # MAC
        self.assertEqual(row[9], 9000)                  # MTU

    # 7. FastAPI Server REST API Endpoints (GET and POST /api/device/... and /api/net/device/...)
    def test_server_rest_api_hardware_endpoints(self):
        app = create_app(driver_name="demo")
        client = TestClient(app)

        # Start network
        start_resp = client.post("/api/net/start", json={"project": self.project})
        self.assertEqual(start_resp.status_code, 200)

        # 7.1 POST /api/device/{name}/port/{port}/hardware
        post_resp = client.post("/api/device/pc1/port/1/hardware", json={
            "mtu": 9000,
            "mac": "00:50:56:00:00:01",
            "duplex": "Full",
            "speed": 1000,
            "transceiver": "1000BASE-SX Fiber",
            "cable_type": "Fiber OM3",
            "cable_length_m": 75.0,
            "eee": False,
            "mdix": "mdi",
            "loopback": "internal",
            "ber": "1.0e-9"
        })
        self.assertEqual(post_resp.status_code, 200)
        data = post_resp.json()
        self.assertTrue(data["ok"])
        self.assertEqual(data["device"], "pc1")
        self.assertEqual(data["port"], 1)
        self.assertEqual(data["hardware"]["mtu"], 9000)
        self.assertEqual(data["hardware"]["mac"], "00:50:56:00:00:01")

        # 7.2 GET /api/device/{name}/port/{port}/hardware
        get_resp = client.get("/api/device/pc1/port/1/hardware")
        self.assertEqual(get_resp.status_code, 200)
        get_data = get_resp.json()
        self.assertTrue(get_data["ok"])
        self.assertEqual(get_data["hardware"]["mtu"], 9000)
        self.assertEqual(get_data["hardware"]["cable_type"], "Fiber OM3")
        self.assertEqual(get_data["hardware"]["cable_length_m"], 75.0)

        # 7.3 Also test via /api/net/device/{name}/port/{port}/hardware alias
        post_alias = client.post("/api/net/device/pc1/port/eth1/hardware", json={"cable_fault": "cross_talk"})
        self.assertEqual(post_alias.status_code, 200)
        self.assertEqual(post_alias.json()["hardware"]["cable_fault"], "cross_talk")

        get_alias = client.get("/api/net/device/pc1/port/eth1/hardware")
        self.assertEqual(get_alias.status_code, 200)
        self.assertEqual(get_alias.json()["hardware"]["cable_fault"], "cross_talk")

        # 7.4 Inspect device to verify live effect via API
        ins_resp = client.get("/api/net/inspect/pc1")
        self.assertEqual(ins_resp.status_code, 200)
        ins_data = ins_resp.json()
        tdr_sec = next(s for s in ins_data["sections"] if s["title"] == "Hardware: Link parametrlar va kabel diagnostikasi (TDR)")
        self.assertIn("FAULT / CROSSTALK", tdr_sec["rows"][0][6])

        # 7.5 Error handling on nonexistent device / port
        err_dev = client.post("/api/device/nonexistent/port/1/hardware", json={"mtu": 1500})
        self.assertIn(err_dev.status_code, (400, 404))

        err_port = client.post("/api/device/pc1/port/999/hardware", json={"mtu": 1500})
        self.assertIn(err_port.status_code, (400, 404))

        # Stop network
        stop_resp = client.post("/api/net/stop")
        self.assertEqual(stop_resp.status_code, 200)


if __name__ == "__main__":
    unittest.main()
