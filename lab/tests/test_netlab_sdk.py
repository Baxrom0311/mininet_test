"""Comprehensive tests for NetLab Python SDK Client and pyATS Testbed Exporter."""

import json
import os
import tempfile
import pytest
from starlette.testclient import TestClient
import yaml

from lab.automation.api import automation_router
from lab.automation.pyats_exporter import export_pyats_testbed
from lab.model import empty_project
from lab.sdk.client import NetLabClient
from lab.server import create_app


# ═══════════════════════════════════════════════════════════════════
# Fixtures
# ═══════════════════════════════════════════════════════════════════

@pytest.fixture
def app():
    return create_app()


@pytest.fixture
def client(app):
    return NetLabClient(app=app)


@pytest.fixture
def sample_topology():
    return {
        "version": 1,
        "name": "enterprise_campus",
        "devices": {
            "r1": {
                "id": 1,
                "type": "router",
                "x": 200,
                "y": 150,
                "config": {
                    "daemons": ["ospfd"],
                    "interfaces": {
                        "r1-eth1": {"ip": "10.0.0.1/30"},
                        "r1-eth2": {"ip": "192.168.10.1/24"},
                    },
                },
            },
            "sw1": {
                "id": 2,
                "type": "switch",
                "x": 400,
                "y": 150,
                "config": {
                    "mode": "standalone",
                    "interfaces": {
                        "sw1-eth1": {},
                        "sw1-eth2": {},
                    },
                },
            },
            "h1": {
                "id": 3,
                "type": "host",
                "x": 600,
                "y": 150,
                "config": {
                    "gateway": "192.168.10.1",
                    "interfaces": {
                        "h1-eth1": {"ip": "192.168.10.10/24"},
                    },
                },
            },
        },
        "links": {
            "l1": {
                "a": {"dev": "r1", "port": 1},
                "b": {"dev": "sw1", "port": 1},
                "params": {"bw": 1000, "delay": "1ms", "loss": 0},
                "up": True,
            },
            "l2": {
                "a": {"dev": "sw1", "port": 2},
                "b": {"dev": "h1", "port": 1},
                "params": {"bw": 100, "delay": "2ms", "loss": 0},
                "up": True,
            },
        },
    }


# ═══════════════════════════════════════════════════════════════════
# 1. SDK Client Initialization & Lifecycle
# ═══════════════════════════════════════════════════════════════════

def test_client_init_defaults():
    c = NetLabClient()
    assert c.base_url == "http://127.0.0.1:8000"
    assert c.token is None
    assert c.current_project is None
    c.close()


def test_client_init_custom_params():
    c = NetLabClient(base_url="http://192.168.1.50:9000/", token="secret123", timeout=15.0)
    assert c.base_url == "http://192.168.1.50:9000"
    assert c.token == "secret123"
    assert c.timeout == 15.0
    c.close()


def test_client_context_manager(app):
    with NetLabClient(app=app) as c:
        info = c.get_info()
        assert info["driver"] == "demo"


# ═══════════════════════════════════════════════════════════════════
# 2. System Info & Network Status APIs
# ═══════════════════════════════════════════════════════════════════

def test_get_info(client):
    info = client.get_info()
    assert isinstance(info, dict)
    assert "driver" in info
    assert "device_types" in info
    assert "router" in info["device_types"]
    assert "status" in info


def test_get_status(client):
    status = client.get_status()
    assert isinstance(status, dict)
    assert "running" in status
    assert status["running"] is False


# ═══════════════════════════════════════════════════════════════════
# 3. Project Management APIs
# ═══════════════════════════════════════════════════════════════════

def test_load_project_dict(client, sample_topology):
    loaded = client.load_project(sample_topology)
    assert loaded["name"] == "enterprise_campus"
    assert client.current_project["name"] == "enterprise_campus"
    assert len(loaded["devices"]) == 3


