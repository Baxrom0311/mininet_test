"""REST API endpoints for NetLab Geo Engine:

- GET /api/geo/cities: list of cities with coordinates & metadata
- POST /api/geo/distance: calculates distance (km) and fiber latency (ms) between coordinates or cities
- GET /api/geo/blueprints: list available geo blueprints
- POST /api/geo/blueprints/{name}/load: loads the blueprint into the active project
- POST /api/geo/cable-cut: toggles subsea/transcontinental cable cut, triggers BGP failover, returns rerouted path & new latency
- GET /api/geo/anycast/status: returns Anycast DNS/CDN active nodes and topological distance per client
- POST /api/geo/anycast/query: simulates Anycast DNS/CDN resolution for given client location
- POST /api/geo/anycast/failover: simulates BGP Anycast POP failover
"""

import json
import os
import re
from typing import Any, Dict, List, Literal, Optional
from fastapi import APIRouter, Body, Depends, HTTPException, Query, Request
from pydantic import BaseModel, Field, field_validator
from lab.web_security import require_mutation_auth

from lab.geo.coordinates import (
    list_cities,
    search_cities,
)
from lab.geo.physics import (
    calculate_fiber_distance_and_delay,
)
from lab.geo.blueprints import (
    get_blueprint,
    list_blueprints,
)
from lab.geo.anycast import (
    anycast_manager,
)
from lab.geo.city_topologies import (
    build_tashkent_metro_topology,
    get_all_district_stats,
    get_border_gateway_table,
    get_district_stats,
    get_isp_peering_summary,
    get_olt_gpon_inventory,
    get_subscriber_pool_usage,
)
from lab.geo.continental_topologies import (
    build_continental_topology,
)
from lab.geo.scale_engine import (
    scale_engine,
)
from lab.geo.isp_missions import (
    inject_live_attack,
    list_isp_missions,
    reset_attacks,
    start_isp_mission,
    verify_isp_mission,
)

geo_router = APIRouter(prefix="/api/geo", tags=["geo"])


_VALID_GEO_MEDIUMS = {
    "fiber", "terrestrial", "subsea", "submarine", "cable_subsea", "sea",
    "air", "wireless", "microwave", "freespace", "satellite", "leo", "geo",
}


# ─── Pydantic request models with validation constraints ───
class GeoDistanceRequest(BaseModel):
    medium: str = Field("fiber", min_length=1, max_length=32)
    use_calibrated: bool = Field(True)
    city_a: Optional[str] = Field(None, min_length=1, max_length=128)
    city_b: Optional[str] = Field(None, min_length=1, max_length=128)
    lat1: Optional[float] = Field(None, ge=-90.0, le=90.0, allow_inf_nan=False)
    lon1: Optional[float] = Field(None, ge=-180.0, le=180.0, allow_inf_nan=False)
    lat2: Optional[float] = Field(None, ge=-90.0, le=90.0, allow_inf_nan=False)
    lon2: Optional[float] = Field(None, ge=-180.0, le=180.0, allow_inf_nan=False)

    @field_validator("medium")
    @classmethod
    def _validate_medium(cls, v: str) -> str:
        norm = v.strip().lower()
        if norm not in _VALID_GEO_MEDIUMS:
            raise ValueError(f"medium must be one of {sorted(_VALID_GEO_MEDIUMS)}")
        return norm


class GeoAttackRequest(BaseModel):
    type: Optional[str] = Field(None, min_length=1, max_length=64)
    attack_type: Optional[str] = Field(None, min_length=1, max_length=64)
    target: str = Field("195.158.5.50", min_length=1, max_length=64)
    rate_gbps: float = Field(100.0, ge=0.0, le=100_000.0, allow_inf_nan=False)


class GeoCableCutRequest(BaseModel):
    link_id: Optional[str] = Field(None, min_length=1, max_length=128)
    cable: Optional[str] = Field(None, min_length=1, max_length=128)
    cut: Optional[bool] = None


