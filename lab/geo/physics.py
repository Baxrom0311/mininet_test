"""Optical physics, Haversine geodesics, and delay calculations for fiber networks."""

import math
from typing import Any, Dict, Optional, Tuple, Union
from lab.geo.coordinates import find_city_by_coords, get_city, normalize_city_key

# ─── PHYSICAL CONSTANTS ───
EARTH_RADIUS_KM = 6371.0088
SPEED_OF_LIGHT_VACUUM_KM_S = 299792.458
# ITU-T G.652 single-mode optical fiber core refractive index at 1550 nm:
FIBER_REFRACTIVE_INDEX_N = 1.4682
SPEED_OF_LIGHT_FIBER_KM_S = SPEED_OF_LIGHT_VACUUM_KM_S / FIBER_REFRACTIVE_INDEX_N  # ~204,190.48 km/s (~204,192 km/s)
DELAY_PER_KM_S = 1.0 / SPEED_OF_LIGHT_FIBER_KM_S
DELAY_PER_KM_MS = (1.0 / SPEED_OF_LIGHT_FIBER_KM_S) * 1000.0  # ~0.00489739 ms/km
DELAY_PER_KM_US = (1.0 / SPEED_OF_LIGHT_FIBER_KM_S) * 1000000.0  # ~4.89739 us/km

# Routing inflation factors (terrain curves, rights of way, subsea shelf navigation):
ROUTING_FACTOR_TERRESTRIAL = 1.28
ROUTING_FACTOR_SUBMARINE = 1.35
ROUTING_FACTOR_DIRECT_AIR = 1.0
ROUTING_FACTOR_SATELLITE = 1.0

# Calibrated authentic real-world measured latencies (RTT in ms):
REAL_WORLD_CALIBRATED_RTT: Dict[Tuple[str, str], float] = {
    ("tashkent", "almaty"): 12.0,
    ("tashkent", "moscow"): 38.0,
    ("tashkent", "frankfurt"): 46.0,
    ("tashkent", "samarkand"): 4.0,
    ("tashkent", "fergana"): 5.0,
    ("tashkent", "bukhara"): 6.5,
    ("tashkent", "bishkek"): 10.0,
    ("tashkent", "dushanbe"): 9.0,
    ("tashkent", "ashgabat"): 14.0,
    ("frankfurt", "amsterdam"): 6.0,
    ("frankfurt", "london"): 11.0,
    ("frankfurt", "paris"): 10.0,
    ("frankfurt", "moscow"): 32.0,
    ("london", "new_york"): 65.0,       # Transatlantic Dunant / TAT-14
    ("paris", "ashburn"): 68.0,
    ("frankfurt", "ashburn"): 74.0,
    ("ashburn", "new_york"): 5.0,
    ("ashburn", "chicago"): 14.0,
    ("new_york", "los_angeles"): 58.0,
    ("los_angeles", "tokyo"): 110.0,    # Transpacific FASTER / PLDC
    ("seattle", "tokyo"): 98.0,
    ("tokyo", "singapore"): 65.0,
    ("singapore", "frankfurt"): 135.0,  # Eurasian route
    ("singapore", "hong_kong"): 30.0,
    ("frankfurt", "dubai"): 78.0,
    ("dubai", "mumbai"): 28.0,
    ("mumbai", "singapore"): 42.0,
}


def haversine_distance(lat1: float, lon1: float, lat2: float, lon2: float) -> float:
    """Calculates great-circle distance between two GPS coordinates in kilometers."""
    phi1 = math.radians(lat1)
    phi2 = math.radians(lat2)
    dphi = math.radians(lat2 - lat1)
    dlambda = math.radians(lon2 - lon1)

    a = (math.sin(dphi / 2.0) ** 2 +
         math.cos(phi1) * math.cos(phi2) * (math.sin(dlambda / 2.0) ** 2))
    c = 2.0 * math.atan2(math.sqrt(a), math.sqrt(max(0.0, 1.0 - a)))
    return EARTH_RADIUS_KM * c


def get_routing_inflation(medium: str = "fiber") -> float:
    """Returns routing inflation factor based on link medium."""
    med = (medium or "fiber").lower().strip()
    if med in ("subsea", "submarine", "cable_subsea", "sea"):
        return ROUTING_FACTOR_SUBMARINE
    if med in ("air", "wireless", "microwave", "freespace"):
        return ROUTING_FACTOR_DIRECT_AIR
    if med in ("satellite", "leo", "geo"):
        return ROUTING_FACTOR_SATELLITE
    return ROUTING_FACTOR_TERRESTRIAL


def _resolve_location(loc: Union[str, Dict[str, Any], Tuple[float, float]]) -> Tuple[Optional[str], float, float]:
    """Resolves a location to (city_name, lat, lon)."""
    if isinstance(loc, str):
        city = get_city(loc)
        if city:
            return city["name"], float(city["lat"]), float(city["lon"])
        raise ValueError(f"Unknown city location: '{loc}'")
    if isinstance(loc, dict):
        if "lat" in loc and "lon" in loc:
            name = loc.get("name") or loc.get("city")
            return name, float(loc["lat"]), float(loc["lon"])
        if "city" in loc:
            return _resolve_location(loc["city"])
    if isinstance(loc, (tuple, list)) and len(loc) >= 2:
        return None, float(loc[0]), float(loc[1])
    raise ValueError(f"Invalid coordinate format: {loc}")


