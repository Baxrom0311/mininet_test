"""Tests for advanced NetAcad labs (BGP, SD-WAN, P4) and enhanced DPI dissector."""

import struct
import pytest
from lab.education.grader import NetAcadGrader
from lab.education.lab_templates import list_available_labs, get_lab_template
from lab.telemetry.dpi_dissector import DPIDissector


def test_available_labs_catalog():
    labs = list_available_labs()
    lab_ids = [l["lab_id"] for l in labs]
    assert "lab1" in lab_ids
    assert "lab2" in lab_ids
    assert "lab3" in lab_ids
    assert "lab4" in lab_ids
    assert "lab5" in lab_ids
    assert "lab6" in lab_ids
    assert "lab7" in lab_ids


def test_lab5_bgp_grader():
    grader = NetAcadGrader()
    # Topology with BGP configured
    topo = {
        "devices": {
            "r1": {
                "type": "router",
                "config": {
                    "bgp_asn": 65001,
                    "bgp_neighbors": ["10.0.0.2"],
                    "bgp_networks": ["192.168.1.0/24"],
                    "route_maps": "route-map PRIMARY permit 10 set local-preference 200",
                },
            },
            "r2": {
                "type": "router",
                "config": {
                    "bgp_asn": 65002,
                    "bgp_neighbors": ["10.0.0.1"],
                    "bgp_networks": ["192.168.2.0/24"],
                    "route_maps": "route-map BACKUP permit 10 set as-path prepend 65002 65002",
                },
            },
        }
    }
    report = grader.grade("lab5", topology=topo)
    assert report.lab_id == "lab5"
    assert report.total_score == 100.0
    assert report.passed is True
    assert report.grade_letter == "A"


def test_lab6_sdwan_grader():
    grader = NetAcadGrader()
    topo = {
        "devices": {
            "edge1": {
                "type": "router",
                "config": {
                    "vtep_ip": "10.255.0.1",
                    "vni": 100,
                    "wireguard": True,
                    "sla_policy": "voip_critical",
                },
            },
            "edge2": {
                "type": "router",
                "config": {
                    "vtep_ip": "10.255.0.2",
                    "vni": 100,
                    "wireguard": True,
                    "sla_policy": "voip_critical",
                },
            },
        }
    }
    report = grader.grade("lab6", topology=topo)
    assert report.lab_id == "lab6"
    assert report.passed is True
    assert report.total_score >= 80.0


def test_lab7_p4_grader():
    grader = NetAcadGrader()
    topo = {
        "devices": {
            "p1": {"type": "p4switch", "config": {"int_enabled": True}},
        },
        "p4_programs": {
            "int_v21": "header int_shim_t { bit<8> type; bit<16> ins_mask; }"
        },
    }
    report = grader.grade("lab7", topology=topo)
    assert report.lab_id == "lab7"
    assert report.passed is True
    assert report.total_score == 100.0


def test_dpi_app_detection_quic_and_vxlan_and_wireguard():
    # 1. VXLAN (UDP 4789 with VNI)
    vxlan_payload = bytes([0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, 0x00])  # VNI = 100
    res = DPIDissector._detect_app(sport=50000, dport=4789, payload=vxlan_payload)
    assert "VXLAN" in res
    assert "100" in res

    # 2. WireGuard (UDP 51820)
    wg_payload = bytes([1, 0, 0, 0])  # Type 1 = Initiation
    res_wg = DPIDissector._detect_app(sport=51820, dport=51820, payload=wg_payload)
    assert "WireGuard" in res_wg
    assert "Initiation" in res_wg

    # 3. QUIC HTTP/3 (UDP 443 with Long Header)
    quic_long = bytes([0xC0, 0x00, 0x00, 0x01, 0x08])  # Initial packet
    res_quic = DPIDissector._detect_app(sport=443, dport=55555, payload=quic_long)
    assert "HTTP/3 QUIC" in res_quic

    # 4. BGP (TCP 179)
    bgp_open = (b"\xff" * 16) + struct.pack("!HBB", 29, 1, 4)  # Type 1 = OPEN
    res_bgp = DPIDissector._detect_app(sport=179, dport=45678, payload=bgp_open)
    assert "BGP" in res_bgp
    assert "OPEN" in res_bgp