def test_load_project_json_string(client, sample_topology):
    raw_str = json.dumps(sample_topology)
    loaded = client.load_project(raw_str)
    assert loaded["name"] == "enterprise_campus"
    assert "r1" in loaded["devices"]


def test_load_project_from_file(client, sample_topology):
    with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as tf:
        json.dump(sample_topology, tf)
        tmp_path = tf.name

    try:
        loaded = client.load_project(tmp_path)
        assert loaded["name"] == "enterprise_campus"
        assert "sw1" in loaded["devices"]
    finally:
        if os.path.exists(tmp_path):
            os.remove(tmp_path)


def test_load_and_get_example_project(client):
    proj = client.load_project("ospf_lab")
    assert proj["name"] == "ospf_lab"
    assert "r1" in proj["devices"]

    retrieved = client.get_project("ospf_lab")
    assert retrieved["name"] == "ospf_lab"


def test_save_and_retrieve_project(client, sample_topology):
    unique_name = "test_sdk_save_proj"
    try:
        res = client.save_project(name=unique_name, project_data=sample_topology)
        assert res.get("ok") is True

        fetched = client.get_project(unique_name)
        assert fetched["name"] == unique_name
        assert "r1" in fetched["devices"]
    finally:
        # Clean up saved file
        test_file = os.path.join(os.path.dirname(os.path.dirname(__file__)), "projects", f"{unique_name}.json")
        if os.path.exists(test_file):
            os.remove(test_file)


# ═══════════════════════════════════════════════════════════════════
# 4. Network Emulation Lifecycle (start/stop)
# ═══════════════════════════════════════════════════════════════════

def test_start_and_stop_network(client, sample_topology):
    client.load_project(sample_topology)
    start_res = client.start_network()
    assert start_res["running"] is True
    assert start_res["project"] == "enterprise_campus"

    status = client.get_status()
    assert status["running"] is True

    # Active project retrieval
    active_proj = client.get_project()
    assert active_proj["name"] == "enterprise_campus"

    stop_res = client.stop_network()
    assert stop_res["running"] is False

    status_stopped = client.get_status()
    assert status_stopped["running"] is False


# ═══════════════════════════════════════════════════════════════════
# 5. Cisco IOS CLI Execution API
# ═══════════════════════════════════════════════════════════════════

def test_exec_cli_single_command(client):
    res = client.exec_cli("R1", "show version")
    assert res["device"] == "R1"
    assert "Cisco IOS Software" in res["output"]
    assert res["prompt"] == "R1>"


def test_exec_cli_command_list(client):
    cmds = [
        "enable",
        "configure terminal",
        "hostname Gateway-Router",
        "interface GigabitEthernet0/0",
        "ip address 172.16.0.1 255.255.255.0",
        "no shutdown",
        "exit",
        "exit",
    ]
    res = client.exec_cli("Gateway-Router", cmds)
    assert res["prompt"] == "Gateway-Router#"
    assert len(res["results"]) == len(cmds)


def test_exec_cli_multiline_string(client):
    from lab.cli.api import cli_manager
    cli_manager.reset("R-Multi-Test")
    script = """enable
show ip route
show running-config"""
    res = client.exec_cli("R-Multi-Test", script)
    assert res["prompt"] == "R-Multi-Test#"
    assert len(res["results"]) == 3


# ═══════════════════════════════════════════════════════════════════
# 6. Telemetry & PCAP Capture APIs
# ═══════════════════════════════════════════════════════════════════

def test_telemetry_streams_and_download_pcap(client):
    streams = client.get_telemetry_streams()
    assert isinstance(streams, dict)
    assert "streams" in streams

    with tempfile.NamedTemporaryFile(suffix=".pcap", delete=False) as tf:
        pcap_path = tf.name

    try:
        downloaded = client.download_pcap(pcap_path)
        assert downloaded == pcap_path
        assert os.path.isfile(pcap_path)
        assert os.path.getsize(pcap_path) >= 24

        with open(pcap_path, "rb") as f:
            magic = f.read(4)
            # Standard libpcap magic number: 0xa1b2c3d4 or 0xd4c3b2a1
            assert magic in (b"\xa1\xb2\xc3\xd4", b"\xd4\xc3\xb2\xa1")
    finally:
        if os.path.exists(pcap_path):
            os.remove(pcap_path)


