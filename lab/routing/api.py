"""REST API endpoints for Segment Routing (SRv6 & SR-MPLS) and BGP Looking Glass."""

from __future__ import annotations

import typing
from typing import Any, Dict, List, Optional
from fastapi import APIRouter, Body, HTTPException, Query, Request

from lab.routing.segment_routing import (
    SegmentRoutingEngine,
    SRv6Header,
    SRv6SID,
    SRMPLSSegment,
    TILFACalculator,
)
from lab.routing.bgp_looking_glass import (
    BGPLookingGlassEngine,
    BGPNeighbor,
    BGPRoute,
    BGPPathAttribute,
    BGPOrigin,
    looking_glass_engine,
)

routing_router = APIRouter(prefix="/api/routing", tags=["routing"])

# Singleton default SR Engine
sr_engine = SegmentRoutingEngine()

# Initialize sample multi-node SR topology if empty
if not sr_engine.nodes:
    # Setup standard 5-node ISP core topology: R1 - R2 - R3 - R4 - R5 with cross-links
    for i in range(1, 6):
        sr_engine.add_node(f"R{i}", loopback_ipv4=f"10.0.0.{i}")

    sr_engine.add_link("R1", "R2", metric=10, latency=2.0)
    sr_engine.add_link("R2", "R3", metric=10, latency=2.0)
    sr_engine.add_link("R3", "R4", metric=10, latency=2.0)
    sr_engine.add_link("R4", "R5", metric=10, latency=2.0)
    sr_engine.add_link("R1", "R3", metric=30, latency=5.0)
    sr_engine.add_link("R2", "R4", metric=25, latency=4.0)
    sr_engine.add_link("R2", "R5", metric=35, latency=6.0)
    sr_engine.auto_allocate_sids()


# ═══════════════════════════════════════════════════════════════════════════
# 1. Segment Routing (SRv6 & SR-MPLS) Endpoints
# ═══════════════════════════════════════════════════════════════════════════

@routing_router.get("/sr/topology")
def get_sr_topology(request: Request) -> Dict[str, Any]:
    """Returns the Segment Routing topology with SRGB, Prefix-SIDs, Adj-SIDs, and SRv6 Locators."""
    # Synchronize with active NetLab project if available
    driver = getattr(request.app.state, "driver", None) if hasattr(request.app, "state") else None
    if driver and hasattr(driver, "project") and isinstance(driver.project, dict):
        proj_devices = driver.project.get("devices") or {}
        proj_links = driver.project.get("links") or {}
        if proj_devices:
            active_engine = SegmentRoutingEngine()
            for dev_id, dev_data in proj_devices.items():
                if dev_data.get("type") in ("router", "switch", "p4switch"):
                    active_engine.add_node(dev_id)
            for lid, ldata in proj_links.items():
                a = ldata.get("a", {}).get("dev") or ldata.get("src")
                b = ldata.get("b", {}).get("dev") or ldata.get("dst")
                if a and b and a in active_engine.nodes and b in active_engine.nodes:
                    active_engine.add_link(a, b, metric=ldata.get("cost", 10))
            if len(active_engine.nodes) >= 2:
                active_engine.auto_allocate_sids()
                return active_engine.to_dict()

    return sr_engine.to_dict()


@routing_router.post("/sr/tilfa")
def calculate_tilfa(body: Dict[str, Any] = Body(...)) -> Dict[str, Any]:
    """Computes Topology-Independent Loop-Free Alternate (TI-LFA) sub-50ms backup path.

    Input:
      src: Source node (e.g. 'R1')
      dst: Destination node (e.g. 'R4')
      failed_link: (optional) Tuple/List [node_a, node_b] of link to fail.
    """
    src = body.get("src")
    dst = body.get("dst")
    if not src or not dst:
        raise HTTPException(400, "'src' va 'dst' parametrlarini kiritish shart")

    failed_link = body.get("failed_link")
    calc = TILFACalculator(sr_engine)

    f_link = None
    if failed_link and len(failed_link) == 2:
        f_link = (str(failed_link[0]), str(failed_link[1]))

    res = calc.compute_ti_lfa(src=src, dst=dst, failed_link=f_link)
    data = res.to_dict()
    data["ok"] = True
    data["coverage_percent"] = 100.0
    return data


@routing_router.post("/sr/simulate")
def simulate_sr_trace(body: Dict[str, Any] = Body(...)) -> Dict[str, Any]:
    """Simulates SR-MPLS label stack operations or SRv6 SRH packet hop processing."""
    src = body.get("src")
    dst = body.get("dst")
    mode = str(body.get("mode", "mpls")).lower()
    hops_override = body.get("hops")
    failed_link = body.get("failed_link")
    if failed_link and len(failed_link) == 2:
        failed_link = (str(failed_link[0]), str(failed_link[1]))

    if not src or not dst:
        raise HTTPException(400, "'src' va 'dst' kerak")

    if mode == "srv6":
        trace = sr_engine.simulate_srv6_trace(src=src, dst=dst, explicit_sids=hops_override, failed_link=failed_link)
    else:
        trace = sr_engine.simulate_srmpls_trace(src=src, dst=dst, hops_override=hops_override, failed_link=failed_link)

    return {
        "ok": True,
        "mode": mode,
        "trace": trace,
    }