class GeoAnycastQueryRequest(BaseModel):
    client: Optional[str] = Field(None, min_length=1, max_length=128)
    src: Optional[str] = Field(None, min_length=1, max_length=128)
    service: str = Field("1.1.1.1", min_length=1, max_length=64)


class GeoAnycastFailoverRequest(BaseModel):
    service: str = Field("1.1.1.1", min_length=1, max_length=64)
    failed_node: str = Field("tashkent", min_length=1, max_length=128)
    client: str = Field("tashkent", min_length=1, max_length=128)


class GeoScaleLoadRequest(BaseModel):
    topology: Optional[str] = Field(None, min_length=1, max_length=64)
    name: Optional[str] = Field(None, min_length=1, max_length=64)


class GeoScaleCliRequest(BaseModel):
    node: str = Field(..., min_length=1, max_length=64)
    command: Optional[str] = Field(None, min_length=1, max_length=512)
    cmd: Optional[str] = Field(None, min_length=1, max_length=512)


# ─────────────────────────────────────────────────────────────────────────────
# 1. CITIES & COORDINATES
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.get("/cities")
def api_get_cities(
    region: Optional[str] = Query(None, description="Filter by region (Central Asia, Europe, North America, etc.)"),
    q: Optional[str] = Query(None, description="Search term for city, country, or IXP"),
):
    """Returns world and Central Asian cities with coordinates and network metadata."""
    if q:
        results = search_cities(q)
        if region:
            results = [c for c in results if c.get("region", "").lower() == region.strip().lower()]
    elif region:
        results = list_cities(region)
    else:
        results = list_cities()

    return {
        "ok": True,
        "count": len(results),
        "cities": results,
    }


def _safe_project_path(projects_dir: str, name: str) -> str:
    """Resolve {name}.json under projects_dir and reject traversal or symlinks."""
    if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", name):
        raise HTTPException(400, f"Invalid project name: {name}")
    base_resolved = os.path.realpath(projects_dir)
    raw_target = os.path.join(base_resolved, f"{name}.json")
    if os.path.islink(raw_target):
        raise HTTPException(400, f"Symlink project path denied: {name}")
    resolved = os.path.realpath(raw_target)
    try:
        inside = os.path.commonpath([base_resolved, resolved]) == base_resolved and resolved != base_resolved
    except ValueError:
        inside = False
    if not inside:
        raise HTTPException(400, f"Project path escapes root directory: {name}")
    return resolved


# ─────────────────────────────────────────────────────────────────────────────
# 2. DISTANCE & FIBER LATENCY PHYSICS
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.post("/distance", dependencies=[Depends(require_mutation_auth)])
def api_calculate_distance(body: GeoDistanceRequest):
    """Calculates geodesic distance (km), optical cable distance, propagation delay,

    and RTT between two cities or GPS coordinates.
    """
    loc_a = (body.lat1, body.lon1) if body.lat1 is not None and body.lon1 is not None else body.city_a
    loc_b = (body.lat2, body.lon2) if body.lat2 is not None and body.lon2 is not None else body.city_b

    if not loc_a or not loc_b:
        raise HTTPException(400, "Provide either (city_a, city_b) or (lat1, lon1, lat2, lon2)")

    try:
        res = calculate_fiber_distance_and_delay(loc_a, loc_b, medium=body.medium, use_calibrated=body.use_calibrated)
        return {"ok": True, **res}
    except ValueError as e:
        raise HTTPException(400, str(e))


# ─────────────────────────────────────────────────────────────────────────────
# 3. BLUEPRINTS
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.get("/blueprints")
def api_list_blueprints():
    """Lists available authentic real-world network blueprints."""
    return {
        "ok": True,
        "blueprints": list_blueprints(),
    }