# ═══════════════════════════════════════════════════════════════════
# 7. Digital Twin What-If Analysis API
# ═══════════════════════════════════════════════════════════════════

def test_run_what_if_surge(client, sample_topology):
    client.load_project(sample_topology)
    client.start_network()
    try:
        surge = client.run_what_if_surge(multiplier=2.5)
        assert isinstance(surge, dict)
        assert "risk_level" in surge
        assert "traffic_multiplier" in surge
        assert surge["traffic_multiplier"] == 2.5
        assert "recommendations" in surge
    finally:
        client.stop_network()


# ═══════════════════════════════════════════════════════════════════
# 8. Education & Lab Grading API
# ═══════════════════════════════════════════════════════════════════

def test_grade_lab(client):
    report = client.grade_lab("lab-01-basic-ip")
    assert isinstance(report, dict)
    assert report["lab_id"] in ("lab-01-basic-ip", "lab1")
    assert "total_score" in report
    assert "checklist" in report or "check_results" in report
    assert "passed" in report or "is_passed" in report


# ═══════════════════════════════════════════════════════════════════
# 9. Topology Converters APIs (Cisco PKT / CML YAML)
# ═══════════════════════════════════════════════════════════════════

def test_import_cisco_pkt(client):
    cisco_xml = """<?xml version='1.0' encoding='utf-8'?>
<PACKETTRACER5_APPLICATION_TYPE>
  <NETWORK>
    <DEVICES>
      <DEVICE name='Branch-Router' model='2911' type='router'>
        <PORTS>
          <PORT name='GigabitEthernet0/0' ip='192.168.100.1' subnet='255.255.255.0'/>
        </PORTS>
      </DEVICE>
    </DEVICES>
  </NETWORK>
</PACKETTRACER5_APPLICATION_TYPE>"""

    proj = client.import_cisco_pkt(cisco_xml)
    assert isinstance(proj, dict)
    assert "branchro" in proj["devices"]
    assert client.current_project == proj


def test_import_cml_yaml(client):
    cml_yaml = """
title: Data Center Spine Leaf
nodes:
  - id: spine1
    label: Spine-01
    node_definition: iosv
    interfaces:
      - id: i1
        label: GigabitEthernet0/0
"""
    proj = client.import_cml_yaml(cml_yaml)
    assert isinstance(proj, dict)
    assert "spine01" in proj["devices"]
    assert client.current_project == proj


# ═══════════════════════════════════════════════════════════════════
# 10. Cisco pyATS / Genie Testbed Exporter
# ═══════════════════════════════════════════════════════════════════