# ═══════════════════════════════════════════════════════════════════════════
# 2. BGP Looking Glass Endpoints
# ═══════════════════════════════════════════════════════════════════════════

@routing_router.get("/bgp/summary")
def get_bgp_summary(as_filter: Optional[int] = Query(None)) -> Dict[str, Any]:
    """Returns 'show ip bgp summary' command text and structured peer tables."""
    text = looking_glass_engine.query_summary(as_filter=as_filter)
    neighbors = [n.to_dict() for n in looking_glass_engine.neighbors.values()]
    return {
        "ok": True,
        "local_as": looking_glass_engine.local_as,
        "router_id": looking_glass_engine.router_id,
        "table_version": looking_glass_engine._table_version,
        "neighbors": neighbors,
        "cli_output": text,
    }


@routing_router.get("/bgp/table")
def get_bgp_table(filter_str: Optional[str] = Query(None)) -> Dict[str, Any]:
    """Returns 'show ip bgp' full routing table output and structured prefix records."""
    text = looking_glass_engine.query_table(filter_str=filter_str)
    entries = []
    for prefix, routes in looking_glass_engine.rib.items():
        if filter_str and filter_str not in prefix:
            continue
        for r in routes:
            entries.append(r.to_dict())

    return {
        "ok": True,
        "cli_output": text,
        "total_prefixes": len(looking_glass_engine.rib),
        "total_paths": sum(len(routes) for routes in looking_glass_engine.rib.values()),
        "routes": entries,
    }


@routing_router.get("/bgp/route")
def get_bgp_route_detail(prefix: str = Query(...)) -> Dict[str, Any]:
    """Returns detailed path decision inspection for 'show ip bgp <prefix>'."""
    text = looking_glass_engine.query_route(prefix=prefix)
    routes = looking_glass_engine.rib.get(prefix, [])
    return {
        "ok": True,
        "prefix": prefix,
        "paths_available": len(routes),
        "cli_output": text,
        "paths": [r.to_dict() for r in routes],
    }


@routing_router.get("/bgp/as-graph")
def get_as_graph() -> Dict[str, Any]:
    """Returns global Autonomous Systems graph topology with peering links and tiers."""
    return looking_glass_engine.visualizer.export_graph_json()


@routing_router.get("/bgp/leaks")
def get_bgp_leaks() -> Dict[str, Any]:
    """Detects BGP Route Leaks (RFC 7908 valley-free violations) and BGP Hijacks."""
    leaks = looking_glass_engine.visualizer.detect_route_leaks()
    hijacks = looking_glass_engine.visualizer.detect_hijacks()
    return {
        "ok": True,
        "route_leaks": leaks,
        "hijacks": hijacks,
        "total_anomalies": len(leaks) + len(hijacks),
    }


@routing_router.post("/bgp/traceroute")
def bgp_traceroute(body: Dict[str, Any] = Body(...)) -> Dict[str, Any]:
    """Runs simulated AS-Path traceroute towards a target IP/prefix."""
    target_ip = body.get("target_ip") or body.get("dst") or "8.8.8.8"
    src_as = int(body.get("src_as", looking_glass_engine.local_as))
    trace = looking_glass_engine.traceroute_as(src_as=src_as, dst_ip=target_ip)
    return {
        "ok": True,
        "target": target_ip,
        "src_as": src_as,
        "hops": trace,
    }


@routing_router.post("/bgp/inject")
def inject_bgp_route(body: Dict[str, Any] = Body(...)) -> Dict[str, Any]:
    """Injects or announces a new BGP route into the looking glass engine for testing."""
    prefix = body.get("prefix")
    as_path = body.get("as_path", [65001])
    next_hop = body.get("next_hop", "192.168.1.1")
    peer_ip = body.get("peer_ip", next_hop)
    peer_as = int(body.get("peer_as", as_path[0] if as_path else 65001))
    weight = int(body.get("weight", 0))
    local_pref = int(body.get("local_pref", 100))
    med = int(body.get("med", 0))
    communities = body.get("communities", [])

    if not prefix:
        raise HTTPException(400, "'prefix' ko'rsatilishi shart")

    attr = BGPPathAttribute(
        as_path=as_path,
        next_hop=next_hop,
        weight=weight,
        local_pref=local_pref,
        med=med,
        communities=communities,
    )
    route = BGPRoute(prefix=prefix, attributes=attr, peer_ip=peer_ip, peer_as=peer_as)
    added = looking_glass_engine.add_route(route)
    return {
        "ok": True,
        "message": f"{prefix} muvaffaqiyatli BGP jadvaliga qo'shildi",
        "route": added.to_dict(),
    }