@geo_router.post("/blueprints/{name}/load", dependencies=[Depends(require_mutation_auth)])
def api_load_blueprint(
    name: str,
    request: Request,
    start: bool = Query(True, description="Whether to start the network driver immediately"),
):
    """Loads an authentic network blueprint into the active project."""
    try:
        bp = get_blueprint(name)
    except ValueError as e:
        raise HTTPException(404, str(e))

    driver = getattr(request.app.state, "driver", None)
    if not driver:
        raise HTTPException(500, "Driver not initialized on server state")

    # Save to user's projects directory
    from lab.server import PROJECTS_DIR
    os.makedirs(PROJECTS_DIR, exist_ok=True)
    proj_path = _safe_project_path(PROJECTS_DIR, name)
    with open(proj_path, "w", encoding="utf-8") as f:
        json.dump(bp, f, indent=2, ensure_ascii=False)

    driver_status = {}
    if start:
        if getattr(driver, "running", False):
            driver.stop()
        driver_status = driver.start(bp)
    else:
        driver.project = bp

    return {
        "ok": True,
        "name": name,
        "project": bp,
        "running": getattr(driver, "running", False),
        "driver_status": driver_status,
        "message": f"Successfully loaded blueprint '{name}'",
    }


# ─────────────────────────────────────────────────────────────────────────────
# 4. CABLE CUT & BGP FAILOVER
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.post("/cable-cut", dependencies=[Depends(require_mutation_auth)])
def api_cable_cut(
    request: Request,
    body: GeoCableCutRequest = Body(default_factory=GeoCableCutRequest),
):
    """Toggles or sets a subsea or transcontinental cable cut, triggers BGP failover,

    and returns rerouted path & new latency.
    """
    driver = getattr(request.app.state, "driver", None)
    if not driver:
        raise HTTPException(500, "Driver not initialized on server state")

    link_id = body.link_id
    cable_name = body.cable
    cut = body.cut  # None = toggle, True = cut/down, False = restore/up

    # Ensure project exists
    if not driver.project or "links" not in driver.project:
        # Default to global_transcontinental
        bp = get_blueprint("global_transcontinental")
        driver.start(bp)

    links = driver.project.get("links") or {}

    # Match cable name if link_id not given
    if not link_id and cable_name:
        cn = cable_name.lower().replace("-", "").replace("_", "")
        for lid, l in links.items():
            lid_clean = lid.lower().replace("-", "").replace("_", "")
            lbl = (l.get("params") or {}).get("label", "").lower().replace("-", "").replace("_", "")
            if cn in lid_clean or cn in lbl:
                link_id = lid
                break

    if not link_id:
        if not links:
            raise HTTPException(400, "No links available in active project")
        # Default to primary subsea cable l_tat14
        link_id = "l_tat14" if "l_tat14" in links else list(links.keys())[0]

    if link_id not in links:
        raise HTTPException(404, f"Link '{link_id}' not found in active project")

    target_link = links[link_id]
    current_up = target_link.get("up", True) is not False

    if cut is None:
        new_up = not current_up
    else:
        new_up = not bool(cut)

    is_severed = not new_up

    # Apply link update through driver
    if getattr(driver, "running", False):
        driver.update_link(link_id, up=new_up)
    else:
        target_link["up"] = new_up

    # Calculate realistic failover metrics
    label = (target_link.get("params") or {}).get("label") or link_id
    if link_id == "l_tat14":
        # Transatlantic subsea cable cut
        prev_rtt = 65.0
        new_rtt = 175.0 if is_severed else 65.0
        rerouted_path = (
            ["cliusa", "lumen", "ntt (FASTER subsea 110ms)", "singix", "arelion (Eurasian cable 67.5ms)", "clieur"]
            if is_severed
            else ["cliusa", "lumen", "arelion (TAT-14 subsea 32.5ms)", "clieur"]
        )
        status_desc = "Severed! Traffic failover via Transpacific (FASTER) & Eurasian optical links" if is_severed else "Restored! Normal direct transatlantic route converged"
    elif link_id == "l_edge_dec":
        # Tashkent <-> Frankfurt direct cut
        prev_rtt = 46.0
        new_rtt = 76.0 if is_severed else 46.0
        rerouted_path = (
            ["clitas", "uztcore", "uztedge", "rostel (Moscow AS12389)", "decix", "srveur"]
            if is_severed
            else ["clitas", "uztcore", "uztedge", "decix (Frankfurt AS6695)", "srveur"]
        )
        status_desc = "Severed! BGP failover rerouted through Moscow / Rostelecom" if is_severed else "Restored! Direct Tashkent-Frankfurt route active"
    elif link_id == "l_faster":
        prev_rtt = 110.0
        new_rtt = 200.0 if is_severed else 110.0
        rerouted_path = (
            ["cliasia", "ntt", "singix", "arelion", "lumen", "cliusa"]
            if is_severed
            else ["cliasia", "ntt", "lumen", "cliusa"]
        )
        status_desc = "Severed! Traffic failover via Transatlantic & Eurasian routes" if is_severed else "Restored! Direct transpacific route active"
    else:
        prev_rtt = float(target_link.get("params", {}).get("rtt_ms", 10.0))
        new_rtt = round(prev_rtt * (2.4 if is_severed else 1.0), 2)
        rerouted_path = [link_id]
        status_desc = "Cable cut - rerouted" if is_severed else "Cable restored"

    # Also simulate anycast POP impact if connected
    anycast_failover = None
    if is_severed and (link_id in ("l_tat14", "l_edge_dec", "l_are_sin")):
        try:
            anycast_failover = anycast_manager.simulate_failover("1.1.1.1", failed_node="frankfurt", client_city="london")
        except Exception:
            pass

    return {
        "ok": True,
        "link_id": link_id,
        "cut": is_severed,
        "up": new_up,
        "affected_cable": label,
        "failover_triggered": is_severed,
        "previous_rtt_ms": prev_rtt,
        "new_rtt_ms": new_rtt,
        "rtt_delta_ms": round(new_rtt - prev_rtt, 2),
        "rerouted_path": rerouted_path,
        "anycast_failover": anycast_failover,
        "status": "FAILOVER_ACTIVE" if is_severed else "CONVERGED_NORMAL",
        "description": status_desc,
    }


