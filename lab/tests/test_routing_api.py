"""Tests for Segment Routing and BGP Looking Glass REST API endpoints."""

import pytest
from fastapi.testclient import TestClient
from lab.server import create_app


@pytest.fixture
def client():
    app = create_app("demo", token="")
    return TestClient(app)


def test_sr_topology_endpoint(client):
    res = client.get("/api/routing/sr/topology")
    assert res.status_code == 200
    data = res.json()
    assert "nodes" in data
    assert "srgb" in data
    assert data["srgb"]["start_label"] == 16000


def test_sr_tilfa_endpoint(client):
    res = client.post("/api/routing/sr/tilfa", json={"src": "R1", "dst": "R4"})
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert data["source"] == "R1"
    assert data["destination"] == "R4"
    assert len(data["primary_path"]) >= 2
    assert data["sub_50ms_ready"] is True
    assert data["coverage_percent"] == 100.0


def test_sr_simulate_mpls_endpoint(client):
    res = client.post("/api/routing/sr/simulate", json={"src": "R1", "dst": "R4", "mode": "mpls"})
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert data["mode"] == "mpls"
    assert "trace" in data


def test_sr_simulate_srv6_endpoint(client):
    res = client.post("/api/routing/sr/simulate", json={"src": "R1", "dst": "R4", "mode": "srv6"})
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert data["mode"] == "srv6"
    assert "trace" in data


def test_bgp_summary_endpoint(client):
    res = client.get("/api/routing/bgp/summary")
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert "local_as" in data
    assert "cli_output" in data
    assert "BGP router identifier" in data["cli_output"]


def test_bgp_table_endpoint(client):
    res = client.get("/api/routing/bgp/table")
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert "total_prefixes" in data
    assert "cli_output" in data


def test_bgp_route_detail_endpoint(client):
    res = client.get("/api/routing/bgp/route?prefix=8.8.8.0/24")
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert data["prefix"] == "8.8.8.0/24"
    assert "cli_output" in data


def test_bgp_as_graph_endpoint(client):
    res = client.get("/api/routing/bgp/as-graph")
    assert res.status_code == 200
    data = res.json()
    assert "nodes" in data
    assert "edges" in data


def test_bgp_leaks_endpoint(client):
    res = client.get("/api/routing/bgp/leaks")
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert "total_anomalies" in data


def test_bgp_traceroute_endpoint(client):
    res = client.post("/api/routing/bgp/traceroute", json={"dst": "8.8.8.8", "src_as": 65000})
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert "hops" in data


def test_bgp_inject_endpoint(client):
    payload = {
        "prefix": "203.0.113.0/24",
        "as_path": [65001, 65002],
        "next_hop": "192.0.2.1",
        "weight": 200,
        "local_pref": 150,
    }
    res = client.post("/api/routing/bgp/inject", json=payload)
    assert res.status_code == 200
    data = res.json()
    assert data["ok"] is True
    assert data["route"]["prefix"] == "203.0.113.0/24"

    # Verify query for newly injected route
    res_q = client.get("/api/routing/bgp/route?prefix=203.0.113.0/24")
    assert res_q.status_code == 200
    assert "203.0.113.0/24" in res_q.json()["cli_output"]
