"""Comprehensive Unit Tests for NetOps Telemetry, Automation, and PCAP Exporter.

Tests:
1. Prometheus Exporter (generate_metrics):
   - Metrics format conformance (HELP, TYPE, gauge/counter)
   - Device status (netlab_device_up, netlab_device_info)
   - Interface metrics (rx/tx bytes, rx/tx drops, interface up)
   - Queue depth metrics (depth packets, depth bytes, drops, limit)
   - TCP transport metrics (RTT, CWND, acked bytes, retransmissions)
   - BGP metrics (session up, prefixes received, prefixes advertised)
2. Ansible Exporter (generate_ansible_bundle):
   - ZIP bundle validation
   - Inventory generation (routers, switches, hosts, mgmt IPs)
   - Group vars (all.yml, routers.yml, switches.yml, hosts.yml)
   - Host vars per device (interfaces, IPs, gateways, FRR daemons)
   - Roles (interfaces, frr) and playbooks (site.yml)
3. Terraform Exporter (generate_terraform_hcl):
   - HCL2 syntax and block validation
   - netlab_device resource generation
   - netlab_link resource generation with QoS parameters
   - Outputs generation
4. Libpcap Exporter (create_pcap_bytes & export_link_pcap):
   - Global header validation (0xa1b2c3d4, v2.4, snaplen 65535, Ethernet)
   - Packet synthesis (Ethernet II, ARP, IPv4, TCP, UDP, ICMP)
   - tcpdump binary verification of exported PCAP files
5. API Server Endpoints:
   - /metrics & /api/telemetry/metrics
   - /api/telemetry/pcap/link/{lid}
   - /api/automation/ansible
   - /api/automation/terraform
"""

import io
import json
import os
import struct
import subprocess
import tempfile
import unittest
import zipfile

try:
    import yaml
except ImportError:
    yaml = None

try:
    from fastapi.testclient import TestClient
    from lab.server import create_app
except ImportError:
    TestClient = None
    create_app = None

from lab.model import empty_project
from lab.telemetry.prometheus_exporter import generate_metrics
from lab.automation.ansible_exporter import generate_ansible_bundle
from lab.automation.terraform_exporter import generate_terraform_hcl
from lab.pcap_exporter import (
    PCAP_MAGIC_MICROSECONDS,
    create_pcap_bytes,
    export_link_pcap,
    synthesize_arp_frame,
    synthesize_ethernet_frame,
)
from lab.telemetry import telemetry_manager, TCPInfoSample