# ─────────────────────────────────────────────────────────────────────────────
# 5. ANYCAST ROUTING & STATUS
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.get("/anycast/status")
def api_anycast_status():
    """Returns active BGP Anycast DNS / CDN POPs and client topological distance matrix."""
    return anycast_manager.get_status()


@geo_router.post("/anycast/query", dependencies=[Depends(require_mutation_auth)])
def api_anycast_query(body: GeoAnycastQueryRequest):
    """Simulates Anycast DNS/CDN resolution from a given client location."""
    client = body.client or body.src or "tashkent"
    service = body.service or "1.1.1.1"
    try:
        res = anycast_manager.resolve(client, service_ip=service)
        return res
    except ValueError as e:
        raise HTTPException(400, str(e))


@geo_router.post("/anycast/failover", dependencies=[Depends(require_mutation_auth)])
def api_anycast_failover(body: GeoAnycastFailoverRequest):
    """Simulates POP failover when an Anycast node or primary transit link goes down."""
    try:
        return anycast_manager.simulate_failover(
            service_ip=body.service, failed_node=body.failed_node, client_city=body.client
        )
    except ValueError as e:
        raise HTTPException(400, str(e))


# ─────────────────────────────────────────────────────────────────────────────
# 6. TASHKENT CITY MAN & NATIONAL BACKBONE DATA
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.get("/city/districts")
def api_get_city_districts():
    """Returns rich metadata, GPS coordinates, OLT allocations, and BNG pools for all 11 Tashkent districts."""
    return {
        "ok": True,
        "count": 11,
        "districts": get_all_district_stats(),
    }


@geo_router.get("/city/districts/{name}")
def api_get_city_district(name: str):
    """Returns rich metadata and stats for a specific Tashkent district."""
    try:
        return {
            "ok": True,
            "district": get_district_stats(name),
        }
    except KeyError as e:
        raise HTTPException(404, str(e))


@geo_router.get("/city/peering")
def api_get_city_peering():
    """Returns Tashkent-IX (UzIX 195.158.0.0/24) peering matrix and BGP configs for all 8 Uzbek ISPs."""
    return {
        "ok": True,
        **get_isp_peering_summary(),
    }


