"""Tashkent City Metropolitan & National IP Backbone Topology (64 Nodes, 74 Links).

Authentic carrier-grade telecommunications topology of Tashkent metropolitan area:
- 8 Core DWDM/MPLS P-routers (Tashkent Central 100G Optical Ring)
- 8 BNG/BRAS Edge Routers (Broadband Network Gateways with dual-homing)
- Tashkent-IX (UzIX) Peering Switch & BIRD/FRR Route Server (195.158.0.0/24)
- 8 Uzbek ISPs with real ASNs (UZTELECOM, Sarkor, Beeline, East Telecom, Turon, Comnet, TPS, Uzinfocom)
- 4 International Border Gateways (Kazakhstan, Afghanistan, Tajikistan, Turkmenistan)
- 16 Access OLTs & GPON optical distribution zones across city districts
- 11 Districts metadata: Yunusobod, Olmazor, Shayxontohur, Uchtepa, Chilonzor, Yakkasaroy,
  Mirobod, Mirzo Ulug'bek, Sergeli, Yangihayot, Bektemir
- End-user customer clusters (Residential FTTH, Enterprise, Banking, Government)
"""

from typing import Any, Dict, List, Optional, Tuple
from lab.geo.physics import calculate_fiber_distance_and_delay, haversine_distance

# ─────────────────────────────────────────────────────────────────────────────
# 11 TASHKENT DISTRICTS METADATA & SPECS
# ─────────────────────────────────────────────────────────────────────────────

GPON_OLT_SPEC: Dict[str, Any] = {
    "standard": "ITU-T G.984 (GPON)",
    "vendor": "ZTE C300/C320 OLT",
    "pon_ports": 16,
    "split_ratio": 64,             # 1:64 passive optical splitter
    "subscribers_per_olt": 1024,   # 16 PON ports × 64 ONTs/subscribers
    "downstream_gbps": 2.488,      # ITU-T G.984.2 Class B+
    "upstream_gbps": 1.244,
    "wavelength_ds_nm": 1490,
    "wavelength_us_nm": 1310,
    "max_reach_km": 20.0,
}

