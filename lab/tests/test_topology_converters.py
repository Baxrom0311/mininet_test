"""Comprehensive tests for Cisco Packet Tracer, CML, and GNS3 topology converters."""

import gzip
import io
import json
import zipfile
import zlib
import pytest
from starlette.testclient import TestClient
import yaml

from lab.converters.api import converters_router
from lab.converters.cisco_pkt import export_cisco_pkt, parse_cisco_pkt
from lab.converters.gns3_cml import export_cml_yaml, parse_cml_yaml
from lab.converters.utils import (
    classify_device_type,
    format_ip_cidr,
    generate_cisco_ios_config,
    get_or_allocate_port,
    mask_to_cidr,
    parse_cisco_ios_config,
    sanitize_device_name,
    wildcard_to_cidr,
)
from lab.model import validate_project
from lab.server import create_app


SAMPLE_CISCO_PKT_XML = """<?xml version="1.0" encoding="utf-8"?>
<PACKETTRACER5_SAVED_NETWORK version="1.0">
  <NETWORK>
    <NAME>CCNA_Campus_Core</NAME>
    <DEVICES>
      <DEVICE>
        <NAME>Router0</NAME>
        <TYPE>router</TYPE>
        <MODEL>2911</MODEL>
        <X>150</X>
        <Y>120</Y>
        <INTERFACES>
          <INTERFACE>
            <NAME>GigabitEthernet0/0</NAME>
            <IP>192.168.1.1</IP>
            <SUBNET_MASK>255.255.255.0</SUBNET_MASK>
            <MAC>00:01:42:aa:bb:01</MAC>
            <STATUS>up</STATUS>
          </INTERFACE>
          <INTERFACE>
            <NAME>GigabitEthernet0/1</NAME>
            <IP>10.0.0.1</IP>
            <SUBNET_MASK>255.255.255.252</SUBNET_MASK>
            <STATUS>up</STATUS>
          </INTERFACE>
        </INTERFACES>
        <OSPF>
          <PROCESS_ID>1</PROCESS_ID>
          <ROUTER_ID>1.1.1.1</ROUTER_ID>
          <NETWORKS>
            <NETWORK>
              <PREFIX>192.168.1.0</PREFIX>
              <WILDCARD>0.0.0.255</WILDCARD>
              <AREA>0</AREA>
            </NETWORK>
            <NETWORK>
              <PREFIX>10.0.0.0</PREFIX>
              <WILDCARD>0.0.0.3</WILDCARD>
              <AREA>0</AREA>
            </NETWORK>
          </NETWORKS>
        </OSPF>
      </DEVICE>
      <DEVICE>
        <NAME>Switch0</NAME>
        <TYPE>switch</TYPE>
        <MODEL>2960-24TT</MODEL>
        <X>350</X>
        <Y>120</Y>
        <INTERFACES>
          <INTERFACE>
            <NAME>FastEthernet0/1</NAME>
            <MODE>access</MODE>
            <VLAN>10</VLAN>
            <STATUS>up</STATUS>
          </INTERFACE>
          <INTERFACE>
            <NAME>FastEthernet0/24</NAME>
            <MODE>trunk</MODE>
            <ALLOWED>10,20,30</ALLOWED>
            <NATIVE>1</NATIVE>
            <STATUS>up</STATUS>
          </INTERFACE>
        </INTERFACES>
      </DEVICE>
      <DEVICE>
        <NAME>PC0</NAME>
        <TYPE>host</TYPE>
        <MODEL>PC-PT</MODEL>
        <X>550</X>
        <Y>120</Y>
        <GATEWAY>192.168.1.1</GATEWAY>
        <INTERFACES>
          <INTERFACE>
            <NAME>FastEthernet0</NAME>
            <IP>192.168.1.10</IP>
            <SUBNET_MASK>255.255.255.0</SUBNET_MASK>
            <MAC>00:01:42:cc:dd:01</MAC>
            <STATUS>up</STATUS>
          </INTERFACE>
        </INTERFACES>
      </DEVICE>
    </DEVICES>
    <LINKS>
      <LINK id="link_r0_sw0">
        <DEVICE_A>Router0</DEVICE_A>
        <PORT_A>GigabitEthernet0/0</PORT_A>
        <DEVICE_B>Switch0</DEVICE_B>
        <PORT_B>FastEthernet0/24</PORT_B>
        <BANDWIDTH>1000</BANDWIDTH>
        <DELAY>1ms</DELAY>
      </LINK>
      <LINK id="link_sw0_pc0">
        <DEVICE_A>Switch0</DEVICE_A>
        <PORT_A>FastEthernet0/1</PORT_A>
        <DEVICE_B>PC0</DEVICE_B>
        <PORT_B>FastEthernet0</PORT_B>
        <BANDWIDTH>100</BANDWIDTH>
        <DELAY>1ms</DELAY>
      </LINK>
    </LINKS>
  </NETWORK>
</PACKETTRACER5_SAVED_NETWORK>
"""