def test_export_pyats_testbed_schema(sample_topology):
    tb_yaml = export_pyats_testbed(sample_topology, server_url="http://192.168.1.100:8000")
    assert isinstance(tb_yaml, str)
    assert tb_yaml.startswith("# =============================================================================")

    parsed = yaml.safe_load(tb_yaml)
    assert "testbed" in parsed
    assert "devices" in parsed
    assert "topology" in parsed

    # Testbed section
    assert parsed["testbed"]["name"] == "enterprise_campus"
    assert parsed["testbed"]["servers"]["netlab"]["address"] == "192.168.1.100"
    assert parsed["testbed"]["servers"]["netlab"]["port"] == 8000
    assert parsed["testbed"]["credentials"]["default"]["username"] == "cisco"

    # Devices section
    devices = parsed["devices"]
    assert "r1" in devices
    assert "sw1" in devices
    assert "h1" in devices

    # Router R1 checks
    r1 = devices["r1"]
    assert r1["type"] == "router"
    assert r1["os"] == "ios"
    assert r1["platform"] == "ios"
    assert r1["connections"]["cli"]["protocol"] == "http"
    assert r1["connections"]["cli"]["arguments"]["endpoint"] == "/api/device/r1/cli/exec"
    assert "r1-eth1" in r1["interfaces"]
    assert r1["interfaces"]["r1-eth1"]["ipv4"] == "10.0.0.1/30"

    # Switch SW1 checks
    sw1 = devices["sw1"]
    assert sw1["type"] == "switch"
    assert sw1["os"] == "ios"

    # Host H1 checks
    h1 = devices["h1"]
    assert h1["type"] == "host"
    assert h1["os"] == "linux"
    assert h1["custom"]["gateway"] == "192.168.10.1"

    # Topology section
    topology = parsed["topology"]
    assert "l1" in topology
    assert "l2" in topology
    assert len(topology["l1"]["interfaces"]) == 2
    assert "r1" in topology["l1"]["interfaces"][0]
    assert "sw1" in topology["l1"]["interfaces"][1]


def test_client_export_pyats_testbed(client, sample_topology):
    client.load_project(sample_topology)
    tb_str = client.export_pyats_testbed()
    assert isinstance(tb_str, str)
    parsed = yaml.safe_load(tb_str)
    assert parsed["testbed"]["name"] == "enterprise_campus"
    assert "r1" in parsed["devices"]


# ═══════════════════════════════════════════════════════════════════
# 11. REST API Endpoints for pyATS Automation
# ═══════════════════════════════════════════════════════════════════

def test_api_pyats_testbed_endpoint_get(app):
    tclient = TestClient(app)
    resp = tclient.get("/api/automation/pyats/testbed?name=ospf_lab")
    assert resp.status_code == 200
    assert "text/yaml" in resp.headers["content-type"] or "application/x-yaml" in resp.headers["content-type"]

    parsed = yaml.safe_load(resp.text)
    assert parsed["testbed"]["name"] == "ospf_lab"
    assert "r1" in parsed["devices"]
    assert "r2" in parsed["devices"]


def test_api_pyats_testbed_endpoint_json_format(app):
    tclient = TestClient(app)
    resp = tclient.get("/api/automation/pyats/testbed?name=ospf_lab&format=json")
    assert resp.status_code == 200
    data = resp.json()
    assert "testbed" in data
    assert data["testbed"]["name"] == "ospf_lab"


def test_api_pyats_testbed_endpoint_post(app, sample_topology):
    tclient = TestClient(app)
    resp = tclient.post("/api/automation/pyats/testbed", json=sample_topology)
    assert resp.status_code == 200
    parsed = yaml.safe_load(resp.text)
    assert parsed["testbed"]["name"] == "enterprise_campus"
    assert "sw1" in parsed["devices"]


def test_api_pyats_export_named_alias(app):
    tclient = TestClient(app)
    resp = tclient.get("/api/projects/ospf_lab/export/pyats.yaml")
    assert resp.status_code == 200
    parsed = yaml.safe_load(resp.text)
    assert parsed["testbed"]["name"] == "ospf_lab"


# ═══════════════════════════════════════════════════════════════════
# 12. Security Token Protection & Authenticated Client
# ═══════════════════════════════════════════════════════════════════

def test_client_with_auth_token():
    secure_app = create_app(token="super_secret_token_123")

    # 1. Client without token fails on secure server
    unauth_client = NetLabClient(app=secure_app)
    with pytest.raises(Exception):
        unauth_client.get_info()

    # 2. Client with correct token succeeds
    auth_client = NetLabClient(app=secure_app, token="super_secret_token_123")
    info = auth_client.get_info()
    assert info["driver"] == "demo"

    # CLI exec succeeds with auth token
    cli_res = auth_client.exec_cli("R-Auth-Test", "show version")
    assert cli_res["prompt"] == "R-Auth-Test>"
