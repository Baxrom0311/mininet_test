"""Tashkent City Metropolitan & National IP Backbone Topology (64 Nodes).

Authentic carrier-grade telecommunications topology of Tashkent metropolitan area:
- 8 Core DWDM/MPLS P-routers (Tashkent Central 100G Optical Ring)
- 8 BNG/BRAS Edge Routers (Broadband Network Gateways)
- Tashkent-IX (UzIX) Peering Switch & BIRD/FRR Route Server
- 8 Uzbek ISPs with real ASNs (UZTELECOM, Sarkor, Beeline, East Telecom, Turon, Comnet, TPS, Uzinfocom)
- 4 International Border Gateways (Kazakhstan, Afghanistan, Tajikistan, Turkmenistan)
- 16 Access OLTs & GPON optical distribution zones across city districts
- End-user customer clusters (Residential FTTH, Enterprise, Banking, Government)
"""

from typing import Any, Dict, List, Optional
from lab.geo.physics import calculate_fiber_distance_and_delay, haversine_distance

# ─────────────────────────────────────────────────────────────────────────────
# NODE DEFINITIONS & METADATA
# ─────────────────────────────────────────────────────────────────────────────

# 1. 8 Core DWDM/MPLS P-routers (Tashkent Central Ring)
CORE_ROUTER_DEFS = [
    {"name": "coreyun", "id": 1,  "label": "Core P-Router Yunusobod",      "district": "Yunusobod",      "lat": 41.3645, "lon": 69.2871, "asn": 28513, "rid": "10.0.0.1"},
    {"name": "corechi", "id": 2,  "label": "Core P-Router Chilonzor",      "district": "Chilonzor",      "lat": 41.2721, "lon": 69.2045, "asn": 28513, "rid": "10.0.0.2"},
    {"name": "coremir", "id": 3,  "label": "Core P-Router Mirzo Ulug'bek", "district": "Mirzo Ulug'bek", "lat": 41.3283, "lon": 69.3344, "asn": 28513, "rid": "10.0.0.3"},
    {"name": "coreyak", "id": 4,  "label": "Core P-Router Yakkasaroy",     "district": "Yakkasaroy",     "lat": 41.2825, "lon": 69.2512, "asn": 28513, "rid": "10.0.0.4"},
    {"name": "coresha", "id": 5,  "label": "Core P-Router Shayxontohur",   "district": "Shayxontohur",   "lat": 41.3211, "lon": 69.2410, "asn": 28513, "rid": "10.0.0.5"},
    {"name": "coreolm", "id": 6,  "label": "Core P-Router Olmazor",        "district": "Olmazor",        "lat": 41.3512, "lon": 69.2198, "asn": 28513, "rid": "10.0.0.6"},
    {"name": "coremrb", "id": 7,  "label": "Core P-Router Mirobod",        "district": "Mirobod",        "lat": 41.2989, "lon": 69.2780, "asn": 28513, "rid": "10.0.0.7"},
    {"name": "coreser", "id": 8,  "label": "Core P-Router Sergeli",        "district": "Sergeli",        "lat": 41.2234, "lon": 69.2215, "asn": 28513, "rid": "10.0.0.8"},
]

# 2. 8 BNG/BRAS Edge Routers
BNG_ROUTER_DEFS = [
    {"name": "bngyun",  "id": 9,  "label": "BNG Yunusobod",      "district": "Yunusobod",      "lat": 41.3610, "lon": 69.2840, "asn": 28513, "rid": "10.0.1.1"},
    {"name": "bngchi",  "id": 10, "label": "BNG Chilonzor",      "district": "Chilonzor",      "lat": 41.2750, "lon": 69.2080, "asn": 28513, "rid": "10.0.1.2"},
    {"name": "bngmir",  "id": 11, "label": "BNG Mirzo Ulug'bek", "district": "Mirzo Ulug'bek", "lat": 41.3250, "lon": 69.3300, "asn": 28513, "rid": "10.0.1.3"},
    {"name": "bngyak",  "id": 12, "label": "BNG Yakkasaroy",     "district": "Yakkasaroy",     "lat": 41.2850, "lon": 69.2480, "asn": 28513, "rid": "10.0.1.4"},
    {"name": "bngsha",  "id": 13, "label": "BNG Shayxontohur",   "district": "Shayxontohur",   "lat": 41.3180, "lon": 69.2440, "asn": 28513, "rid": "10.0.1.5"},
    {"name": "bngolm",  "id": 14, "label": "BNG Olmazor",        "district": "Olmazor",        "lat": 41.3480, "lon": 69.2220, "asn": 28513, "rid": "10.0.1.6"},
    {"name": "bngmrb",  "id": 15, "label": "BNG Mirobod",        "district": "Mirobod",        "lat": 41.2950, "lon": 69.2740, "asn": 28513, "rid": "10.0.1.7"},
    {"name": "bngser",  "id": 16, "label": "BNG Sergeli",        "district": "Sergeli",        "lat": 41.2260, "lon": 69.2250, "asn": 28513, "rid": "10.0.1.8"},
]