SAMPLE_CML_YAML = """
lab:
  title: CCNA_Enterprise_CML
  description: CML topology with Core Router and Edge Switch
  version: 0.0.1

nodes:
  - id: n0
    label: r1
    node_definition: csr1000v
    x: 100
    y: 200
    interfaces:
      - id: i0
        label: GigabitEthernet1
        slot: 0
      - id: i1
        label: GigabitEthernet2
        slot: 1
    configuration: |
      hostname r1
      !
      interface GigabitEthernet1
       ip address 192.168.10.1 255.255.255.0
       no shutdown
      !
      interface GigabitEthernet2
       ip address 10.1.1.1 255.255.255.252
       no shutdown
      !
      router ospf 1
       router-id 1.1.1.1
       network 192.168.10.0 0.0.0.255 area 0
       network 10.1.1.0 0.0.0.3 area 0
      !
  - id: n1
    label: sw1
    node_definition: iosv-l2
    x: 300
    y: 200
    interfaces:
      - id: i0
        label: GigabitEthernet0/1
        slot: 0
      - id: i1
        label: GigabitEthernet0/2
        slot: 1
    configuration: |
      hostname sw1
      !
      interface GigabitEthernet0/1
       switchport mode trunk
       switchport trunk allowed vlan 10,20
       switchport trunk native vlan 1
      !
      interface GigabitEthernet0/2
       switchport mode access
       switchport access vlan 10
      !
  - id: n2
    label: host1
    node_definition: desktop
    x: 500
    y: 200
    gateway: 192.168.10.1
    interfaces:
      - id: i0
        label: eth0
        ip: 192.168.10.50/24

links:
  - id: l0
    n1: n0
    i1: i0
    n2: n1
    i2: i0
  - id: l1
    n1: n1
    i1: i1
    n2: n2
    i2: i0
"""


def test_utils_helpers():
    """Verify conversion helper functions."""
    names = set()
    n1 = sanitize_device_name("Router-0", names, "router")
    assert n1.startswith("router0") or n1.startswith("r")
    assert len(n1) <= 8

    # Collision resolution
    n2 = sanitize_device_name("Router-0", names, "router")
    assert n2 != n1
    assert len(n2) <= 8

    assert classify_device_type("2911", "", "") == "router"
    assert classify_device_type("switch", "2960", "") == "switch"
    assert classify_device_type("desktop", "", "PC1") == "host"
    assert classify_device_type("server", "", "srv1") == "server"

    assert mask_to_cidr("255.255.255.0") == 24
    assert mask_to_cidr("255.255.255.252") == 30
    assert wildcard_to_cidr("0.0.0.255") == 24
    assert wildcard_to_cidr("0.0.0.3") == 30

    assert format_ip_cidr("192.168.1.1", "255.255.255.0") == "192.168.1.1/24"
    assert format_ip_cidr("10.0.0.1/30") == "10.0.0.1/30"
    assert format_ip_cidr("dhcp") == "dhcp"

    dev_ports = {}
    p1 = get_or_allocate_port(dev_ports, "GigabitEthernet0/0")
    p2 = get_or_allocate_port(dev_ports, "GigabitEthernet0/1")
    assert p1 >= 1
    assert p2 >= 1
    assert p1 != p2