class TestPrometheusExporter(unittest.TestCase):
    """Tests for Prometheus / OpenMetrics generator."""

    def setUp(self):
        try:
            from lab.telemetry.manager import telemetry_manager
            with telemetry_manager._lock:
                telemetry_manager._streams.clear()
        except Exception:
            pass
        with open("lab/examples/ospf_lab.json") as f:
            self.ospf_proj = json.load(f)
        with open("lab/examples/bgp_lab.json") as f:
            self.bgp_proj = json.load(f)

    def test_metrics_empty_project(self):
        p = empty_project("test_empty")
        out = generate_metrics(p)
        self.assertIsInstance(out, str)
        self.assertIn("# HELP netlab_device_up", out)
        self.assertIn("# TYPE netlab_device_up gauge", out)
        self.assertIn("# HELP netlab_interface_rx_bytes_total", out)
        self.assertIn("# HELP netlab_queue_depth_packets", out)
        self.assertRegex(out, r"netlab_tcp_active_connections \d+")

    def test_metrics_ospf_project(self):
        out = generate_metrics(self.ospf_proj)
        self.assertIn('netlab_device_up{device="r1",type="router"} 1', out)
        self.assertIn('netlab_device_up{device="pc1",type="host"} 1', out)
        self.assertIn('netlab_interface_up{device="r1",interface="r1-eth1"} 1', out)
        self.assertIn('netlab_queue_limit_packets{dst="s1",link="l1",qdisc="fifo",src="pc1"} 1000', out)
        self.assertIn('netlab_queue_depth_packets{dst="s1",link="l1",qdisc="fifo",src="pc1"} 0', out)

    def test_metrics_bgp_project(self):
        out = generate_metrics(self.bgp_proj)
        self.assertIn("netlab_bgp_session_up", out)
        self.assertIn("netlab_bgp_prefixes_received", out)
        self.assertIn("netlab_bgp_prefixes_advertised", out)
        self.assertIn('device="r1"', out)
        self.assertIn('neighbor="10.12.0.2"', out)

    def test_metrics_with_active_driver_and_traffic(self):
        class MockDriver:
            running = True
            _traffic = {"l1": [15000, 30000]}

        driver = MockDriver()
        out = generate_metrics(self.ospf_proj, driver=driver)
        self.assertIn('netlab_interface_tx_bytes_total{device="pc1",interface="pc1-eth1"} 15000', out)
        self.assertIn('netlab_interface_rx_bytes_total{device="pc1",interface="pc1-eth1"} 30000', out)

    def test_metrics_with_telemetry_stream(self):
        # Ingest a mock TCP sample
        sample = TCPInfoSample(
            src_ip="10.0.1.10",
            src_port=5000,
            dst_ip="10.0.2.20",
            dst_port=80,
            snd_cwnd=42,
            snd_ssthresh=64,
            rtt_ms=15.5,
            rttvar_ms=2.1,
            bytes_acked=131072,
            total_retrans=3,
            timestamp=100.0,
        )
        telemetry_manager.ingest_tcp_sample(sample)
        out = generate_metrics(self.ospf_proj)
        self.assertIn("netlab_tcp_active_connections", out)
        self.assertIn("10.0.1.10:5000->10.0.2.20:80", out)
        self.assertIn('netlab_tcp_cwnd_packets{dst="10.0.2.20",src="10.0.1.10",stream="10.0.1.10:5000->10.0.2.20:80"} 42', out)
        self.assertIn('netlab_tcp_rtt_seconds{dst="10.0.2.20",src="10.0.1.10",stream="10.0.1.10:5000->10.0.2.20:80"} 0.0155', out)

    def test_metrics_with_custom_telemetry_manager_and_live_queues(self):
        from lab.telemetry.manager import TelemetryManager

        mgr = TelemetryManager()
        mgr.queue_tracker.simulate_sample(
            dev="pc1-eth1",
            node="pc1",
            kind="fq_codel",
            backlog_packets=14,
            backlog_bytes=21000,
            dropped=5,
        )
        mgr.ingest_tcp_sample(
            TCPInfoSample(
                src_ip="10.0.1.11",
                src_port=5050,
                dst_ip="10.0.2.21",
                dst_port=443,
                snd_cwnd=24,
                rtt_ms=12.0,
                bytes_acked=65536,
                total_retrans=1,
                timestamp=200.0,
            )
        )
        out = generate_metrics(self.ospf_proj, telemetry_manager=mgr)
        self.assertIn('netlab_queue_depth_packets{dst="s1",link="l1",qdisc="fifo",src="pc1"} 14', out)
        self.assertIn('netlab_queue_depth_bytes{dst="s1",link="l1",src="pc1"} 21000', out)
        self.assertIn('netlab_queue_drops_total{dst="s1",link="l1",src="pc1"} 5', out)
        self.assertIn('netlab_tcp_cwnd_packets{dst="10.0.2.21",src="10.0.1.11",stream="10.0.1.11:5050->10.0.2.21:443"} 24', out)