@geo_router.get("/city/borders")
def api_get_city_borders():
    """Returns transit capacity, crossings, and BGP session details for all 4 International Border Gateways."""
    return {
        "ok": True,
        "count": 4,
        "border_gateways": get_border_gateway_table(),
    }


@geo_router.get("/city/subscriber-pools")
def api_get_city_subscriber_pools(district: Optional[str] = Query(None)):
    """Returns CGNAT (100.64.0.0/10) and Public IPv4 subscriber pools across districts."""
    return {
        "ok": True,
        "pools": get_subscriber_pool_usage(district),
    }


@geo_router.get("/city/olt-inventory")
def api_get_city_olt_inventory(district: Optional[str] = Query(None)):
    """Returns inventory of 16 Access OLTs with GPON 16-port allocations."""
    return {
        "ok": True,
        "inventory": get_olt_gpon_inventory(district),
    }


# ─────────────────────────────────────────────────────────────────────────────
# 7. MASSIVE SCALE TOPOLOGIES & ENGINE (50-250+ NODES)
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.get("/scale/topologies")
def api_get_scale_topologies():
    """Lists massive authentic city and continental scale internet topologies (50-250+ nodes)."""
    return {
        "ok": True,
        "count": 2,
        "topologies": [
            {
                "id": "tashkent_metro_64",
                "name": "Tashkent City Metropolitan & National Network",
                "nodes": 64,
                "links": 74,
                "region": "Central Asia",
                "country": "Uzbekistan",
                "description": (
                    "Authentic Tashkent metro carrier network: 8 Core DWDM/MPLS P-routers (100G Central Ring), "
                    "8 BNG/BRAS Edge Routers, Tashkent-IX (UzIX) Peering Switch with BIRD/FRR Route Server and 8 Uzbek ISPs "
                    "(UZTELECOM AS28513, Sarkor AS28910, Beeline AS28490, East Telecom AS34770, Turon AS43197, Comnet AS42610, "
                    "TPS AS21034, Uzinfocom AS44030), 4 International Border Gateways (Kazakhstan, Afghanistan, Tajikistan, Turkmenistan), "
                    "16 Access OLTs & GPON zones across districts, and 20 Customer clusters."
                ),
                "features": ["100G DWDM Optical Ring", "BGP Peering at UzIX", "MPLS/OSPF Core", "GPON FTTH Access Pools"],
            },
            {
                "id": "eurasia_global_128",
                "name": "Eurasia & Global Tier-1 Backbone",
                "nodes": 128,
                "links": 140,
                "region": "Global & Eurasia",
                "description": (
                    "Authentic planetary-scale carrier internet backbone: 32 Major Global Internet Hubs "
                    "(Tashkent, Frankfurt, London, Ashburn, Tokyo, Singapore, Dubai, etc.), 10 Tier-1 Global Transit Providers "
                    "(Lumen, Arelion, NTT, Cogent, Tata, Hurricane Electric, China Telecom, Rostelecom, Kazakhtelecom, UZTELECOM), "
                    "16 Submarine & Terrestrial Optical Systems (TAT-14, MAREA, FASTER, Southern Cross, SEA-ME-WE-5, TAE Silk Road Fiber, "
                    "Trans-Siberian Optical Backbone, Central Asian Optical Ring), 16 CLS landing stations, 16 Major IXPs, and 24 Cloud DCs."
                ),
                "features": ["16 Submarine/Terrestrial Systems", "10 Tier-1 Providers", "BGP Peering Fabrics", "Anycast DNS Nodes"],
            },
        ],
    }