def test_parse_cisco_pkt_xml():
    """Test parsing Cisco Packet Tracer XML topology."""
    project = parse_cisco_pkt(SAMPLE_CISCO_PKT_XML)

    assert project["version"] == 1
    assert "devices" in project
    assert len(project["devices"]) == 3
    assert len(project["links"]) == 2

    # Check devices
    dev_names = list(project["devices"].keys())
    assert any("router" in name or name.startswith("r") for name in dev_names)
    assert any("switch" in name or name.startswith("s") for name in dev_names)
    assert any("pc" in name for name in dev_names)

    # Check router
    router_dev = next(d for name, d in project["devices"].items() if d["type"] == "router")
    assert router_dev["type"] == "router"
    cfg = router_dev["config"]
    assert "interfaces" in cfg
    assert any("192.168.1.1/24" in ic.get("ip", "") for ic in cfg["interfaces"].values())
    assert any("10.0.0.1/30" in ic.get("ip", "") for ic in cfg["interfaces"].values())
    assert "ospfd" in cfg.get("daemons", [])
    assert "router ospf" in cfg.get("startup", "")

    # Check switch
    switch_dev = next(d for name, d in project["devices"].items() if d["type"] == "switch")
    s_cfg = switch_dev["config"]
    assert "ports" in s_cfg
    ports = s_cfg["ports"]
    # Check access and trunk ports exist
    modes = [p.get("mode") for p in ports.values()]
    assert "access" in modes
    assert "trunk" in modes

    # Check host
    host_dev = next(d for name, d in project["devices"].items() if d["type"] == "host")
    assert host_dev["config"].get("gateway") == "192.168.1.1"

    # Schema validation against NetLab model
    errors = validate_project(project)
    assert errors == [], f"Validation errors: {errors}"


def test_parse_cisco_pkt_json():
    """Test parsing Cisco Packet Tracer JSON topology."""
    pkt_json = {
        "name": "JSON_Campus_Lab",
        "devices": [
            {
                "name": "CoreRouter",
                "type": "router",
                "model": "2911",
                "interfaces": [
                    {"name": "GigabitEthernet0/0", "ip": "172.16.1.1", "mask": "255.255.255.0"},
                    {"name": "GigabitEthernet0/1", "ip": "10.10.10.1", "mask": "255.255.255.252"},
                ],
                "ospf": {
                    "router_id": "1.1.1.1",
                    "networks": [
                        {"network": "172.16.1.0", "wildcard": "0.0.0.255", "area": 0},
                    ],
                },
            },
            {
                "name": "AccessSwitch",
                "type": "switch",
                "model": "2960",
                "interfaces": [
                    {"name": "FastEthernet0/1", "mode": "access", "vlan": 20},
                    {"name": "GigabitEthernet0/1", "mode": "trunk", "allowed": [20, 30], "native": 1},
                ],
            },
            {
                "name": "Workstation1",
                "type": "host",
                "gateway": "172.16.1.1",
                "interfaces": [
                    {"name": "FastEthernet0", "ip": "172.16.1.50/24"},
                ],
            },
        ],
        "links": [
            {
                "from_device": "CoreRouter",
                "from_port": "GigabitEthernet0/0",
                "to_device": "AccessSwitch",
                "to_port": "GigabitEthernet0/1",
            },
            {
                "from_device": "AccessSwitch",
                "from_port": "FastEthernet0/1",
                "to_device": "Workstation1",
                "to_port": "FastEthernet0",
            },
        ],
    }

    project = parse_cisco_pkt(pkt_json)
    assert project["version"] == 1
    assert len(project["devices"]) == 3
    assert len(project["links"]) == 2

    errors = validate_project(project)
    assert errors == [], f"Validation errors: {errors}"