# 3. Tashkent-IX (UzIX) Peering Switch & 8 Uzbek ISPs with real ASNs
UZIX_SWITCH_DEF = {
    "name": "uzix", "id": 17, "label": "Tashkent-IX Peering Switch (UzIX)", "lat": 41.3111, "lon": 69.2797,
}

UZBEK_ISP_DEFS = [
    {"name": "uztisp",  "id": 18, "label": "UZTELECOM Edge",    "asn": 28513, "ip": "195.158.0.1", "pfx": "84.54.64.0/20",  "lat": 41.3120, "lon": 69.2780},
    {"name": "sarkor",  "id": 19, "label": "Sarkor Telecom",    "asn": 28910, "ip": "195.158.0.2", "pfx": "217.29.112.0/20", "lat": 41.3050, "lon": 69.2850},
    {"name": "beeline", "id": 20, "label": "Beeline (Unitel)",   "asn": 28490, "ip": "195.158.0.4", "pfx": "195.158.32.0/20", "lat": 41.3180, "lon": 69.2680},
    {"name": "eastel",  "id": 21, "label": "East Telecom",      "asn": 34770, "ip": "195.158.0.3", "pfx": "81.95.224.0/20",  "lat": 41.3000, "lon": 69.2900},
    {"name": "turon",   "id": 22, "label": "Turon Telecom",     "asn": 43197, "ip": "195.158.0.5", "pfx": "178.218.0.0/20", "lat": 41.3250, "lon": 69.2600},
    {"name": "comnet",  "id": 23, "label": "Comnet",            "asn": 42610, "ip": "195.158.0.6", "pfx": "185.8.212.0/22",  "lat": 41.2900, "lon": 69.2650},
    {"name": "tpsisp",  "id": 24, "label": "TPS (Buzton)",       "asn": 21034, "ip": "195.158.0.7", "pfx": "195.158.16.0/20", "lat": 41.3100, "lon": 69.2550},
    {"name": "uzinfoc", "id": 25, "label": "Uzinfocom (.UZ / RS)", "asn": 44030, "ip": "195.158.0.8", "pfx": "91.212.89.0/24",  "lat": 41.3030, "lon": 69.2700},
]

# 4. 4 International Border Gateways
BORDER_GATEWAY_DEFS = [
    {"name": "bgwsar", "id": 26, "label": "Border GW Saryagash (Kazakhstan)", "border": "Kazakhstan",   "asn": 9198,  "rid": "10.254.1.1", "lat": 41.4682, "lon": 69.1721},
    {"name": "bgwter", "id": 27, "label": "Border GW Termez (Afghanistan)",    "border": "Afghanistan",  "asn": 58344, "rid": "10.254.2.1", "lat": 37.2242, "lon": 67.2783},
    {"name": "bgwkhu", "id": 28, "label": "Border GW Khujand (Tajikistan)",    "border": "Tajikistan",   "asn": 64425, "rid": "10.254.3.1", "lat": 40.2826, "lon": 69.6222},
    {"name": "bgwdas", "id": 29, "label": "Border GW Dashoguz (Turkmenistan)", "border": "Turkmenistan", "asn": 20676, "rid": "10.254.4.1", "lat": 41.8363, "lon": 59.9666},
]