DISTRICT_METADATA: Dict[str, Dict[str, Any]] = {
    "Yunusobod": {
        "name": "Yunusobod",
        "name_uz": "Yunusobod tumani",
        "lat": 41.3645,
        "lon": 69.2871,
        "area_km2": 36.8,
        "population": 310_000,
        "admin_center": "Yunusobod",
        "description": "Northern residential & diplomatic district; embassies, Yunusobod towers, Shahriston",
        "serving_bng": "bngyun",
        "backup_bng": "bngolm",
        "primary_core": "coreyun",
        "olt_allocation": {
            "olt_nodes": ["oltyun1", "oltyun2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.64.0.0/14",      # RFC 6598 Shared Address Space
            "public_ipv4_pool": "84.54.64.0/21", # 2048 public IPv4 addresses
            "bras_sessions_capacity": 8192,
            "cgnat_rfc6598": True,
        },
    },
    "Olmazor": {
        "name": "Olmazor",
        "name_uz": "Olmazor tumani",
        "lat": 41.3512,
        "lon": 69.2198,
        "area_km2": 29.4,
        "population": 265_000,
        "admin_center": "Olmazor",
        "description": "North-west residential district; Olmazor bazaar, dense FTTH coverage, student town",
        "serving_bng": "bngolm",
        "backup_bng": "bngsha",
        "primary_core": "coreolm",
        "olt_allocation": {
            "olt_nodes": ["oltolm1", "oltolm2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.68.0.0/14",
            "public_ipv4_pool": "84.54.72.0/21",
            "bras_sessions_capacity": 8192,
            "cgnat_rfc6598": True,
        },
    },
    "Shayxontohur": {
        "name": "Shayxontohur",
        "name_uz": "Shayxontohur tumani",
        "lat": 41.3211,
        "lon": 69.2410,
        "area_km2": 18.2,
        "population": 180_000,
        "admin_center": "Chorsu / Shayxontohur",
        "description": "Central-north historic old city; Chorsu bazaar, Kukeldash Madrasah, commercial hub",
        "serving_bng": "bngsha",
        "backup_bng": "bngyak",
        "primary_core": "coresha",
        "olt_allocation": {
            "olt_nodes": ["oltsha1", "oltsha2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.72.0.0/14",
            "public_ipv4_pool": "84.54.80.0/21",
            "bras_sessions_capacity": 6144,
            "cgnat_rfc6598": True,
        },
    },
    "Uchtepa": {
        "name": "Uchtepa",
        "name_uz": "Uchtepa tumani",
        "lat": 41.3100,
        "lon": 69.1920,
        "area_km2": 25.7,
        "population": 210_000,
        "admin_center": "Uchtepa",
        "description": "West residential district; Uchtepa massif, light industry, transit corridor to Samarkand road",
        "serving_bng": "bngolm",
        "backup_bng": "bngchi",
        "primary_core": "coreolm",
        "olt_allocation": {
            "olt_nodes": ["oltolm2"],   # Served via Olmazor Zone 2 optical hub
            "olt_count": 1,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 16,
            "total_subscriber_capacity": 1024,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.76.0.0/14",
            "public_ipv4_pool": "84.54.88.0/21",
            "bras_sessions_capacity": 6144,
            "cgnat_rfc6598": True,
        },
    },
    "Chilonzor": {
        "name": "Chilonzor",
        "name_uz": "Chilonzor tumani",
        "lat": 41.2721,
        "lon": 69.2045,
        "area_km2": 36.2,
        "population": 325_000,
        "admin_center": "Chilonzor",
        "description": "South-west premier residential district; Chilonzor metro line, Sobir Rahimov, Bunyodkor avenue",
        "serving_bng": "bngchi",
        "backup_bng": "bngser",
        "primary_core": "corechi",
        "olt_allocation": {
            "olt_nodes": ["oltchi1", "oltchi2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.80.0.0/14",
            "public_ipv4_pool": "84.54.96.0/21",
            "bras_sessions_capacity": 10240,
            "cgnat_rfc6598": True,
        },
    },
    "Yakkasaroy": {
        "name": "Yakkasaroy",
        "name_uz": "Yakkasaroy tumani",
        "lat": 41.2825,
        "lon": 69.2512,
        "area_km2": 11.4,
        "population": 115_000,
        "admin_center": "Yakkasaroy / Shota Rustaveli",
        "description": "Central residential and cultural district; National Bank, Hamza park, dense fiber FTTH",
        "serving_bng": "bngyak",
        "backup_bng": "bngchi",
        "primary_core": "coreyak",
        "olt_allocation": {
            "olt_nodes": ["oltyak1", "oltyak2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.84.0.0/14",
            "public_ipv4_pool": "84.54.104.0/21",
            "bras_sessions_capacity": 4096,
            "cgnat_rfc6598": True,
        },
    },
    "Mirobod": {
        "name": "Mirobod",
        "name_uz": "Mirobod tumani",
        "lat": 41.2989,
        "lon": 69.2780,
        "area_km2": 14.8,
        "population": 135_000,
        "admin_center": "Mirobod / Amir Temur",
        "description": "Central business & banking district; Central Bank, Tashkent-IX exchange, ministries",
        "serving_bng": "bngmrb",
        "backup_bng": "bngmir",
        "primary_core": "coremrb",
        "olt_allocation": {
            "olt_nodes": ["oltmrb1", "oltmrb2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.88.0.0/14",
            "public_ipv4_pool": "84.54.112.0/21",
            "bras_sessions_capacity": 4096,
            "cgnat_rfc6598": True,
        },
    },
    "Mirzo Ulug'bek": {
        "name": "Mirzo Ulug'bek",
        "name_uz": "Mirzo Ulug'bek tumani",
        "lat": 41.3283,
        "lon": 69.3344,
        "area_km2": 56.7,
        "population": 295_000,
        "admin_center": "Buyuk Ipak Yo'li / Akademgorodok",
        "description": "East high-tech & academic district; IT Park Uzbekistan, Academy of Sciences, Kiberlimni",
        "serving_bng": "bngmir",
        "backup_bng": "bngyun",
        "primary_core": "coremir",
        "olt_allocation": {
            "olt_nodes": ["oltmir1", "oltmir2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.92.0.0/14",
            "public_ipv4_pool": "84.54.120.0/21",
            "bras_sessions_capacity": 8192,
            "cgnat_rfc6598": True,
        },
    },
    "Sergeli": {
        "name": "Sergeli",
        "name_uz": "Sergeli tumani",
        "lat": 41.2234,
        "lon": 69.2215,
        "area_km2": 65.3,
        "population": 190_000,
        "admin_center": "Sergeli",
        "description": "South industrial and rapidly expanding residential district; Sergeli industrial park, elevated metro",
        "serving_bng": "bngser",
        "backup_bng": "bngchi",
        "primary_core": "coreser",
        "olt_allocation": {
            "olt_nodes": ["oltser1", "oltser2"],
            "olt_count": 2,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 32,
            "total_subscriber_capacity": 2048,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.96.0.0/14",
            "public_ipv4_pool": "84.54.128.0/21",
            "bras_sessions_capacity": 6144,
            "cgnat_rfc6598": True,
        },
    },
    "Yangihayot": {
        "name": "Yangihayot",
        "name_uz": "Yangihayot tumani",
        "lat": 41.2460,
        "lon": 69.1700,
        "area_km2": 48.5,
        "population": 145_000,
        "admin_center": "Yangihayot",
        "description": "South-west newly established district (2020); modern multi-storey massifs, industrial innovation cluster",
        "serving_bng": "bngser",
        "backup_bng": "bngchi",
        "primary_core": "coreser",
        "olt_allocation": {
            "olt_nodes": ["oltser2"],   # Served via Sergeli Zone 2 optical hub
            "olt_count": 1,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 16,
            "total_subscriber_capacity": 1024,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.100.0.0/14",
            "public_ipv4_pool": "84.54.136.0/21",
            "bras_sessions_capacity": 4096,
            "cgnat_rfc6598": True,
        },
    },
    "Bektemir": {
        "name": "Bektemir",
        "name_uz": "Bektemir tumani",
        "lat": 41.2680,
        "lon": 69.3540,
        "area_km2": 23.9,
        "population": 85_000,
        "admin_center": "Bektemir",
        "description": "East riverside district; Chirchiq riverside, food processing enterprises, regional logistics terminals",
        "serving_bng": "bngmrb",
        "backup_bng": "bngmir",
        "primary_core": "coremrb",
        "olt_allocation": {
            "olt_nodes": ["oltmrb2"],   # Served via Mirobod Zone 2 optical hub
            "olt_count": 1,
            "pon_ports_per_olt": 16,
            "subscribers_per_olt": 1024,
            "total_pon_ports": 16,
            "total_subscriber_capacity": 1024,
            "split_ratio": "1:64",
        },
        "bng_edge_pools": {
            "cgnat_pool": "100.104.0.0/14",
            "public_ipv4_pool": "84.54.144.0/21",
            "bras_sessions_capacity": 2048,
            "cgnat_rfc6598": True,
        },
    },
}

# ─────────────────────────────────────────────────────────────────────────────
# NODE DEFINITIONS & METADATA (64 Nodes)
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

# 2. 8 BNG/BRAS Edge Routers (dual-homed into core ring)
BNG_ROUTER_DEFS = [
    {"name": "bngyun",  "id": 9,  "label": "BNG Yunusobod",      "district": "Yunusobod",      "lat": 41.3610, "lon": 69.2840, "asn": 28513, "rid": "10.0.1.1",
     "cgnat_pool": "100.64.0.0/14",  "public_pool": "84.54.64.0/21",  "bras_sessions": 8192,  "served_districts": ["Yunusobod"]},
    {"name": "bngchi",  "id": 10, "label": "BNG Chilonzor",      "district": "Chilonzor",      "lat": 41.2750, "lon": 69.2080, "asn": 28513, "rid": "10.0.1.2",
     "cgnat_pool": "100.80.0.0/14",  "public_pool": "84.54.96.0/21",  "bras_sessions": 10240, "served_districts": ["Chilonzor"]},
    {"name": "bngmir",  "id": 11, "label": "BNG Mirzo Ulug'bek", "district": "Mirzo Ulug'bek", "lat": 41.3250, "lon": 69.3300, "asn": 28513, "rid": "10.0.1.3",
     "cgnat_pool": "100.92.0.0/14",  "public_pool": "84.54.120.0/21", "bras_sessions": 8192,  "served_districts": ["Mirzo Ulug'bek"]},
    {"name": "bngyak",  "id": 12, "label": "BNG Yakkasaroy",     "district": "Yakkasaroy",     "lat": 41.2850, "lon": 69.2480, "asn": 28513, "rid": "10.0.1.4",
     "cgnat_pool": "100.84.0.0/14",  "public_pool": "84.54.104.0/21", "bras_sessions": 4096,  "served_districts": ["Yakkasaroy"]},
    {"name": "bngsha",  "id": 13, "label": "BNG Shayxontohur",   "district": "Shayxontohur",   "lat": 41.3180, "lon": 69.2440, "asn": 28513, "rid": "10.0.1.5",
     "cgnat_pool": "100.72.0.0/14",  "public_pool": "84.54.80.0/21",  "bras_sessions": 6144,  "served_districts": ["Shayxontohur"]},
    {"name": "bngolm",  "id": 14, "label": "BNG Olmazor",        "district": "Olmazor",        "lat": 41.3480, "lon": 69.2220, "asn": 28513, "rid": "10.0.1.6",
     "cgnat_pool": "100.68.0.0/14",  "public_pool": "84.54.72.0/21",  "bras_sessions": 8192,  "served_districts": ["Olmazor", "Uchtepa"]},
    {"name": "bngmrb",  "id": 15, "label": "BNG Mirobod",        "district": "Mirobod",        "lat": 41.2950, "lon": 69.2740, "asn": 28513, "rid": "10.0.1.7",
     "cgnat_pool": "100.88.0.0/14",  "public_pool": "84.54.112.0/21", "bras_sessions": 4096,  "served_districts": ["Mirobod", "Bektemir"]},
    {"name": "bngser",  "id": 16, "label": "BNG Sergeli",        "district": "Sergeli",        "lat": 41.2260, "lon": 69.2250, "asn": 28513, "rid": "10.0.1.8",
     "cgnat_pool": "100.96.0.0/14",  "public_pool": "84.54.128.0/21", "bras_sessions": 6144,  "served_districts": ["Sergeli", "Yangihayot"]},
]

# 3. Tashkent-IX (UzIX) Peering Switch & BIRD Route Server
UZIX_SWITCH_DEF = {
    "name": "uzix",
    "id": 17,
    "label": "Tashkent-IX Peering Switch (UzIX)",
    "lat": 41.3111,
    "lon": 69.2797,
    "peering_lan": "195.158.0.0/24",
    "route_server_ip": "195.158.0.253",
    "location": "Uzinfocom Data Center, Amir Temur avenue, Tashkent",
}

# 4. 8 Uzbek ISPs with real ASNs & authentic BGP configurations on UzIX (195.158.0.0/24)
UZBEK_ISP_DEFS = [
    {
        "name": "uztisp",  "id": 18, "label": "UZTELECOM Edge",
        "org": "O'zbektelekom AK (National Operator)",
        "asn": 28513, "ip": "195.158.0.1", "pfx": "84.54.64.0/20",
        "extra_prefixes": ["213.230.64.0/18", "84.54.0.0/16"],
        "lat": 41.3120, "lon": 69.2780,
        "max_prefixes": 500, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "sarkor",  "id": 19, "label": "Sarkor Telecom",
        "org": "Sarkor Telecom JV",
        "asn": 28910, "ip": "195.158.0.2", "pfx": "217.29.112.0/20",
        "extra_prefixes": ["217.29.96.0/19"],
        "lat": 41.3050, "lon": 69.2850,
        "max_prefixes": 100, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "eastel",  "id": 21, "label": "East Telecom",
        "org": "East Telecom Ltd",
        "asn": 34770, "ip": "195.158.0.3", "pfx": "81.95.224.0/20",
        "extra_prefixes": ["185.231.72.0/22"],
        "lat": 41.3000, "lon": 69.2900,
        "max_prefixes": 80, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "beeline", "id": 20, "label": "Beeline (Unitel)",
        "org": "Unitel LLC (Beeline brand)",
        "asn": 28490, "ip": "195.158.0.4", "pfx": "195.158.32.0/20",
        "extra_prefixes": ["213.230.128.0/18"],
        "lat": 41.3180, "lon": 69.2680,
        "max_prefixes": 150, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "turon",   "id": 22, "label": "Turon Telecom",
        "org": "Turon Telecom (NMC LLC)",
        "asn": 43197, "ip": "195.158.0.5", "pfx": "178.218.0.0/20",
        "extra_prefixes": ["178.218.16.0/22"],
        "lat": 41.3250, "lon": 69.2600,
        "max_prefixes": 60, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "comnet",  "id": 23, "label": "Comnet",
        "org": "Comnet LLC",
        "asn": 42610, "ip": "195.158.0.6", "pfx": "185.8.212.0/22",
        "extra_prefixes": ["91.185.176.0/21"],
        "lat": 41.2900, "lon": 69.2650,
        "max_prefixes": 50, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "tpsisp",  "id": 24, "label": "TPS (Buzton)",
        "org": "TPS Internet / Buzton JV",
        "asn": 21034, "ip": "195.158.0.7", "pfx": "195.158.16.0/20",
        "extra_prefixes": ["109.73.0.0/19"],
        "lat": 41.3100, "lon": 69.2550,
        "max_prefixes": 60, "rs_client": True,
        "peering_policy": "Open",
    },
    {
        "name": "uzinfoc", "id": 25, "label": "Uzinfocom (.UZ / RS)",
        "org": "Uzinfocom SUE (CCTLD .UZ administrator)",
        "asn": 44030, "ip": "195.158.0.8", "pfx": "91.212.89.0/24",
        "extra_prefixes": ["195.158.0.0/24"],
        "lat": 41.3030, "lon": 69.2700,
        "max_prefixes": 1000, "rs_client": False, "route_server": True,
        "peering_policy": "Open",
    },
]

# 5. 4 International Border Gateways with realistic transit capacity and BGP session details
BORDER_GATEWAY_DEFS = [
    {
        "name": "bgwsar", "id": 26, "label": "Border GW Saryagash (Kazakhstan)",
        "border": "Kazakhstan", "city": "Saryagash",
        "asn": 9198, "neighbor_asn": 9198, "rid": "10.254.1.1",
        "lat": 41.4682, "lon": 69.1721,
        "transit_capacity_gbps": 100,
        "link_type": "DWDM 100G OTU4",
        "transit_provider": "Kazakhtelecom AS9198",
        "physical_crossing": "Gisht Kuprik / Chernyaevka border crossing",
        "fiber_route": "Tashkent Central Ring -> Chirchiq -> Saryagash -> Shymkent",
        "bgp_session": {
            "local_ip": "10.254.1.1",
            "remote_ip": "10.254.1.2",
            "peer_asn": 9198,
            "keepalive": 10,
            "hold_time": 30,
            "bfd": True,
            "md5_password": True,
            "route_map_in": "RM-IN-KAZAKH-TRANSIT",
            "route_map_out": "RM-OUT-UZB-ANNOUNCE",
        },
    },
    {
        "name": "bgwter", "id": 27, "label": "Border GW Termez (Afghanistan)",
        "border": "Afghanistan", "city": "Termez / Hairatan",
        "asn": 58344, "neighbor_asn": 58344, "rid": "10.254.2.1",
        "lat": 37.2242, "lon": 67.2783,
        "transit_capacity_gbps": 40,
        "link_type": "DWDM 40G OTU3",
        "transit_provider": "Afghan Telecom AS58344",
        "physical_crossing": "Friendship Bridge (Termez-Hairatan)",
        "fiber_route": "Tashkent Central Ring -> Karshi -> Termez -> Hairatan (AFG)",
        "bgp_session": {
            "local_ip": "10.254.2.1",
            "remote_ip": "10.254.2.2",
            "peer_asn": 58344,
            "keepalive": 30,
            "hold_time": 90,
            "bfd": True,
            "md5_password": True,
            "route_map_in": "RM-IN-AFGHAN-GATEWAY",
            "route_map_out": "RM-OUT-UZB-ANNOUNCE",
        },
    },
    {
        "name": "bgwkhu", "id": 28, "label": "Border GW Khujand (Tajikistan)",
        "border": "Tajikistan", "city": "Khujand",
        "asn": 64425, "neighbor_asn": 64425, "rid": "10.254.3.1",
        "lat": 40.2826, "lon": 69.6222,
        "transit_capacity_gbps": 40,
        "link_type": "DWDM 40G OTU3",
        "transit_provider": "Tajik Telecom AS64425",
        "physical_crossing": "Oybek border crossing",
        "fiber_route": "Tashkent Central Ring -> Bektemir -> Oybek -> Khujand -> Dushanbe",
        "bgp_session": {
            "local_ip": "10.254.3.1",
            "remote_ip": "10.254.3.2",
            "peer_asn": 64425,
            "keepalive": 30,
            "hold_time": 90,
            "bfd": True,
            "md5_password": True,
            "route_map_in": "RM-IN-TAJIK-GATEWAY",
            "route_map_out": "RM-OUT-UZB-ANNOUNCE",
        },
    },
    {
        "name": "bgwdas", "id": 29, "label": "Border GW Dashoguz (Turkmenistan)",
        "border": "Turkmenistan", "city": "Dashoguz",
        "asn": 20676, "neighbor_asn": 20676, "rid": "10.254.4.1",
        "lat": 41.8363, "lon": 59.9666,
        "transit_capacity_gbps": 40,
        "link_type": "DWDM 40G OTU3",
        "transit_provider": "Turkmentelecom AS20676",
        "physical_crossing": "Shavat border crossing",
        "fiber_route": "Tashkent Central Ring -> Samarkand -> Bukhara -> Turkmenabat -> Dashoguz",
        "bgp_session": {
            "local_ip": "10.254.4.1",
            "remote_ip": "10.254.4.2",
            "peer_asn": 20676,
            "keepalive": 30,
            "hold_time": 90,
            "bfd": True,
            "md5_password": True,
            "route_map_in": "RM-IN-TURKMEN-GATEWAY",
            "route_map_out": "RM-OUT-UZB-ANNOUNCE",
        },
    },
]

# 6. 16 Access OLTs & GPON optical distribution zones across city districts
#    Each OLT: 16 PON ports, 1:64 split ratio, 1024 subscriber capacity
OLT_DEFS = [
    {"name": "oltyun1", "id": 30, "label": "OLT Yunusobod Zone 1",      "district": "Yunusobod",      "bng": "bngyun", "lat": 41.3690, "lon": 69.2900, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltyun2", "id": 31, "label": "OLT Yunusobod Zone 2",      "district": "Yunusobod",      "bng": "bngyun", "lat": 41.3580, "lon": 69.2800, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltchi1", "id": 32, "label": "OLT Chilonzor Zone 1",      "district": "Chilonzor",      "bng": "bngchi", "lat": 41.2780, "lon": 69.2020, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltchi2", "id": 33, "label": "OLT Chilonzor Zone 2",      "district": "Chilonzor",      "bng": "bngchi", "lat": 41.2670, "lon": 69.2100, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltmir1", "id": 34, "label": "OLT Mirzo Ulug'bek Zone 1", "district": "Mirzo Ulug'bek", "bng": "bngmir", "lat": 41.3320, "lon": 69.3380, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltmir2", "id": 35, "label": "OLT Mirzo Ulug'bek Zone 2", "district": "Mirzo Ulug'bek", "bng": "bngmir", "lat": 41.3200, "lon": 69.3250, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltyak1", "id": 36, "label": "OLT Yakkasaroy Zone 1",     "district": "Yakkasaroy",     "bng": "bngyak", "lat": 41.2880, "lon": 69.2530, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltyak2", "id": 37, "label": "OLT Yakkasaroy Zone 2",     "district": "Yakkasaroy",     "bng": "bngyak", "lat": 41.2790, "lon": 69.2450, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltsha1", "id": 38, "label": "OLT Shayxontohur Zone 1",   "district": "Shayxontohur",   "bng": "bngsha", "lat": 41.3240, "lon": 69.2480, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltsha2", "id": 39, "label": "OLT Shayxontohur Zone 2",   "district": "Shayxontohur",   "bng": "bngsha", "lat": 41.3150, "lon": 69.2360, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltolm1", "id": 40, "label": "OLT Olmazor Zone 1",        "district": "Olmazor",        "bng": "bngolm", "lat": 41.3540, "lon": 69.2250, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltolm2", "id": 41, "label": "OLT Olmazor Zone 2",        "district": "Olmazor",        "bng": "bngolm", "lat": 41.3450, "lon": 69.2150, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltmrb1", "id": 42, "label": "OLT Mirobod Zone 1",        "district": "Mirobod",        "bng": "bngmrb", "lat": 41.3020, "lon": 69.2810, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltmrb2", "id": 43, "label": "OLT Mirobod Zone 2",        "district": "Mirobod",        "bng": "bngmrb", "lat": 41.2910, "lon": 69.2710, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltser1", "id": 44, "label": "OLT Sergeli Zone 1",        "district": "Sergeli",        "bng": "bngser", "lat": 41.2290, "lon": 69.2290, "pon_ports": 16, "subscribers": 1024},
    {"name": "oltser2", "id": 45, "label": "OLT Sergeli Zone 2",        "district": "Sergeli",        "bng": "bngser", "lat": 41.2180, "lon": 69.2170, "pon_ports": 16, "subscribers": 1024},
]

# 7. End-User Customer Clusters (19 clusters to total exactly 64 nodes)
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
    """Generates the authentic 64-node, 74-link Tashkent City Metropolitan & National Network."""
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

    # 1. Add 8 Core P-routers (Tashkent Central 100G Optical Ring)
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

    # 2. Add 8 BNG Edge Routers with CGNAT & BRAS subscriber pools
    for bd in BNG_ROUTER_DEFS:
        name = bd["name"]
        xy = to_xy(bd["lat"], bd["lon"], scale=3200.0)
        cgnat_pool = bd.get("cgnat_pool", "100.64.0.0/14")
        public_pool = bd.get("public_pool", f"178.218.{bd['id'] - 8}.0/24")
        bras_sessions = bd.get("bras_sessions", 8192)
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
                    "networks": [f"178.218.{bd['id'] - 8}.0/24", public_pool],
                    "neighbors": [],
                },
                "cgnat": {
                    "pool": cgnat_pool,
                    "outside_pool": public_pool,
                    "max_translations": bras_sessions * 2,
                    "protocol": "NAT44",
                    "rfc6598": True,
                },
                "bras": {
                    "max_sessions": bras_sessions,
                    "pppoe_enabled": True,
                    "dhcp_enabled": True,
                    "radius_server": "10.0.100.1",
                    "served_districts": bd.get("served_districts", [bd["district"]]),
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
            "peering_lan": UZIX_SWITCH_DEF["peering_lan"],
            "route_server_ip": UZIX_SWITCH_DEF["route_server_ip"],
            "location": UZIX_SWITCH_DEF["location"],
        },
    }

    # 4. Add 8 Uzbek ISPs with authentic BGP peering configs on UzIX
    for isp in UZBEK_ISP_DEFS:
        name = isp["name"]
        xy = to_xy(isp["lat"], isp["lon"])

        # Bilateral peering sessions with other ISPs
        bgp_neighbors = []
        for other in UZBEK_ISP_DEFS:
            if other["name"] == name:
                continue
            bgp_neighbors.append({
                "ip": other["ip"],
                "remote_as": other["asn"],
                "description": f"UzIX bilateral peer: {other['label']}",
                "soft_reconfiguration_inbound": True,
                "send_community": "both",
                "max_prefixes": other.get("max_prefixes", 500),
                "route_map_in": f"RM-IX-IN-AS{other['asn']}",
                "route_map_out": f"RM-IX-OUT-AS{isp['asn']}",
            })

        # Multilateral session to UzIX Route Server (195.158.0.253, AS44030 Uzinfocom)
        if isp.get("rs_client", True):
            bgp_neighbors.append({
                "ip": UZIX_SWITCH_DEF["route_server_ip"],
                "remote_as": 44030,
                "description": "UzIX Route Server (Uzinfocom BIRD2)",
                "soft_reconfiguration_inbound": True,
                "send_community": "both",
                "max_prefixes": 1000,
                "route_map_in": "RM-RS-IN",
                "route_map_out": f"RM-RS-OUT-AS{isp['asn']}",
            })

        announced_networks = [isp["pfx"]] + isp.get("extra_prefixes", [])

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
                    "networks": announced_networks,
                    "neighbors": bgp_neighbors,
                    "multihop_ttl": 2,
                },
                "isp_meta": {
                    "org": isp.get("org", ""),
                    "peering_policy": isp.get("peering_policy", "Open"),
                    "max_prefixes": isp.get("max_prefixes", 500),
                    "rs_client": isp.get("rs_client", True),
                    "route_server": isp.get("route_server", False),
                },
                "routes": [],
            },
        }

    # 5. Add 4 International Border Gateways
    for bg in BORDER_GATEWAY_DEFS:
        name = bg["name"]
        xy = to_xy(bg["lat"], bg["lon"], scale=400.0)
        session_info = bg.get("bgp_session", {})
        devices[name] = {
            "id": bg["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": bg["label"],
            "role": "border_gateway",
            "geo": {"border": bg["border"], "city": bg.get("city", ""), "lat": bg["lat"], "lon": bg["lon"]},
            "config": {
                "daemons": ["zebra", "bgpd", "bfdd"],
                "interfaces": {
                    "lo": {"ip": f"{bg['rid']}/32"},
                },
                "bgp": {
                    "asn": bg["asn"],
                    "router_id": bg["rid"],
                    "networks": ["0.0.0.0/0", "84.54.0.0/16"],
                    "neighbors": [],
                    "transit_session": session_info,
                },
                "transit_meta": {
                    "border": bg["border"],
                    "city": bg.get("city", ""),
                    "transit_capacity_gbps": bg.get("transit_capacity_gbps", 40),
                    "link_type": bg.get("link_type", "DWDM"),
                    "transit_provider": bg.get("transit_provider", ""),
                    "physical_crossing": bg.get("physical_crossing", ""),
                    "fiber_route": bg.get("fiber_route", ""),
                },
                "routes": [],
            },
        }

    # 6. Add 16 Access OLTs (Switches) with GPON specification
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
                "gpon": {
                    **GPON_OLT_SPEC,
                    "district": olt["district"],
                    "bng": olt["bng"],
                    "pon_ports": olt.get("pon_ports", 16),
                    "subscribers_per_olt": olt.get("subscribers", 1024),
                },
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
    # INTERCONNECT LINKS (74 Links)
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

    # A. Core DWDM 100G Ring (Ring + Cross chords) -> 10 Links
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

    # B. BNG to Core P-routers (40G Dual-Homed Uplinks) -> 16 Links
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

    # C. Tashkent-IX (UzIX) Peering LAN Links (195.158.0.0/24) -> 8 Links
    for isp in UZBEK_ISP_DEFS:
        name = isp["name"]
        lid, p_isp, p_sw = add_link(name, "uzix", 10000, "1ms", label=f"10G UzIX Peering: {name}")
        if_isp = f"{name}-eth{p_isp}"
        devices[name]["config"]["interfaces"][if_isp] = {"ip": f"{isp['ip']}/24"}

    # Connect UZTELECOM Core ring directly to UZTELECOM ISP Edge -> 1 Link
    lid, pu_core, pu_isp = add_link("coremrb", "uztisp", 10000, "1ms", label="UZTELECOM National Core Trunk")
    devices["coremrb"]["config"]["interfaces"][f"coremrb-eth{pu_core}"] = {"ip": "10.28.200.1/30"}
    devices["uztisp"]["config"]["interfaces"][f"uztisp-eth{pu_isp}"] = {"ip": "10.28.200.2/30"}
    devices["coremrb"]["config"]["bgp"]["neighbors"].append({"ip": "10.28.200.2", "remote_as": 28513})
    devices["uztisp"]["config"]["bgp"]["neighbors"].append({"ip": "10.28.200.1", "remote_as": 28513})

    # D. International Border Gateway Links -> 4 Links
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

    # E. Access OLTs to BNGs (10G Optical Uplinks) -> 16 Links
    for olt in OLT_DEFS:
        bng_name = olt["bng"]
        lid, p_olt, p_bng = add_link(olt["name"], bng_name, 10000, "1ms", label=f"10G GPON Uplink {olt['name']} -> {bng_name}")
        # BNG interface for subscriber access pool
        olt_num = olt["id"] - 29
        devices[bng_name]["config"]["interfaces"][f"{bng_name}-eth{p_bng}"] = {"ip": f"10.100.{olt_num}.1/24"}

    # F. End-User Customers to Access OLTs (1G / 2.5G GPON Drop) -> 19 Links
    for cust in CUSTOMER_DEFS:
        olt_name = cust["olt"]
        lid, p_cust, p_olt = add_link(cust["name"], olt_name, 1000, "1ms", label=f"GPON Drop: {cust['name']}")
        devices[cust["name"]]["config"]["interfaces"][f"{cust['name']}-eth{p_cust}"] = {"ip": cust["ip"]}

    return {
        "version": 1,
        "name": "tashkent_metro_64",
        "notes": (
            "Authentic Tashkent City Metropolitan & National IP Backbone (64 Nodes, 74 Links):\n"
            "- 8 Core DWDM/MPLS P-routers (100G Tashkent Central Ring)\n"
            "- 8 BNG/BRAS Edge Routers (Broadband Network Gateways with dual-homing, CGNAT 100.64.0.0/10)\n"
            "- Tashkent-IX (UzIX) Peering Fabric (195.158.0.0/24) with BIRD Route Server (195.158.0.253)\n"
            "- 8 Uzbek ISPs (UZTELECOM, Sarkor, Beeline, East Telecom, Turon, Comnet, TPS, Uzinfocom)\n"
            "- 4 International Border Gateways (Kazakhstan 100G, Afghanistan 40G, Tajikistan 40G, Turkmenistan 40G)\n"
            "- 16 Access OLTs across Yunusobod, Chilonzor, Mirzo Ulugbek, Mirobod, Sergeli, Olmazor, Shayxontohur, Yakkasaroy\n"
            "- 11 Districts metadata: Yunusobod, Olmazor, Shayxontohur, Uchtepa, Chilonzor, Yakkasaroy, Mirobod, Mirzo Ulug'bek, Sergeli, Yangihayot, Bektemir\n"
            "- 19 End-user customer clusters (FTTH pools, IT Park, Banks, Ministries, Universities)."
        ),
        "devices": devices,
        "links": links,
        "district_meta": DISTRICT_METADATA,
        "gpon_spec": GPON_OLT_SPEC,
        "p4_programs": {},
        "controllers": {},
        "scenarios": {},
    }


# ─────────────────────────────────────────────────────────────────────────────
# HELPER / QUERY METHODS
# ─────────────────────────────────────────────────────────────────────────────

def get_district_stats(district_name: str) -> Dict[str, Any]:
    """Return rich realistic metadata, GPS, OLT allocations, and BNG pools for a Tashkent district.

    Args:
        district_name: Name of one of the 11 Tashkent districts.

    Returns:
        Dictionary containing district geography, population, OLT GPON capacity,
        and BNG/BRAS CGNAT/public pool details.
    """
    # Normalize case/spaces
    canonical = None
    for k in DISTRICT_METADATA:
        if k.lower().replace("'", "").replace("`", "") == district_name.lower().replace("'", "").replace("`", ""):
            canonical = k
            break
    if not canonical:
        raise KeyError(
            f"District '{district_name}' not found. Available districts: {list(DISTRICT_METADATA.keys())}"
        )

    d = DISTRICT_METADATA[canonical]
    olt_info = d["olt_allocation"]
    pools = d["bng_edge_pools"]

    # Query active OLT definitions matched to this district
    active_olts = [o for o in OLT_DEFS if o["district"] == canonical]

    return {
        "district": canonical,
        "name_uz": d["name_uz"],
        "lat": d["lat"],
        "lon": d["lon"],
        "area_km2": d["area_km2"],
        "population": d["population"],
        "admin_center": d["admin_center"],
        "description": d["description"],
        "serving_bng": d["serving_bng"],
        "backup_bng": d["backup_bng"],
        "primary_core": d["primary_core"],
        "olt_count": len(active_olts) if active_olts else olt_info["olt_count"],
        "olt_nodes": [o["name"] for o in active_olts] if active_olts else olt_info["olt_nodes"],
        "pon_ports_per_olt": olt_info["pon_ports_per_olt"],
        "subscribers_per_olt": olt_info["subscribers_per_olt"],
        "total_pon_ports": (len(active_olts) if active_olts else olt_info["olt_count"]) * olt_info["pon_ports_per_olt"],
        "total_subscriber_capacity": (len(active_olts) if active_olts else olt_info["olt_count"]) * olt_info["subscribers_per_olt"],
        "split_ratio": olt_info["split_ratio"],
        "gpon_standard": GPON_OLT_SPEC["standard"],
        "downstream_gbps": GPON_OLT_SPEC["downstream_gbps"],
        "upstream_gbps": GPON_OLT_SPEC["upstream_gbps"],
        "cgnat_pool": pools["cgnat_pool"],
        "public_ipv4_pool": pools["public_ipv4_pool"],
        "bras_sessions_capacity": pools["bras_sessions_capacity"],
        "cgnat_rfc6598": pools["cgnat_rfc6598"],
    }


def get_all_district_stats() -> Dict[str, Dict[str, Any]]:
    """Return dictionary of stats for all 11 Tashkent districts."""
    return {name: get_district_stats(name) for name in DISTRICT_METADATA}


def get_isp_peering_table() -> List[Dict[str, Any]]:
    """Return Tashkent-IX (UzIX 195.158.0.0/24) peering table with BGP configurations for all 8 ISPs.

    Returns:
        List of 8 dictionaries detailing ASN, IP, announced prefixes, bilateral peer list,
        and Route Server peering status.
    """
    table = []
    for isp in UZBEK_ISP_DEFS:
        peers = [
            {
                "name": other["name"],
                "label": other["label"],
                "asn": other["asn"],
                "ip": other["ip"],
                "pfx": other["pfx"],
            }
            for other in UZBEK_ISP_DEFS
            if other["name"] != isp["name"]
        ]
        table.append({
            "name": isp["name"],
            "label": isp["label"],
            "org": isp["org"],
            "asn": isp["asn"],
            "peering_ip": isp["ip"],
            "peering_subnet": "195.158.0.0/24",
            "announced_prefix": isp["pfx"],
            "extra_prefixes": isp.get("extra_prefixes", []),
            "max_prefixes": isp.get("max_prefixes", 500),
            "rs_client": isp.get("rs_client", True),
            "route_server": isp.get("route_server", False),
            "route_server_ip": UZIX_SWITCH_DEF["route_server_ip"],
            "peering_policy": isp.get("peering_policy", "Open"),
            "bilateral_peers": peers,
            "peer_count": len(peers),
        })
    return table


def get_isp_peering_summary() -> Dict[str, Any]:
    """Return high-level summary of the Tashkent-IX peering ecosystem."""
    return {
        "ixp_name": "Tashkent-IX (UzIX)",
        "switch_node": "uzix",
        "peering_lan": UZIX_SWITCH_DEF["peering_lan"],
        "route_server_ip": UZIX_SWITCH_DEF["route_server_ip"],
        "route_server_asn": 44030,
        "route_server_operator": "Uzinfocom SUE",
        "location": UZIX_SWITCH_DEF["location"],
        "isp_count": len(UZBEK_ISP_DEFS),
        "isps": get_isp_peering_table(),
    }


def get_border_gateway_table() -> List[Dict[str, Any]]:
    """Return transit and BGP configuration details for all 4 International Border Gateways.

    Returns:
        List of 4 dictionaries with Kazakhstan, Afghanistan, Tajikistan, and Turkmenistan
        transit capacity, BGP session IPs, timers, and physical cable routes.
    """
    gateways = []
    for bg in BORDER_GATEWAY_DEFS:
        session = bg.get("bgp_session", {})
        gateways.append({
            "name": bg["name"],
            "label": bg["label"],
            "border": bg["border"],
            "city": bg["city"],
            "local_asn": 28513,
            "neighbor_asn": bg["neighbor_asn"],
            "transit_provider": bg["transit_provider"],
            "transit_capacity_gbps": bg["transit_capacity_gbps"],
            "link_type": bg["link_type"],
            "bgp_session_ip_local": session.get("local_ip", f"{bg['rid'][:-1]}1"),
            "bgp_session_ip_remote": session.get("remote_ip", f"{bg['rid'][:-1]}2"),
            "bgp_keepalive": session.get("keepalive", 30),
            "bgp_hold_time": session.get("hold_time", 90),
            "bfd_enabled": session.get("bfd", True),
            "md5_enabled": session.get("md5_password", True),
            "physical_crossing": bg["physical_crossing"],
            "fiber_route": bg["fiber_route"],
            "lat": bg["lat"],
            "lon": bg["lon"],
        })
    return gateways


def get_subscriber_pool_usage(district_name: Optional[str] = None) -> List[Dict[str, Any]]:
    """Return CGNAT (100.64.0.0/10) and Public IPv4 address pool allocations and capacities.

    Args:
        district_name: Optional district name filter.

    Returns:
        List of pool allocation records per district/BNG.
    """
    rows = []
    districts_to_query = [district_name] if district_name else list(DISTRICT_METADATA.keys())

    for dname in districts_to_query:
        try:
            stats = get_district_stats(dname)
        except KeyError:
            continue
        rows.append({
            "district": stats["district"],
            "serving_bng": stats["serving_bng"],
            "cgnat_pool": stats["cgnat_pool"],
            "public_ipv4_pool": stats["public_ipv4_pool"],
            "olt_count": stats["olt_count"],
            "total_subscriber_capacity": stats["total_subscriber_capacity"],
            "bras_sessions_capacity": stats["bras_sessions_capacity"],
            "cgnat_rfc6598": stats["cgnat_rfc6598"],
        })
    return rows


def get_olt_gpon_inventory(district_name: Optional[str] = None) -> List[Dict[str, Any]]:
    """Return inventory of GPON OLTs with PON ports, split ratios, and capacities.

    Args:
        district_name: Optional district name filter.

    Returns:
        List of OLT device specifications.
    """
    inventory = []
    for olt in OLT_DEFS:
        if district_name and olt["district"].lower() != district_name.lower():
            continue
        inventory.append({
            "olt_name": olt["name"],
            "label": olt["label"],
            "district": olt["district"],
            "bng": olt["bng"],
            "lat": olt["lat"],
            "lon": olt["lon"],
            "pon_ports": olt.get("pon_ports", GPON_OLT_SPEC["pon_ports"]),
            "split_ratio": GPON_OLT_SPEC["split_ratio"],
            "subscribers_capacity": olt.get("subscribers", GPON_OLT_SPEC["subscribers_per_olt"]),
            "downstream_gbps": GPON_OLT_SPEC["downstream_gbps"],
            "upstream_gbps": GPON_OLT_SPEC["upstream_gbps"],
            "standard": GPON_OLT_SPEC["standard"],
            "vendor": GPON_OLT_SPEC["vendor"],
        })
    return inventory


def query_topology(query_type: str, **kwargs: Any) -> Any:
    """Unified query dispatcher for Tashkent MAN and National Backbone data.

    Supported query_type options:
    - 'district': returns stats for kwargs['district_name']
    - 'all_districts': returns stats for all 11 districts
    - 'peering': returns Tashkent-IX peering summary
    - 'borders': returns International Border Gateways table
    - 'subscriber_pools': returns subscriber pool usage
    - 'olt_inventory': returns GPON OLT inventory

    Args:
        query_type: Identifier of the query.
        **kwargs: Arguments passed to specific query functions.
    """
    dispatch = {
        "district": lambda: get_district_stats(kwargs["district_name"]),
        "all_districts": get_all_district_stats,
        "peering": get_isp_peering_summary,
        "borders": get_border_gateway_table,
        "subscriber_pools": lambda: get_subscriber_pool_usage(kwargs.get("district_name")),
        "olt_inventory": lambda: get_olt_gpon_inventory(kwargs.get("district_name")),
    }
    if query_type not in dispatch:
        raise ValueError(
            f"Unknown query_type '{query_type}'. Available: {list(dispatch.keys())}"
        )
    return dispatch[query_type]()
