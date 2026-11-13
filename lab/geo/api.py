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
from typing import Any, Dict, List, Optional
from fastapi import APIRouter, Body, HTTPException, Query, Request

from lab.geo.coordinates import (
    CITY_DATABASE,
    get_city,
    list_cities,
    search_cities,
)
from lab.geo.physics import (
    calculate_fiber_distance_and_delay,
    haversine_distance,
)
from lab.geo.blueprints import (
    BLUEPRINTS,
    get_blueprint,
    list_blueprints,
)
from lab.geo.anycast import (
    anycast_manager,
)

geo_router = APIRouter(prefix="/api/geo", tags=["geo"])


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


# ─────────────────────────────────────────────────────────────────────────────
# 2. DISTANCE & FIBER LATENCY PHYSICS
# ─────────────────────────────────────────────────────────────────────────────
@geo_router.post("/distance")
def api_calculate_distance(body: Dict[str, Any] = Body(...)):
    """Calculates geodesic distance (km), optical cable distance, propagation delay,

    and RTT between two cities or GPS coordinates.
    """
    medium = body.get("medium", "fiber")
    use_calibrated = body.get("use_calibrated", True)

    city_a = body.get("city_a")
    city_b = body.get("city_b")

    lat1 = body.get("lat1")
    lon1 = body.get("lon1")
    lat2 = body.get("lat2")
    lon2 = body.get("lon2")

    loc_a = (float(lat1), float(lon1)) if lat1 is not None and lon1 is not None else city_a
    loc_b = (float(lat2), float(lon2)) if lat2 is not None and lon2 is not None else city_b

    if not loc_a or not loc_b:
        raise HTTPException(400, "Provide either (city_a, city_b) or (lat1, lon1, lat2, lon2)")

    try:
        res = calculate_fiber_distance_and_delay(loc_a, loc_b, medium=medium, use_calibrated=use_calibrated)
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


@geo_router.post("/blueprints/{name}/load")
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
    proj_path = os.path.join(PROJECTS_DIR, f"{name}.json")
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
@geo_router.post("/cable-cut")
def api_cable_cut(
    request: Request,
    body: Dict[str, Any] = Body(default={}),
):
    """Toggles or sets a subsea or transcontinental cable cut, triggers BGP failover,

    and returns rerouted path & new latency.
    """
    driver = getattr(request.app.state, "driver", None)
    if not driver:
        raise HTTPException(500, "Driver not initialized on server state")

    link_id = body.get("link_id")
    cable_name = body.get("cable")
    cut = body.get("cut")  # None = toggle, True = cut/down, False = restore/up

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


@geo_router.post("/anycast/query")
def api_anycast_query(body: Dict[str, Any] = Body(...)):
    """Simulates Anycast DNS/CDN resolution from a given client location."""
    client = body.get("client") or body.get("src") or "tashkent"
    service = body.get("service") or "1.1.1.1"
    try:
        res = anycast_manager.resolve(client, service_ip=service)
        return res
    except ValueError as e:
        raise HTTPException(400, str(e))


@geo_router.post("/anycast/failover")
def api_anycast_failover(body: Dict[str, Any] = Body(...)):
    """Simulates POP failover when an Anycast node or primary transit link goes down."""
    service = body.get("service", "1.1.1.1")
    failed_node = body.get("failed_node", "tashkent")
    client = body.get("client", "tashkent")
    try:
        return anycast_manager.simulate_failover(service_ip=service, failed_node=failed_node, client_city=client)
    except ValueError as e:
        raise HTTPException(400, str(e))