# 5. 16 Access OLTs & GPON optical distribution zones across districts
OLT_DEFS = [
    {"name": "oltyun1", "id": 30, "label": "OLT Yunusobod Zone 1",      "district": "Yunusobod",      "bng": "bngyun", "lat": 41.3690, "lon": 69.2900},
    {"name": "oltyun2", "id": 31, "label": "OLT Yunusobod Zone 2",      "district": "Yunusobod",      "bng": "bngyun", "lat": 41.3580, "lon": 69.2800},
    {"name": "oltchi1", "id": 32, "label": "OLT Chilonzor Zone 1",      "district": "Chilonzor",      "bng": "bngchi", "lat": 41.2780, "lon": 69.2020},
    {"name": "oltchi2", "id": 33, "label": "OLT Chilonzor Zone 2",      "district": "Chilonzor",      "bng": "bngchi", "lat": 41.2670, "lon": 69.2100},
    {"name": "oltmir1", "id": 34, "label": "OLT Mirzo Ulug'bek Zone 1", "district": "Mirzo Ulug'bek", "bng": "bngmir", "lat": 41.3320, "lon": 69.3380},
    {"name": "oltmir2", "id": 35, "label": "OLT Mirzo Ulug'bek Zone 2", "district": "Mirzo Ulug'bek", "bng": "bngmir", "lat": 41.3200, "lon": 69.3250},
    {"name": "oltyak1", "id": 36, "label": "OLT Yakkasaroy Zone 1",     "district": "Yakkasaroy",     "bng": "bngyak", "lat": 41.2880, "lon": 69.2530},
    {"name": "oltyak2", "id": 37, "label": "OLT Yakkasaroy Zone 2",     "district": "Yakkasaroy",     "bng": "bngyak", "lat": 41.2790, "lon": 69.2450},
    {"name": "oltsha1", "id": 38, "label": "OLT Shayxontohur Zone 1",   "district": "Shayxontohur",   "bng": "bngsha", "lat": 41.3240, "lon": 69.2480},
    {"name": "oltsha2", "id": 39, "label": "OLT Shayxontohur Zone 2",   "district": "Shayxontohur",   "bng": "bngsha", "lat": 41.3150, "lon": 69.2360},
    {"name": "oltolm1", "id": 40, "label": "OLT Olmazor Zone 1",        "district": "Olmazor",        "bng": "bngolm", "lat": 41.3540, "lon": 69.2250},
    {"name": "oltolm2", "id": 41, "label": "OLT Olmazor Zone 2",        "district": "Olmazor",        "bng": "bngolm", "lat": 41.3450, "lon": 69.2150},
    {"name": "oltmrb1", "id": 42, "label": "OLT Mirobod Zone 1",        "district": "Mirobod",        "bng": "bngmrb", "lat": 41.3020, "lon": 69.2810},
    {"name": "oltmrb2", "id": 43, "label": "OLT Mirobod Zone 2",        "district": "Mirobod",        "bng": "bngmrb", "lat": 41.2910, "lon": 69.2710},
    {"name": "oltser1", "id": 44, "label": "OLT Sergeli Zone 1",        "district": "Sergeli",        "bng": "bngser", "lat": 41.2290, "lon": 69.2290},
    {"name": "oltser2", "id": 45, "label": "OLT Sergeli Zone 2",        "district": "Sergeli",        "bng": "bngser", "lat": 41.2180, "lon": 69.2170},
]