class TestAnsibleExporter(unittest.TestCase):
    """Tests for Ansible playbooks and roles bundle generator."""

    def setUp(self):
        with open("lab/examples/ospf_lab.json") as f:
            self.proj = json.load(f)

    def test_ansible_bundle_validity(self):
        bundle = generate_ansible_bundle(self.proj)
        self.assertIsInstance(bundle, bytes)
        self.assertGreater(len(bundle), 1000)

        with zipfile.ZipFile(io.BytesIO(bundle)) as z:
            names = z.namelist()
            # Verify core components
            self.assertIn("ansible.cfg", names)
            self.assertIn("inventory.ini", names)
            self.assertIn("site.yml", names)
            self.assertIn("group_vars/all.yml", names)
            self.assertIn("group_vars/routers.yml", names)
            self.assertIn("group_vars/switches.yml", names)
            self.assertIn("group_vars/hosts.yml", names)
            self.assertIn("roles/interfaces/tasks/main.yml", names)
            self.assertIn("roles/interfaces/templates/interfaces.j2", names)
            self.assertIn("roles/frr/tasks/main.yml", names)
            self.assertIn("roles/frr/templates/daemons.j2", names)
            self.assertIn("roles/frr/templates/frr.conf.j2", names)

            # Check inventory text
            inv = z.read("inventory.ini").decode()
            self.assertIn("[routers]", inv)
            self.assertIn("r1 ansible_host=10.0.1.1", inv)
            self.assertIn("[switches]", inv)
            self.assertIn("s1", inv)
            self.assertIn("[hosts]", inv)
            self.assertIn("pc1 ansible_host=10.0.1.10", inv)

            # Check host_vars YAML syntax
            if yaml is not None:
                r1_yaml = z.read("host_vars/r1.yml").decode()
                r1_data = yaml.safe_load(r1_yaml)
                self.assertEqual(r1_data["hostname"], "r1")
                self.assertEqual(r1_data["device_type"], "router")
                self.assertEqual(len(r1_data["interfaces"]), 2)
                self.assertIn("frr", r1_data)
                self.assertIn("ospfd", r1_data["frr"]["daemons"])

                # Check group_vars YAML syntax
                all_data = yaml.safe_load(z.read("group_vars/all.yml").decode())
                self.assertEqual(all_data["project_name"], "ospf_lab")
            else:
                self.assertIn(b"hostname: r1", z.read("host_vars/r1.yml"))
                self.assertIn(b"project_name: ospf_lab", z.read("group_vars/all.yml"))


class TestTerraformExporter(unittest.TestCase):
    """Tests for Terraform HCL topology generator."""

    def setUp(self):
        with open("lab/examples/ospf_lab.json") as f:
            self.proj = json.load(f)

    def test_terraform_hcl_structure(self):
        hcl = generate_terraform_hcl(self.proj)
        self.assertIsInstance(hcl, str)
        self.assertIn('terraform {', hcl)
        self.assertIn('required_providers {', hcl)
        self.assertIn('resource "netlab_device" "r1"', hcl)
        self.assertIn('resource "netlab_device" "pc1"', hcl)
        self.assertIn('resource "netlab_device" "s1"', hcl)
        self.assertIn('resource "netlab_link" "l1"', hcl)
        self.assertIn('bandwidth_mbps  = 100', hcl)
        self.assertIn('delay_ms        = 2.0', hcl)
        self.assertIn('output "topology_summary"', hcl)
        self.assertIn('output "device_endpoints"', hcl)

    def test_terraform_empty_project(self):
        p = empty_project("tf_empty")
        hcl = generate_terraform_hcl(p)
        self.assertIn('project_name  = "tf_empty"', hcl)
        self.assertIn('total_devices = 0', hcl)
        self.assertIn('total_links   = 0', hcl)