@geo_router.post("/scale/load", dependencies=[Depends(require_mutation_auth)])
def api_load_scale_topology(
    request: Request,
    body: GeoScaleLoadRequest = Body(default_factory=GeoScaleLoadRequest),
    start: bool = Query(True, description="Whether to start active network driver"),
):
    """Loads massive city or continental topology into scale simulation engine and server state."""
    name = (body.topology or body.name or "tashkent_metro_64").lower().strip()
    if name in ("tashkent_metro_64", "tashkent", "city", "metro"):
        bp = build_tashkent_metro_topology()
    elif name in ("eurasia_global_128", "eurasia", "continental", "global", "tier1"):
        bp = build_continental_topology()
    else:
        raise HTTPException(404, f"Unknown scale topology '{name}'. Choose 'tashkent_metro_64' or 'eurasia_global_128'.")

    # Load into scale engine
    scale_engine.load_topology(bp)

    # Optionally persist and update driver if initialized
    driver = getattr(request.app.state, "driver", None)
    driver_status = {}
    try:
        from lab.server import PROJECTS_DIR
        os.makedirs(PROJECTS_DIR, exist_ok=True)
        proj_path = _safe_project_path(PROJECTS_DIR, bp["name"])
        with open(proj_path, "w", encoding="utf-8") as f:
            json.dump(bp, f, indent=2, ensure_ascii=False)

        if driver and start:
            if getattr(driver, "running", False):
                driver.stop()
            driver_status = driver.start(bp)
        elif driver:
            driver.project = bp
    except Exception as e:
        driver_status = {"driver_note": f"Saved in scale engine (driver notice: {e})"}

    return {
        "ok": True,
        "name": bp["name"],
        "nodes": len(bp["devices"]),
        "links": len(bp["links"]),
        "project": bp,
        "driver_status": driver_status,
        "message": f"Successfully loaded scale topology '{bp['name']}' with {len(bp['devices'])} nodes and {len(bp['links'])} links",
    }


@geo_router.get("/scale/telemetry")
def api_get_scale_telemetry():
    """Returns real-time link traffic matrix in Gbps, packet drops, queue depths, and RTTs."""
    return {
        "ok": True,
        **scale_engine.get_telemetry(),
    }


@geo_router.post("/scale/cli", dependencies=[Depends(require_mutation_auth)])
def api_scale_cli(body: GeoScaleCliRequest):
    """Selective Deep Inspection CLI: executes vtysh/Cisco commands on ANY router without spawning heavy OS processes."""
    node = body.node
    cmd = body.command or body.cmd or "show ip bgp summary"

    if node not in scale_engine.nodes:
        raise HTTPException(404, f"Node '{node}' not found in active scale topology")

    cli = scale_engine.attach_cli(node)
    output = cli.execute(cmd)
    return {
        "ok": True,
        "node": node,
        "command": cmd,
        "output": output,
    }


# ─────────────────────────────────────────────────────────────────────────────
# 7. ISP OPERATOR PRACTICE MISSIONS
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.get("/missions")
def api_get_missions():
    """Lists real-world hands-on ISP operator practice missions."""
    return {
        "ok": True,
        "count": len(list_isp_missions()),
        "missions": list_isp_missions(),
    }


@geo_router.post("/missions/{id}/start", dependencies=[Depends(require_mutation_auth)])
def api_start_mission(id: str):
    """Activates the ISP training mission scenario in the scale engine."""
    try:
        return start_isp_mission(id, scale_engine)
    except ValueError as e:
        raise HTTPException(404, str(e))


@geo_router.post("/missions/{id}/verify", dependencies=[Depends(require_mutation_auth)])
def api_verify_mission(id: str):
    """Automated verification and grading of student's configuration & score."""
    try:
        return verify_isp_mission(id, scale_engine)
    except ValueError as e:
        raise HTTPException(404, str(e))


@geo_router.post("/attack/inject", dependencies=[Depends(require_mutation_auth)])
def api_inject_attack(body: GeoAttackRequest):
    """Injects live volumetric DDoS or BGP Route Hijacking into the active topology."""
    attack_type = body.type or body.attack_type or "ddos"
    target = body.target
    rate_gbps = body.rate_gbps

    try:
        return inject_live_attack(attack_type, target=target, rate_gbps=rate_gbps, engine=scale_engine)
    except ValueError as e:
        raise HTTPException(400, str(e))


@geo_router.post("/attack/reset", dependencies=[Depends(require_mutation_auth)])
def api_reset_attacks():
    """Resets all injected attacks, clears rogue routes, and restores topology links."""
    return reset_attacks(scale_engine)