# 6. End-User Customer Clusters (19 clusters to total exactly 64 nodes)
CUSTOMER_DEFS = [
    # Residential FTTH GPON Pools (8 districts)
    {"name": "resyun", "id": 46, "label": "Residential FTTH Yunusobod",      "category": "residential", "olt": "oltyun1", "ip": "178.218.1.10/24", "gw": "178.218.1.1", "lat": 41.3710, "lon": 69.2920},
    {"name": "reschi", "id": 47, "label": "Residential FTTH Chilonzor",      "category": "residential", "olt": "oltchi1", "ip": "178.218.2.10/24", "gw": "178.218.2.1", "lat": 41.2800, "lon": 69.2000},
    {"name": "resmir", "id": 48, "label": "Residential FTTH Mirzo Ulug'bek", "category": "residential", "olt": "oltmir1", "ip": "178.218.3.10/24", "gw": "178.218.3.1", "lat": 41.3340, "lon": 69.3400},
    {"name": "resyak", "id": 49, "label": "Residential FTTH Yakkasaroy",     "category": "residential", "olt": "oltyak1", "ip": "178.218.4.10/24", "gw": "178.218.4.1", "lat": 41.2900, "lon": 69.2550},
    {"name": "ressha", "id": 50, "label": "Residential FTTH Shayxontohur",   "category": "residential", "olt": "oltsha1", "ip": "178.218.5.10/24", "gw": "178.218.5.1", "lat": 41.3260, "lon": 69.2500},
    {"name": "resolm", "id": 51, "label": "Residential FTTH Olmazor",        "category": "residential", "olt": "oltolm1", "ip": "178.218.6.10/24", "gw": "178.218.6.1", "lat": 41.3560, "lon": 69.2270},
    {"name": "resmrb", "id": 52, "label": "Residential FTTH Mirobod",        "category": "residential", "olt": "oltmrb1", "ip": "178.218.7.10/24", "gw": "178.218.7.1", "lat": 41.3040, "lon": 69.2830},
    {"name": "resser", "id": 53, "label": "Residential FTTH Sergeli",        "category": "residential", "olt": "oltser1", "ip": "178.218.8.10/24", "gw": "178.218.8.1", "lat": 41.2310, "lon": 69.2310},

    # Enterprise Clusters (4)
    {"name": "entit",   "id": 54, "label": "IT Park Uzbekistan Enterprise", "category": "enterprise",  "olt": "oltmir2", "ip": "84.54.70.10/24",  "gw": "84.54.70.1",  "lat": 41.3390, "lon": 69.3450},
    {"name": "entmall", "id": 55, "label": "Tashkent City Business Mall",   "category": "enterprise",  "olt": "oltsha2", "ip": "84.54.71.10/24",  "gw": "84.54.71.1",  "lat": 41.3120, "lon": 69.2480},
    {"name": "entbiz",  "id": 56, "label": "International Business Center", "category": "enterprise",  "olt": "oltyun2", "ip": "84.54.72.10/24",  "gw": "84.54.72.1",  "lat": 41.3350, "lon": 69.2850},
    {"name": "entfact", "id": 57, "label": "Sergeli Industrial Zone",       "category": "enterprise",  "olt": "oltser2", "ip": "84.54.73.10/24",  "gw": "84.54.73.1",  "lat": 41.2150, "lon": 69.2100},

    # Banking & Financial Customers (4)
    {"name": "bnkcb",   "id": 58, "label": "Central Bank of Uzbekistan",    "category": "banking",     "olt": "oltmrb2", "ip": "195.158.5.10/24", "gw": "195.158.5.1", "lat": 41.3070, "lon": 69.2790},
    {"name": "bnknbu",  "id": 59, "label": "National Bank of Uzbekistan",   "category": "banking",     "olt": "oltyun2", "ip": "195.158.5.20/24", "gw": "195.158.5.1", "lat": 41.3410, "lon": 69.2830},
    {"name": "bnkqb",   "id": 60, "label": "Qishloq Qurilish Bank HQ",      "category": "banking",     "olt": "oltyak2", "ip": "195.158.5.30/24", "gw": "195.158.5.1", "lat": 41.2820, "lon": 69.2490},
    {"name": "bnkipo",  "id": 61, "label": "Ipoteka Bank Data Center",      "category": "banking",     "olt": "oltchi2", "ip": "195.158.5.40/24", "gw": "195.158.5.1", "lat": 41.2710, "lon": 69.2050},

    # Government & Academic Clusters (3)
    {"name": "govmin",  "id": 62, "label": "Ministry of Digital Tech DC",   "category": "government",  "olt": "oltmrb2", "ip": "91.212.89.10/24", "gw": "91.212.89.1", "lat": 41.3090, "lon": 69.2820},
    {"name": "govparl", "id": 63, "label": "Oliy Majlis (Parliament)",     "category": "government",  "olt": "oltsha2", "ip": "91.212.89.20/24", "gw": "91.212.89.1", "lat": 41.3140, "lon": 69.2430},
    {"name": "univtui", "id": 64, "label": "TUIT Telecommunications Univ", "category": "academic",    "olt": "oltyun2", "ip": "84.54.80.10/24",  "gw": "84.54.80.1",  "lat": 41.3450, "lon": 69.2870},
]


# ─────────────────────────────────────────────────────────────────────────────
# BUILDER FUNCTION
# ─────────────────────────────────────────────────────────────────────────────