def test_parse_cisco_pkt_compressed_bytes():
    """Test parsing gzip, zlib, and zip compressed Packet Tracer data."""
    # 1. Gzip bytes
    gz_bytes = gzip.compress(SAMPLE_CISCO_PKT_XML.encode("utf-8"))
    p_gz = parse_cisco_pkt(gz_bytes)
    assert len(p_gz["devices"]) == 3

    # 2. Zlib bytes
    zl_bytes = zlib.compress(SAMPLE_CISCO_PKT_XML.encode("utf-8"))
    p_zl = parse_cisco_pkt(zl_bytes)
    assert len(p_zl["devices"]) == 3

    # 3. Zip container
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        z.writestr("network.xml", SAMPLE_CISCO_PKT_XML)
    p_zip = parse_cisco_pkt(buf.getvalue())
    assert len(p_zip["devices"]) == 3


def test_export_cisco_pkt():
    """Test exporting NetLab topology to Cisco Packet Tracer XML."""
    orig_proj = parse_cisco_pkt(SAMPLE_CISCO_PKT_XML)
    xml_out = export_cisco_pkt(orig_proj)

    assert "PACKETTRACER5_SAVED_NETWORK" in xml_out
    assert "<DEVICE>" in xml_out
    assert "<INTERFACES>" in xml_out
    assert "<LINK" in xml_out

    # Round-trip parse
    reparsed = parse_cisco_pkt(xml_out)
    assert len(reparsed["devices"]) == len(orig_proj["devices"])
    assert len(reparsed["links"]) == len(orig_proj["links"])

    errors = validate_project(reparsed)
    assert errors == [], f"Round-trip validation errors: {errors}"


def test_parse_cml_yaml():
    """Test parsing Cisco Modeling Labs (CML 2.x) topology YAML."""
    project = parse_cml_yaml(SAMPLE_CML_YAML)

    assert project["version"] == 1
    assert len(project["devices"]) == 3
    assert len(project["links"]) == 2

    # Verify router parsed from Cisco IOS configuration
    router_dev = project["devices"].get("r1")
    assert router_dev is not None
    assert router_dev["type"] == "router"
    r_cfg = router_dev["config"]
    assert any("192.168.10.1/24" in ic.get("ip", "") for ic in r_cfg["interfaces"].values())
    assert any("10.1.1.1/30" in ic.get("ip", "") for ic in r_cfg["interfaces"].values())
    assert "ospfd" in r_cfg.get("daemons", [])
    assert "router ospf" in r_cfg.get("startup", "")

    # Verify switch
    sw_dev = project["devices"].get("sw1")
    assert sw_dev is not None
    assert sw_dev["type"] == "switch"
    sw_ports = sw_dev["config"].get("ports", {})
    assert len(sw_ports) >= 2
    sw_modes = [p.get("mode") for p in sw_ports.values()]
    assert "trunk" in sw_modes
    assert "access" in sw_modes

    # Verify host
    host_dev = project["devices"].get("host1")
    assert host_dev is not None
    assert host_dev["type"] == "host"
    assert host_dev["config"].get("gateway") == "192.168.10.1"

    errors = validate_project(project)
    assert errors == [], f"Validation errors: {errors}"


def test_export_cml_yaml():
    """Test exporting NetLab topology to CML YAML and verify round-trip."""
    orig_proj = parse_cml_yaml(SAMPLE_CML_YAML)
    yaml_out = export_cml_yaml(orig_proj)

    data = yaml.safe_load(yaml_out)
    assert "lab" in data
    assert "nodes" in data
    assert "links" in data
    assert len(data["nodes"]) == 3
    assert len(data["links"]) == 2

    # Round trip test
    reparsed = parse_cml_yaml(yaml_out)
    assert len(reparsed["devices"]) == len(orig_proj["devices"])
    assert len(reparsed["links"]) == len(orig_proj["links"])

    errors = validate_project(reparsed)
    assert errors == [], f"Validation errors: {errors}"