class TestPcapExporter(unittest.TestCase):
    """Tests for binary Libpcap packet generator."""

    def setUp(self):
        with open("lab/examples/ospf_lab.json") as f:
            self.proj = json.load(f)

    def test_create_pcap_empty(self):
        pcap = create_pcap_bytes([])
        self.assertEqual(len(pcap), 24)
        magic, maj, min_, tz, sig, snap, net = struct.unpack("!IHHiIII", pcap)
        self.assertEqual(magic, PCAP_MAGIC_MICROSECONDS)
        self.assertEqual(maj, 2)
        self.assertEqual(min_, 4)
        self.assertEqual(snap, 65535)
        self.assertEqual(net, 1)

    def test_synthesize_arp_and_ethernet_frames(self):
        arp = synthesize_arp_frame(
            src_mac="00:11:22:33:44:55",
            dst_mac="ff:ff:ff:ff:ff:ff",
            src_ip="192.168.1.10",
            dst_ip="192.168.1.1",
            opcode=1,
        )
        self.assertGreaterEqual(len(arp), 60)
        # Check EtherType 0x0806 at byte 12:14
        self.assertEqual(arp[12:14], b"\x08\x06")

        eth = synthesize_ethernet_frame(
            src_mac="00:11:22:33:44:55",
            dst_mac="00:aa:bb:cc:dd:ee",
            src_ip="10.0.0.1",
            dst_ip="10.0.0.2",
            proto=6,
            sport=5000,
            dport=80,
            payload=b"Hello NetLab",
        )
        self.assertGreaterEqual(len(eth), 60)
        # Check EtherType IPv4 0x0800
        self.assertEqual(eth[12:14], b"\x08\x00")

    def test_export_link_pcap_and_tcpdump_validation(self):
        pcap = export_link_pcap(self.proj, lid="l1")
        self.assertIsInstance(pcap, bytes)
        self.assertGreater(len(pcap), 24)
        self.assertEqual(pcap[:4], b"\xa1\xb2\xc3\xd4")

        # Validate with tcpdump if binary exists on host
        if os.path.exists("/usr/bin/tcpdump"):
            with tempfile.NamedTemporaryFile(suffix=".pcap", delete=False) as tmp:
                tmp_path = tmp.name
                tmp.write(pcap)

            try:
                res = subprocess.run(
                    ["/usr/bin/tcpdump", "-r", tmp_path, "-n", "-e"],
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(res.returncode, 0, f"tcpdump failed: {res.stderr}")
                self.assertIn("ARP", res.stdout)
                self.assertIn("ICMP", res.stdout)
                self.assertIn("HTTP", res.stdout)
            finally:
                if os.path.exists(tmp_path):
                    os.remove(tmp_path)


class TestApiServerNetops(unittest.TestCase):
    """Tests for API server endpoints exposing telemetry, automation, and PCAP."""

    @classmethod
    def setUpClass(cls):
        if TestClient is None or create_app is None:
            raise unittest.SkipTest("fastapi or testclient not available in current python environment")
        cls.app = create_app(driver_name="demo")
        cls.client = TestClient(cls.app)

    def test_metrics_endpoint(self):
        res = self.client.get("/metrics")
        self.assertEqual(res.status_code, 200)
        self.assertIn("text/plain", res.headers.get("content-type", ""))
        self.assertIn("netlab_device_up", res.text)

        res2 = self.client.get("/api/telemetry/metrics")
        self.assertEqual(res2.status_code, 200)

    def test_link_pcap_download_endpoint(self):
        # Start demo project
        with open("lab/examples/ospf_lab.json") as f:
            proj = json.load(f)
        self.client.post("/api/project/start", json=proj)

        res = self.client.get("/api/telemetry/pcap/link/l1")
        self.assertEqual(res.status_code, 200)
        self.assertEqual(res.content[:4], b"\xa1\xb2\xc3\xd4")

    def test_ansible_export_endpoint(self):
        res = self.client.get("/api/automation/ansible")
        self.assertEqual(res.status_code, 200)
        self.assertEqual(res.headers.get("content-type"), "application/zip")
        with zipfile.ZipFile(io.BytesIO(res.content)) as z:
            self.assertIn("inventory.ini", z.namelist())

    def test_terraform_export_endpoint(self):
        res = self.client.get("/api/projects/ospf_lab/export/terraform.tf")
        self.assertEqual(res.status_code, 200)
        self.assertIn("terraform {", res.text)
        self.assertIn('resource "netlab_device"', res.text)

        # Also test default fallback endpoint
        res2 = self.client.get("/api/automation/terraform")
        self.assertEqual(res2.status_code, 200)
        self.assertIn("terraform {", res2.text)


if __name__ == "__main__":
    unittest.main()