def build_tashkent_metro_topology() -> Dict[str, Any]:
    """Generates the authentic 64-node Tashkent City Metropolitan & National Network."""
    devices: Dict[str, Dict[str, Any]] = {}
    links: Dict[str, Dict[str, Any]] = {}

    # Coordinate layout scaling helpers
    # Center around lat=41.31, lon=69.28
    def to_xy(lat: float, lon: float, scale: float = 3800.0) -> Dict[str, int]:
        cx, cy = 69.28, 41.31
        x = int(600 + (lon - cx) * scale)
        y = int(450 - (lat - cy) * scale)
        return {"x": max(40, min(1200, x)), "y": max(40, min(860, y))}

    # Port allocator per device
    port_counters: Dict[str, int] = {}
    def next_port(dev_name: str) -> int:
        p = port_counters.get(dev_name, 1)
        port_counters[dev_name] = p + 1
        return p

    # 1. Add 8 Core P-routers
    for cd in CORE_ROUTER_DEFS:
        name = cd["name"]
        xy = to_xy(cd["lat"], cd["lon"], scale=3200.0)
        devices[name] = {
            "id": cd["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": cd["label"],
            "role": "core_p_router",
            "geo": {"city": "tashkent", "district": cd["district"], "lat": cd["lat"], "lon": cd["lon"]},
            "config": {
                "daemons": ["zebra", "ospfd", "bgpd", "ldpd"],
                "interfaces": {
                    "lo": {"ip": f"{cd['rid']}/32"},
                },
                "ospf": {
                    "router_id": cd["rid"],
                    "areas": {"0.0.0.0": ["10.0.0.0/16", "10.28.0.0/16"]},
                },
                "bgp": {
                    "asn": cd["asn"],
                    "router_id": cd["rid"],
                    "networks": ["10.0.0.0/16", "84.54.0.0/16"],
                    "neighbors": [],
                },
                "routes": [],
            },
        }

    # 2. Add 8 BNG Edge Routers
    for bd in BNG_ROUTER_DEFS:
        name = bd["name"]
        xy = to_xy(bd["lat"], bd["lon"], scale=3200.0)
        devices[name] = {
            "id": bd["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": bd["label"],
            "role": "bng_edge_router",
            "geo": {"city": "tashkent", "district": bd["district"], "lat": bd["lat"], "lon": bd["lon"]},
            "config": {
                "daemons": ["zebra", "ospfd", "bgpd"],
                "interfaces": {
                    "lo": {"ip": f"{bd['rid']}/32"},
                },
                "ospf": {
                    "router_id": bd["rid"],
                    "areas": {"0.0.0.0": ["10.0.0.0/16", "10.100.0.0/16"]},
                },
                "bgp": {
                    "asn": bd["asn"],
                    "router_id": bd["rid"],
                    "networks": [f"178.218.{bd['id'] - 8}.0/24"],
                    "neighbors": [],
                },
                "routes": [],
            },
        }

    # 3. Add Tashkent-IX Peering Switch
    uz_xy = to_xy(UZIX_SWITCH_DEF["lat"], UZIX_SWITCH_DEF["lon"])
    devices["uzix"] = {
        "id": UZIX_SWITCH_DEF["id"],
        "type": "switch",
        "x": uz_xy["x"],
        "y": uz_xy["y"],
        "label": UZIX_SWITCH_DEF["label"],
        "role": "ixp_peering_fabric",
        "geo": {"city": "tashkent", "lat": UZIX_SWITCH_DEF["lat"], "lon": UZIX_SWITCH_DEF["lon"]},
        "config": {
            "mode": "standalone",
            "stp": True,
        },
    }

    # 4. Add 8 Uzbek ISPs
    for isp in UZBEK_ISP_DEFS:
        name = isp["name"]
        xy = to_xy(isp["lat"], isp["lon"])
        devices[name] = {
            "id": isp["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": isp["label"],
            "role": "isp_peering_router",
            "geo": {"city": "tashkent", "lat": isp["lat"], "lon": isp["lon"]},
            "config": {
                "daemons": ["zebra", "bgpd"],
                "interfaces": {},
                "bgp": {
                    "asn": isp["asn"],
                    "router_id": isp["ip"],
                    "networks": [isp["pfx"]],
                    "neighbors": [
                        # Peer with other ISPs over IXP LAN (195.158.0.0/24)
                        {"ip": other["ip"], "remote_as": other["asn"]}
                        for other in UZBEK_ISP_DEFS if other["name"] != name
                    ],
                },
                "routes": [],
            },
        }

    # 5. Add 4 International Border Gateways
    for bg in BORDER_GATEWAY_DEFS:
        name = bg["name"]
        xy = to_xy(bg["lat"], bg["lon"], scale=400.0)
        devices[name] = {
            "id": bg["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": bg["label"],
            "role": "border_gateway",
            "geo": {"border": bg["border"], "lat": bg["lat"], "lon": bg["lon"]},
            "config": {
                "daemons": ["zebra", "bgpd"],
                "interfaces": {
                    "lo": {"ip": f"{bg['rid']}/32"},
                },
                "bgp": {
                    "asn": bg["asn"],
                    "router_id": bg["rid"],
                    "networks": ["0.0.0.0/0"],
                    "neighbors": [],
                },
                "routes": [],
            },
        }

    # 6. Add 16 Access OLTs (Switches)
    for olt in OLT_DEFS:
        name = olt["name"]
        xy = to_xy(olt["lat"], olt["lon"])
        devices[name] = {
            "id": olt["id"],
            "type": "switch",
            "x": xy["x"],
            "y": xy["y"],
            "label": olt["label"],
            "role": "access_olt_gpon",
            "geo": {"city": "tashkent", "district": olt["district"], "lat": olt["lat"], "lon": olt["lon"]},
            "config": {
                "mode": "standalone",
            },
        }

    # 7. Add 19 End-User Customer Clusters
    for cust in CUSTOMER_DEFS:
        name = cust["name"]
        xy = to_xy(cust["lat"], cust["lon"])
        dev_type = "server" if cust["category"] in ("banking", "government") else "host"
        devices[name] = {
            "id": cust["id"],
            "type": dev_type,
            "x": xy["x"],
            "y": xy["y"],
            "label": cust["label"],
            "role": f"customer_{cust['category']}",
            "geo": {"city": "tashkent", "lat": cust["lat"], "lon": cust["lon"]},
            "config": {
                "interfaces": {},
                "gateway": cust["gw"],
            },
        }

    # ─────────────────────────────────────────────────────────────────────────
    # INTERCONNECT LINKS
    # ─────────────────────────────────────────────────────────────────────────
    link_idx = 1

    def add_link(dev_a: str, dev_b: str, bw: int, delay: str, medium: str = "wire", label: str = ""):
        nonlocal link_idx
        lid = f"lk_{link_idx:03d}"
        link_idx += 1
        p_a = next_port(dev_a)
        p_b = next_port(dev_b)
        links[lid] = {
            "a": {"dev": dev_a, "port": p_a},
            "b": {"dev": dev_b, "port": p_b},
            "params": {
                "bw": bw,
                "delay": delay,
                "jitter": "0ms",
                "loss": 0,
                "queue": 5000 if bw >= 10000 else 1000,
                "medium": medium,
                "label": label or f"{dev_a} <-> {dev_b}",
            },
        }
        return lid, p_a, p_b

    # A. Core DWDM 100G Ring (Ring + Cross chords)
    # Ring order: coreyun -> coremir -> coremrb -> coreser -> corechi -> coreyak -> coresha -> coreolm -> coreyun
    ring_pairs = [
        ("coreyun", "coremir", 10000, "1ms", "100G DWDM Yunusobod-Mirzo Ulugbek"),
        ("coremir", "coremrb", 10000, "1ms", "100G DWDM Mirzo Ulugbek-Mirobod"),
        ("coremrb", "coreser", 10000, "1ms", "100G DWDM Mirobod-Sergeli"),
        ("coreser", "corechi", 10000, "1ms", "100G DWDM Sergeli-Chilonzor"),
        ("corechi", "coreyak", 10000, "1ms", "100G DWDM Chilonzor-Yakkasaroy"),
        ("coreyak", "coresha", 10000, "1ms", "100G DWDM Yakkasaroy-Shayxontohur"),
        ("coresha", "coreolm", 10000, "1ms", "100G DWDM Shayxontohur-Olmazor"),
        ("coreolm", "coreyun", 10000, "1ms", "100G DWDM Olmazor-Yunusobod"),
        # Cross-ring chords for resilience:
        ("coresha", "coremrb", 10000, "1ms", "100G DWDM Central Cross Chord"),
        ("coreyun", "corechi", 10000, "1ms", "100G DWDM North-South Chord"),
    ]
    subnet_core = 1
    for da, db, bw, dly, lbl in ring_pairs:
        lid, pa, pb = add_link(da, db, bw, dly, label=lbl)
        if_a = f"{da}-eth{pa}"
        if_b = f"{db}-eth{pb}"
        ip_a = f"10.28.{subnet_core}.1/30"
        ip_b = f"10.28.{subnet_core}.2/30"
        devices[da]["config"]["interfaces"][if_a] = {"ip": ip_a}
        devices[db]["config"]["interfaces"][if_b] = {"ip": ip_b}
        # iBGP sessions between core ring
        devices[da]["config"]["bgp"]["neighbors"].append({"ip": f"10.28.{subnet_core}.2", "remote_as": 28513})
        devices[db]["config"]["bgp"]["neighbors"].append({"ip": f"10.28.{subnet_core}.1", "remote_as": 28513})
        subnet_core += 1

    # B. BNG to Core P-routers (40G Dual-Homed Uplinks)
    bng_core_map = [
        ("bngyun", "coreyun", "coreolm"),
        ("bngchi", "corechi", "coreser"),
        ("bngmir", "coremir", "coreyun"),
        ("bngyak", "coreyak", "corechi"),
        ("bngsha", "coresha", "coreyak"),
        ("bngolm", "coreolm", "coresha"),
        ("bngmrb", "coremrb", "coremir"),
        ("bngser", "coreser", "corechi"),
    ]
    subnet_bng = 100
    for bng, primary_core, secondary_core in bng_core_map:
        # Primary uplink
        lid, pb, pc = add_link(bng, primary_core, 10000, "1ms", label=f"40G Uplink {bng} -> {primary_core}")
        if_b = f"{bng}-eth{pb}"
        if_c = f"{primary_core}-eth{pc}"
        devices[bng]["config"]["interfaces"][if_b] = {"ip": f"10.28.{subnet_bng}.2/30"}
        devices[primary_core]["config"]["interfaces"][if_c] = {"ip": f"10.28.{subnet_bng}.1/30"}
        devices[bng]["config"]["bgp"]["neighbors"].append({"ip": f"10.28.{subnet_bng}.1", "remote_as": 28513})
        devices[primary_core]["config"]["bgp"]["neighbors"].append({"ip": f"10.28.{subnet_bng}.2", "remote_as": 28513})
        subnet_bng += 1

        # Backup uplink
        lid2, pb2, pc2 = add_link(bng, secondary_core, 10000, "1ms", label=f"40G Backup {bng} -> {secondary_core}")
        if_b2 = f"{bng}-eth{pb2}"
        if_c2 = f"{secondary_core}-eth{pc2}"
        devices[bng]["config"]["interfaces"][if_b2] = {"ip": f"10.28.{subnet_bng}.2/30"}
        devices[secondary_core]["config"]["interfaces"][if_c2] = {"ip": f"10.28.{subnet_bng}.1/30"}
        devices[bng]["config"]["bgp"]["neighbors"].append({"ip": f"10.28.{subnet_bng}.1", "remote_as": 28513})
        devices[secondary_core]["config"]["bgp"]["neighbors"].append({"ip": f"10.28.{subnet_bng}.2", "remote_as": 28513})
        subnet_bng += 1

    # C. Tashkent-IX (UzIX) Peering LAN Links (195.158.0.0/24)
    for isp in UZBEK_ISP_DEFS:
        name = isp["name"]
        lid, p_isp, p_sw = add_link(name, "uzix", 10000, "1ms", label=f"10G UzIX Peering: {name}")
        if_isp = f"{name}-eth{p_isp}"
        devices[name]["config"]["interfaces"][if_isp] = {"ip": f"{isp['ip']}/24"}

    # Connect UZTELECOM Core ring directly to UZTELECOM ISP Edge
    lid, pu_core, pu_isp = add_link("coremrb", "uztisp", 10000, "1ms", label="UZTELECOM National Core Trunk")
    devices["coremrb"]["config"]["interfaces"][f"coremrb-eth{pu_core}"] = {"ip": "10.28.200.1/30"}
    devices["uztisp"]["config"]["interfaces"][f"uztisp-eth{pu_isp}"] = {"ip": "10.28.200.2/30"}
    devices["coremrb"]["config"]["bgp"]["neighbors"].append({"ip": "10.28.200.2", "remote_as": 28513})
    devices["uztisp"]["config"]["bgp"]["neighbors"].append({"ip": "10.28.200.1", "remote_as": 28513})

    # D. International Border Gateway Links
    border_connects = [
        ("bgwsar", "coreyun", 10000, "1ms", 9198,  "10.254.1.2", "10.254.1.1", "100G Transit: Kazakhstan (Saryagash)"),
        ("bgwter", "coreser", 4000,  "4ms", 58344, "10.254.2.2", "10.254.2.1", "40G Gateway: Afghanistan (Termez)"),
        ("bgwkhu", "coreyak", 4000,  "2ms", 64425, "10.254.3.2", "10.254.3.1", "40G Gateway: Tajikistan (Khujand)"),
        ("bgwdas", "coreolm", 4000,  "7ms", 20676, "10.254.4.2", "10.254.4.1", "40G Gateway: Turkmenistan (Dashoguz)"),
    ]
    for bg_name, core_name, bw, dly, bg_asn, ip_core, ip_bg, lbl in border_connects:
        lid, p_bg, p_core = add_link(bg_name, core_name, bw, dly, label=lbl)
        devices[bg_name]["config"]["interfaces"][f"{bg_name}-eth{p_bg}"] = {"ip": f"{ip_bg}/30"}
        devices[core_name]["config"]["interfaces"][f"{core_name}-eth{p_core}"] = {"ip": f"{ip_core}/30"}
        devices[core_name]["config"]["bgp"]["neighbors"].append({"ip": ip_bg, "remote_as": bg_asn})
        devices[bg_name]["config"]["bgp"]["neighbors"].append({"ip": ip_core, "remote_as": 28513})

    # E. Access OLTs to BNGs (10G Optical Uplinks)
    for olt in OLT_DEFS:
        bng_name = olt["bng"]
        lid, p_olt, p_bng = add_link(olt["name"], bng_name, 10000, "1ms", label=f"10G GPON Uplink {olt['name']} -> {bng_name}")
        # BNG interface for subscriber access pool
        olt_num = olt["id"] - 29
        devices[bng_name]["config"]["interfaces"][f"{bng_name}-eth{p_bng}"] = {"ip": f"10.100.{olt_num}.1/24"}

    # F. End-User Customers to Access OLTs (1G / 2.5G GPON Drop)
    for cust in CUSTOMER_DEFS:
        olt_name = cust["olt"]
        lid, p_cust, p_olt = add_link(cust["name"], olt_name, 1000, "1ms", label=f"GPON Drop: {cust['name']}")
        devices[cust["name"]]["config"]["interfaces"][f"{cust['name']}-eth{p_cust}"] = {"ip": cust["ip"]}

    return {
        "version": 1,
        "name": "tashkent_metro_64",
        "notes": (
            "Authentic Tashkent City Metropolitan & National IP Backbone (64 Nodes):\n"
            "- 8 Core DWDM/MPLS P-routers (100G Tashkent Central Ring)\n"
            "- 8 BNG/BRAS Edge Routers (Broadband Network Gateways with dual-homing)\n"
            "- Tashkent-IX (UzIX) Peering Fabric (195.158.0.0/24)\n"
            "- 8 Uzbek ISPs (UZTELECOM, Sarkor, Beeline, East Telecom, Turon, Comnet, TPS, Uzinfocom)\n"
            "- 4 International Border Gateways (Kazakhstan, Afghanistan, Tajikistan, Turkmenistan)\n"
            "- 16 Access OLTs across Yunusobod, Chilonzor, Mirzo Ulugbek, Mirobod, Sergeli, etc.\n"
            "- 19 End-user customer clusters (FTTH pools, IT Park, Banks, Ministries, Universities)."
        ),
        "devices": devices,
        "links": links,
        "p4_programs": {},
        "controllers": {},
        "scenarios": {},
    }