def test_converters_api_endpoints():
    """Test FastAPI converter endpoints."""
    app = create_app()
    client = TestClient(app)

    # 1. POST /api/convert/import/cisco (XML)
    res_cisco = client.post(
        "/api/convert/import/cisco",
        content=SAMPLE_CISCO_PKT_XML,
        headers={"Content-Type": "application/xml"},
    )
    assert res_cisco.status_code == 200
    cisco_proj = res_cisco.json()
    assert cisco_proj["version"] == 1
    assert len(cisco_proj["devices"]) == 3

    # 2. POST /api/convert/import/cisco (JSON payload)
    res_cisco_json = client.post(
        "/api/convert/import/cisco",
        json={"content": SAMPLE_CISCO_PKT_XML},
    )
    assert res_cisco_json.status_code == 200
    assert len(res_cisco_json.json()["devices"]) == 3

    # 3. POST /api/convert/import/cml (YAML)
    res_cml = client.post(
        "/api/convert/import/cml",
        content=SAMPLE_CML_YAML,
        headers={"Content-Type": "application/x-yaml"},
    )
    assert res_cml.status_code == 200
    cml_proj = res_cml.json()
    assert cml_proj["version"] == 1
    assert len(cml_proj["devices"]) == 3

    # 4. POST /api/convert/export/cml
    res_export_cml = client.post(
        "/api/convert/export/cml",
        json=cml_proj,
    )
    assert res_export_cml.status_code == 200
    assert "application/x-yaml" in res_export_cml.headers["content-type"]
    assert "attachment" in res_export_cml.headers["content-disposition"]
    yaml_text = res_export_cml.text
    assert "nodes:" in yaml_text
    assert "links:" in yaml_text

    # 5. POST /api/convert/export/cisco
    res_export_cisco = client.post(
        "/api/convert/export/cisco",
        json=cisco_proj,
    )
    assert res_export_cisco.status_code == 200
    assert "application/xml" in res_export_cisco.headers["content-type"]
    assert "PACKETTRACER5_SAVED_NETWORK" in res_export_cisco.text

    # 6. Error handling
    res_err1 = client.post("/api/convert/import/cisco", content=b"")
    assert res_err1.status_code == 400

    res_err2 = client.post("/api/convert/import/cml", content=b"")
    assert res_err2.status_code == 400

    res_err3 = client.post("/api/convert/export/cml", json={"invalid": True})
    assert res_err3.status_code == 400

    # 7. Multipart file upload
    res_up_cisco = client.post(
        "/api/convert/import/cisco",
        files={"file": ("topology.pkt", SAMPLE_CISCO_PKT_XML.encode("utf-8"), "application/xml")},
    )
    assert res_up_cisco.status_code == 200
    assert len(res_up_cisco.json()["devices"]) == 3

    res_up_cml = client.post(
        "/api/convert/import/cml",
        files={"file": ("topology.yaml", SAMPLE_CML_YAML.encode("utf-8"), "application/x-yaml")},
    )
    assert res_up_cml.status_code == 200
    assert len(res_up_cml.json()["devices"]) == 3


def test_gns3_yaml_topology_parsing():
    """Test parsing GNS3-style topology with endpoints array."""
    gns3_yaml = """
topology:
  nodes:
    - name: R1
      node_type: dynamips
      interfaces:
        - name: FastEthernet0/0
          ip: 10.0.0.1/30
    - name: R2
      node_type: dynamips
      interfaces:
        - name: FastEthernet0/0
          ip: 10.0.0.2/30
  links:
    - - ["R1", "FastEthernet0/0"]
      - ["R2", "FastEthernet0/0"]
"""
    proj = parse_cml_yaml(gns3_yaml)
    assert proj["version"] == 1
    assert len(proj["devices"]) == 2
    assert len(proj["links"]) == 1

    r1 = proj["devices"].get("r1")
    r2 = proj["devices"].get("r2")
    assert r1 is not None and r2 is not None
    assert any("10.0.0.1/30" in ic.get("ip", "") for ic in r1["config"]["interfaces"].values())
    assert any("10.0.0.2/30" in ic.get("ip", "") for ic in r2["config"]["interfaces"].values())

    errs = validate_project(proj)
    assert errs == [], f"Validation errors: {errs}"