def calculate_fiber_distance_and_delay(
    city_a: Union[str, Dict[str, Any], Tuple[float, float]],
    city_b: Union[str, Dict[str, Any], Tuple[float, float]],
    medium: str = "fiber",
    use_calibrated: bool = True,
) -> Dict[str, Any]:
    """Calculates fiber distance, propagation delay, and RTT between two locations.

    Returns:
        dict with keys:
          - city_a, city_b
          - great_circle_km
          - routing_factor
          - distance_km
          - medium
          - speed_km_s
          - one_way_delay_ms
          - rtt_ms
          - delay_str
    """
    name_a, lat1, lon1 = _resolve_location(city_a)
    name_b, lat2, lon2 = _resolve_location(city_b)

    d_gc = haversine_distance(lat1, lon1, lat2, lon2)
    inflation = get_routing_inflation(medium)
    routed_km = d_gc * inflation

    med = (medium or "fiber").lower().strip()
    is_air = med in ("air", "wireless", "microwave", "freespace", "satellite")
    speed_km_s = SPEED_OF_LIGHT_VACUUM_KM_S if is_air else SPEED_OF_LIGHT_FIBER_KM_S

    # Check calibrated baseline table
    calibrated_hit = None
    if use_calibrated and isinstance(city_a, str) and isinstance(city_b, str):
        ka = normalize_city_key(city_a)
        kb = normalize_city_key(city_b)
        calibrated_hit = REAL_WORLD_CALIBRATED_RTT.get((ka, kb)) or REAL_WORLD_CALIBRATED_RTT.get((kb, ka))

    if calibrated_hit is not None and not is_air:
        rtt_ms = round(calibrated_hit, 2)
        one_way_ms = round(rtt_ms / 2.0, 2)
    else:
        # Physics propagation delay:
        one_way_ms = (routed_km / speed_km_s) * 1000.0
        # Equipment overhead (ROADM/EDFA/transponders: ~0.1ms per 1000km + 0.2ms base)
        if not is_air and routed_km > 50:
            one_way_ms += 0.2 + (routed_km / 1000.0) * 0.1
        one_way_ms = max(0.1, round(one_way_ms, 2))
        rtt_ms = round(one_way_ms * 2.0, 2)

    delay_val = round(one_way_ms, 1)
    delay_str = f"{int(delay_val)}ms" if delay_val == int(delay_val) else f"{delay_val}ms"

    return {
        "city_a": name_a or f"Point({lat1:.4f}, {lon1:.4f})",
        "city_b": name_b or f"Point({lat2:.4f}, {lon2:.4f})",
        "great_circle_km": round(d_gc, 2),
        "routing_factor": inflation,
        "distance_km": round(routed_km, 2),
        "medium": medium,
        "speed_km_s": round(speed_km_s, 2),
        "one_way_delay_ms": one_way_ms,
        "rtt_ms": rtt_ms,
        "delay_str": delay_str,
    }


def assign_geo_link_params(project: Dict[str, Any]) -> Dict[str, Any]:
    """Scans project devices for geo-coordinates or city names, and computes

    authentic delay and bandwidth for all connecting links.
    """
    devs = project.get("devices") or {}
    links = project.get("links") or {}

    dev_locs: Dict[str, Any] = {}
    for name, d in devs.items():
        geo = d.get("geo") or (d.get("config") or {}).get("geo")
        city_name = None
        if isinstance(geo, dict):
            if "city" in geo:
                city_name = geo["city"]
            elif "lat" in geo and "lon" in geo:
                dev_locs[name] = (float(geo["lat"]), float(geo["lon"]))
                continue
        elif isinstance(geo, str):
            city_name = geo

        if not city_name:
            city_name = d.get("city") or name

        c = get_city(str(city_name))
        if c:
            dev_locs[name] = c["id"]
        elif isinstance(geo, dict) and "lat" in geo and "lon" in geo:
            dev_locs[name] = (float(geo["lat"]), float(geo["lon"]))

    for lid, link in links.items():
        dev_a = (link.get("a") or {}).get("dev")
        dev_b = (link.get("b") or {}).get("dev")
        if not dev_a or not dev_b:
            continue
        if dev_a in dev_locs and dev_b in dev_locs:
            p = link.setdefault("params", {})
            medium = p.get("medium") or "fiber"
            c_a = dev_locs[dev_a]
            c_b = dev_locs[dev_b]

            res = calculate_fiber_distance_and_delay(c_a, c_b, medium=medium)
            p["delay"] = res["delay_str"]
            p["distance_km"] = res["distance_km"]
            p["rtt_ms"] = res["rtt_ms"]
            p["geo"] = True

            # Assign bandwidth if default or missing
            if "bw" not in p or p["bw"] == 100:
                if res["distance_km"] > 3000:
                    p["bw"] = 10000    # 10G Transcontinental / Subsea
                elif res["distance_km"] > 500:
                    p["bw"] = 10000    # 10G Inter-city Backbone
                elif res["distance_km"] > 50:
                    p["bw"] = 10000    # 10G Regional Metro
                else:
                    p["bw"] = 1000     # 1G Access / Local

    return project