def test_complex_enterprise_topology_roundtrip():
    """Test multi-device enterprise topology (2 Routers, 2 Switches, 2 PCs) with OSPF and VLANs."""
    cml_text = """
lab:
  title: Enterprise_MultiTier
  version: 0.0.1
nodes:
  - id: n_r1
    label: r1
    node_definition: csr1000v
    configuration: |
      hostname r1
      !
      interface GigabitEthernet1
       ip address 10.0.0.1 255.255.255.252
       no shutdown
      !
      interface GigabitEthernet2
       ip address 192.168.1.1 255.255.255.0
       no shutdown
      !
      router ospf 1
       router-id 1.1.1.1
       network 10.0.0.0 0.0.0.3 area 0
       network 192.168.1.0 0.0.0.255 area 0
      !
  - id: n_r2
    label: r2
    node_definition: csr1000v
    configuration: |
      hostname r2
      !
      interface GigabitEthernet1
       ip address 10.0.0.2 255.255.255.252
       no shutdown
      !
      interface GigabitEthernet2
       ip address 192.168.2.1 255.255.255.0
       no shutdown
      !
      router ospf 1
       router-id 2.2.2.2
       network 10.0.0.0 0.0.0.3 area 0
       network 192.168.2.0 0.0.0.255 area 0
      !
  - id: n_sw1
    label: sw1
    node_definition: iosv-l2
    configuration: |
      hostname sw1
      !
      interface GigabitEthernet0/1
       switchport mode trunk
       switchport trunk allowed vlan 10,20
       switchport trunk native vlan 1
      !
      interface GigabitEthernet0/2
       switchport mode access
       switchport access vlan 10
      !
  - id: n_sw2
    label: sw2
    node_definition: iosv-l2
    configuration: |
      hostname sw2
      !
      interface GigabitEthernet0/1
       switchport mode trunk
       switchport trunk allowed vlan 10,20
       switchport trunk native vlan 1
      !
      interface GigabitEthernet0/2
       switchport mode access
       switchport access vlan 20
      !
  - id: n_pc1
    label: pc1
    node_definition: desktop
    gateway: 192.168.1.1
    interfaces:
      - id: i0
        label: eth0
        ip: 192.168.1.100/24
  - id: n_pc2
    label: pc2
    node_definition: desktop
    gateway: 192.168.2.1
    interfaces:
      - id: i0
        label: eth0
        ip: 192.168.2.100/24

links:
  - id: l_wan
    n1: n_r1
    i1: GigabitEthernet1
    n2: n_r2
    i2: GigabitEthernet1
  - id: l_r1_sw1
    n1: n_r1
    i1: GigabitEthernet2
    n2: n_sw1
    i2: GigabitEthernet0/1
  - id: l_sw1_pc1
    n1: n_sw1
    i1: GigabitEthernet0/2
    n2: n_pc1
    i2: eth0
  - id: l_r2_sw2
    n1: n_r2
    i1: GigabitEthernet2
    n2: n_sw2
    i2: GigabitEthernet0/1
  - id: l_sw2_pc2
    n1: n_sw2
    i1: GigabitEthernet0/2
    n2: n_pc2
    i2: eth0
"""
    proj = parse_cml_yaml(cml_text)
    assert len(proj["devices"]) == 6
    assert len(proj["links"]) == 5

    errs = validate_project(proj)
    assert errs == [], f"Validation errors on complex topology: {errs}"

    # Export to CML and roundtrip
    cml_out = export_cml_yaml(proj)
    proj_reparsed = parse_cml_yaml(cml_out)
    assert len(proj_reparsed["devices"]) == 6
    assert len(proj_reparsed["links"]) == 5
    assert validate_project(proj_reparsed) == []

    # Export to Cisco PKT and roundtrip
    pkt_out = export_cisco_pkt(proj)
    proj_pkt_reparsed = parse_cisco_pkt(pkt_out)
    assert len(proj_pkt_reparsed["devices"]) == 6
    assert len(proj_pkt_reparsed["links"]) == 5
    assert validate_project(proj_pkt_reparsed) == []

