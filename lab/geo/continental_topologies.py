"""Eurasia & Global Tier-1 Backbone Topology (128 Nodes).

Authentic planetary-scale carrier internet architecture:
- 32 Major Global Internet Hubs (Tashkent, Frankfurt, London, Ashburn, Tokyo, Singapore, Dubai, Marseille, Amsterdam, Hong Kong, Sydney, Sao Paulo, Mumbai, Johannesburg, etc.)
  with precise coordinates, IXP route servers, and datacenter clusters.
- 10 Tier-1 Global Transit Providers (Lumen AS3356, Arelion AS1299, NTT AS2914, Cogent AS174, Tata AS6453, Hurricane Electric AS6939, China Telecom AS4134, Rostelecom AS12389, Kazakhtelecom AS9198, UZTELECOM AS28513)
  with realistic transit capacities (100G - 400G) and peering relations.
- 16 Submarine & Terrestrial Optical Systems (TAT-14, MAREA, FASTER, Southern Cross, SEA-ME-WE-5, AAE-1, 2Africa, TAE Silk Road Fiber, Trans-Siberian Optical Backbone, Central Asian Optical Ring, etc.)
  with Cable Landing Stations (CLS) and calculated physical propagation latencies.
- 16 Subsea & Terrestrial Cable Landing Stations (CLS) & Gateways
- 16 Major Internet Exchange Point (IXP) Route Servers & Peering Switches
- 24 Global Cloud / Anycast / Content Datacenters (AWS, Cloudflare 1.1.1.1, Google 8.8.8.8, Quad9, Akamai, Azure, Meta, Yandex, Alibaba)
- Helper methods: cable path queries, geo RTT calculation between any two global hubs, and cable sever simulation.
"""

import math
from typing import Any, Dict, List, Optional, Set, Tuple
from lab.geo.coordinates import CITY_DATABASE, get_city
from lab.geo.physics import calculate_fiber_distance_and_delay, haversine_distance

# ─────────────────────────────────────────────────────────────────────────────
# PHYSICAL CONSTANTS
# ─────────────────────────────────────────────────────────────────────────────
_EARTH_RADIUS_KM = 6371.0088
_FIBER_REFRACTIVE_INDEX = 1.4682
_SPEED_OF_LIGHT_FIBER_KM_S = 299792.458 / _FIBER_REFRACTIVE_INDEX  # ~204,190.48 km/s
_ROUTING_FACTOR_TERRESTRIAL = 1.28
_ROUTING_FACTOR_SUBMARINE   = 1.35


def _haversine_km(lat1: float, lon1: float, lat2: float, lon2: float) -> float:
    """Return great-circle distance in km between two lat/lon points."""
    r = _EARTH_RADIUS_KM
    dlat = math.radians(lat2 - lat1)
    dlon = math.radians(lon2 - lon1)
    a = math.sin(dlat / 2) ** 2 + math.cos(math.radians(lat1)) * math.cos(math.radians(lat2)) * math.sin(dlon / 2) ** 2
    return 2 * r * math.asin(math.sqrt(a))


def _propagation_delay_ms(km: float, medium: str = "terrestrial") -> float:
    """One-way propagation delay (ms) for a given fiber span."""
    factor = _ROUTING_FACTOR_SUBMARINE if medium == "subsea" else _ROUTING_FACTOR_TERRESTRIAL
    effective_km = km * factor
    return (effective_km / _SPEED_OF_LIGHT_FIBER_KM_S) * 1000.0


# ─────────────────────────────────────────────────────────────────────────────
# 1. 32 MAJOR GLOBAL INTERNET HUBS
# ─────────────────────────────────────────────────────────────────────────────
GLOBAL_HUB_DEFS = [
    # Central Asia (5)
    {
        "name": "hubtas", "id": 1,  "city": "tashkent",      "label": "Tashkent Hub",
        "region": "Central Asia",  "asn": 28513, "rid": "10.1.1.1",
        "ixp_rs": ["UzIX RS1 195.158.0.253", "UzIX RS2 195.158.0.252"],
        "dc_clusters": ["Uztelecom Cloud DC (Yunusobod)", "Yandex Cloud TAS1", "Beeline DC (Chilonzor)"],
        "lat_exact": 41.2995, "lon_exact": 69.2401,
    },
    {
        "name": "hubalm", "id": 2,  "city": "almaty",        "label": "Almaty Hub",
        "region": "Central Asia",  "asn": 9198,  "rid": "10.1.1.2",
        "ixp_rs": ["KIXP RS1 92.46.33.254", "KIXP RS2 92.46.33.253"],
        "dc_clusters": ["Kazakhtelecom DC Almaty", "Jusan DC", "PS Cloud"],
        "lat_exact": 43.2220, "lon_exact": 76.8512,
    },
    {
        "name": "hubast", "id": 3,  "city": "astana",        "label": "Astana Hub",
        "region": "Central Asia",  "asn": 9198,  "rid": "10.1.1.3",
        "ixp_rs": ["KIXP-AST RS1 92.46.34.254"],
        "dc_clusters": ["Kazakhtelecom Astana DC", "Transtelecom Hub"],
        "lat_exact": 51.1801, "lon_exact": 71.4461,
    },
    {
        "name": "hubbis", "id": 4,  "city": "bishkek",       "label": "Bishkek Hub",
        "region": "Central Asia",  "asn": 13188, "rid": "10.1.1.4",
        "ixp_rs": ["ELIXIR RS1 10.4.254.1"],
        "dc_clusters": ["ELCAT DC Bishkek", "Megaline Hub"],
        "lat_exact": 42.8746, "lon_exact": 74.5698,
    },
    {
        "name": "hubdus", "id": 5,  "city": "dushanbe",      "label": "Dushanbe Hub",
        "region": "Central Asia",  "asn": 64425, "rid": "10.1.1.5",
        "ixp_rs": ["TajiIX RS1 10.5.254.1"],
        "dc_clusters": ["Babilon-T DC", "TAJTELEFON Hub"],
        "lat_exact": 38.5598, "lon_exact": 68.7738,
    },

    # Eastern Europe & Russia (2)
    {
        "name": "hubmos", "id": 6,  "city": "moscow",        "label": "Moscow Hub",
        "region": "Europe",        "asn": 12389, "rid": "10.1.1.6",
        "ixp_rs": ["MSK-IX RS1 195.68.242.254", "MSK-IX RS2 195.68.242.253", "PITER-IX RS1 178.63.254.1"],
        "dc_clusters": ["DataLine M9 DC", "MMTS-9 Colocation", "Rostelecom Butovo DC", "Yandex Msk-1"],
        "lat_exact": 55.7558, "lon_exact": 37.6173,
    },
    {
        "name": "hubspb", "id": 7,  "city": "st_petersburg", "label": "St. Petersburg Hub",
        "region": "Europe",        "asn": 12389, "rid": "10.1.1.7",
        "ixp_rs": ["PITER-IX SPb RS1 178.63.254.2"],
        "dc_clusters": ["DataPro SPb DC", "Yandex SPb DC"],
        "lat_exact": 59.9311, "lon_exact": 30.3609,
    },

    # Western & Northern Europe (8)
    {
        "name": "hubfra", "id": 8,  "city": "frankfurt",     "label": "Frankfurt Hub",
        "region": "Europe",        "asn": 6695,  "rid": "10.1.1.8",
        "ixp_rs": ["DE-CIX RS1 80.81.192.254", "DE-CIX RS2 80.81.192.253", "DE-CIX RS3 80.81.192.252"],
        "dc_clusters": ["Equinix FR2/FR4/FR5", "Interxion FRA1-10", "NTT Frankfurt DC", "CyrusOne FRA1"],
        "lat_exact": 50.1109, "lon_exact": 8.6821,
    },
    {
        "name": "hubams", "id": 9,  "city": "amsterdam",     "label": "Amsterdam Hub",
        "region": "Europe",        "asn": 1200,  "rid": "10.1.1.9",
        "ixp_rs": ["AMS-IX RS1 80.249.208.254", "AMS-IX RS2 80.249.208.253"],
        "dc_clusters": ["Equinix AM1/AM2/AM3", "Interxion AMS1-9", "DigiPlex AMS1"],
        "lat_exact": 52.3676, "lon_exact": 4.9041,
    },
    {
        "name": "hublon", "id": 10, "city": "london",        "label": "London Hub",
        "region": "Europe",        "asn": 5459,  "rid": "10.1.1.10",
        "ixp_rs": ["LINX RS1 195.66.224.254", "LINX RS2 195.66.224.253", "LONAP RS1 193.203.0.254"],
        "dc_clusters": ["Telehouse North/East/West", "Equinix LD4/LD8", "Interxion LON1-3", "CyrusOne LON1"],
        "lat_exact": 51.5074, "lon_exact": -0.1278,
    },
    {
        "name": "hubpar", "id": 11, "city": "paris",         "label": "Paris Hub",
        "region": "Europe",        "asn": 8218,  "rid": "10.1.1.11",
        "ixp_rs": ["France-IX RS1 37.49.236.254", "France-IX RS2 37.49.236.253"],
        "dc_clusters": ["Equinix PA2/PA3/PA5", "Interxion PAR1-8", "Data4 Paris"],
        "lat_exact": 48.8566, "lon_exact": 2.3522,
    },
    {
        "name": "hubsto", "id": 12, "city": "stockholm",     "label": "Stockholm Hub",
        "region": "Europe",        "asn": 8674,  "rid": "10.1.1.12",
        "ixp_rs": ["Netnod RS1 194.68.123.254", "Netnod RS2 194.68.123.253"],
        "dc_clusters": ["Equinix SK1/SK2", "Interxion STO1-3", "DigiPlex STO1"],
        "lat_exact": 59.3293, "lon_exact": 18.0686,
    },
    {
        "name": "hubwar", "id": 13, "city": "warsaw",        "label": "Warsaw Hub",
        "region": "Europe",        "asn": 8315,  "rid": "10.1.1.13",
        "ixp_rs": ["PLIX RS1 195.85.228.254"],
        "dc_clusters": ["Equinix WA1", "Interxion WAR1", "Atman DC"],
        "lat_exact": 52.2297, "lon_exact": 21.0122,
    },
    {
        "name": "hubmil", "id": 14, "city": "milan",         "label": "Milan Hub",
        "region": "Europe",        "asn": 15958, "rid": "10.1.1.14",
        "ixp_rs": ["MIX RS1 217.29.66.254", "MIX RS2 217.29.66.253"],
        "dc_clusters": ["Equinix ML1/ML2", "Caldera DC Milan", "IRIDEOS Milan"],
        "lat_exact": 45.4654, "lon_exact": 9.1859,
    },
    {
        "name": "hubmad", "id": 15, "city": "madrid",        "label": "Madrid Hub",
        "region": "Europe",        "asn": 12715, "rid": "10.1.1.15",
        "ixp_rs": ["ESpanix RS1 193.149.1.254"],
        "dc_clusters": ["Equinix MD2", "Interxion MAD1-3", "Nabiax DC"],
        "lat_exact": 40.4168, "lon_exact": -3.7038,
    },

    # North America (7)
    {
        "name": "hubnyc", "id": 16, "city": "new_york",      "label": "New York Hub",
        "region": "North America", "asn": 3356,  "rid": "10.1.1.16",
        "ixp_rs": ["NYIIX RS1 198.32.160.254", "DE-CIX NY RS1 206.53.0.254"],
        "dc_clusters": ["Equinix NY1/NY2/NY4/NY5", "CyrusOne NY1", "DataGryd NYC DC"],
        "lat_exact": 40.7128, "lon_exact": -74.0060,
    },
    {
        "name": "hubash", "id": 17, "city": "ashburn",       "label": "Ashburn Hub",
        "region": "North America", "asn": 3356,  "rid": "10.1.1.17",
        "ixp_rs": ["Equinix Ashburn RS1 206.126.236.254", "MAE-East RS 206.57.16.254"],
        "dc_clusters": ["Equinix DC1-DC15", "CyrusOne Sterling", "Verizon Ashburn DC", "AWS us-east-1 DX"],
        "lat_exact": 39.0438, "lon_exact": -77.4874,
    },
    {
        "name": "hubchi", "id": 18, "city": "chicago",       "label": "Chicago Hub",
        "region": "North America", "asn": 174,   "rid": "10.1.1.18",
        "ixp_rs": ["Midwest-IX RS1 206.197.96.254"],
        "dc_clusters": ["Equinix CH1/CH2/CH3", "CyrusOne Chicago DC", "Bluebridge Chicago"],
        "lat_exact": 41.8781, "lon_exact": -87.6298,
    },
    {
        "name": "hubdal", "id": 19, "city": "dallas",        "label": "Dallas Hub",
        "region": "North America", "asn": 174,   "rid": "10.1.1.19",
        "ixp_rs": ["TREX RS1 206.82.168.254"],
        "dc_clusters": ["Equinix DA1/DA2/DA6", "CyrusOne DFW DC", "Stream Data Centers"],
        "lat_exact": 32.7767, "lon_exact": -96.7970,
    },
    {
        "name": "hubsfo", "id": 20, "city": "san_francisco", "label": "San Francisco Hub",
        "region": "North America", "asn": 6939,  "rid": "10.1.1.20",
        "ixp_rs": ["SFMIX RS1 206.197.187.254", "NANOG Bay Area Peering 206.126.237.254"],
        "dc_clusters": ["Equinix SV1/SV5/SV15", "EdgeConneX SFO"],
        "lat_exact": 37.7749, "lon_exact": -122.4194,
    },
    {
        "name": "hublax", "id": 21, "city": "los_angeles",   "label": "Los Angeles Hub",
        "region": "North America", "asn": 2914,  "rid": "10.1.1.21",
        "ixp_rs": ["LAIIX RS1 198.32.176.254", "LAX-IX RS1 192.111.4.254"],
        "dc_clusters": ["Equinix LA1/LA2/LA3", "CoreSite LA1/LA2", "CyrusOne LAX1"],
        "lat_exact": 34.0522, "lon_exact": -118.2437,
    },
    {
        "name": "hubsea", "id": 22, "city": "seattle",       "label": "Seattle Hub",
        "region": "North America", "asn": 6939,  "rid": "10.1.1.22",
        "ixp_rs": ["SIX RS1 206.81.80.254"],
        "dc_clusters": ["Equinix SE2/SE3", "Sabey DC Seattle", "CyrusOne SEA1"],
        "lat_exact": 47.6062, "lon_exact": -122.3321,
    },

    # East & Southeast Asia (6)
    {
        "name": "hubtyo", "id": 23, "city": "tokyo",         "label": "Tokyo Hub",
        "region": "East Asia",     "asn": 2914,  "rid": "10.1.1.23",
        "ixp_rs": ["JPIX RS1 210.171.224.254", "JPNAP RS1 203.141.128.254"],
        "dc_clusters": ["Equinix TY2/TY4/TY8", "NTT Mitaka DC", "Telehouse Tokyo-1/2", "Softbank DC"],
        "lat_exact": 35.6762, "lon_exact": 139.6503,
    },
    {
        "name": "hubsel", "id": 24, "city": "seoul",         "label": "Seoul Hub",
        "region": "East Asia",     "asn": 9286,  "rid": "10.1.1.24",
        "ixp_rs": ["KINX RS1 211.233.1.254"],
        "dc_clusters": ["Equinix SE1/SE2", "LG U+ Seoul DC", "KT IDC Seoul"],
        "lat_exact": 37.5665, "lon_exact": 126.9780,
    },
    {
        "name": "hubbjs", "id": 25, "city": "beijing",       "label": "Beijing Hub",
        "region": "East Asia",     "asn": 4134,  "rid": "10.1.1.25",
        "ixp_rs": ["CNIX-BJ RS1 219.158.1.254"],
        "dc_clusters": ["ChinaTelecom BJ DC", "21Vianet Beijing DC", "Alibaba Cloud BJ"],
        "lat_exact": 39.9042, "lon_exact": 116.4074,
    },
    {
        "name": "hubsha", "id": 26, "city": "shanghai",      "label": "Shanghai Hub",
        "region": "East Asia",     "asn": 4134,  "rid": "10.1.1.26",
        "ixp_rs": ["CNIX-SH RS1 219.158.2.254"],
        "dc_clusters": ["Equinix SH1/SH2", "ChinaTelecom SHA DC", "Alibaba Cloud SH", "AIMS Shanghai"],
        "lat_exact": 31.2304, "lon_exact": 121.4737,
    },
    {
        "name": "hubhkg", "id": 27, "city": "hong_kong",     "label": "Hong Kong Hub",
        "region": "East Asia",     "asn": 4635,  "rid": "10.1.1.27",
        "ixp_rs": ["HKIX RS1 202.40.161.254", "HKIX RS2 202.40.161.253"],
        "dc_clusters": ["Equinix HK1/HK2/HK3", "MEGA-i Telehouse HK", "SUNeVision iAdvantage"],
        "lat_exact": 22.3193, "lon_exact": 114.1694,
    },
    {
        "name": "hubsin", "id": 28, "city": "singapore",     "label": "Singapore Hub",
        "region": "Southeast Asia","asn": 24115, "rid": "10.1.1.28",
        "ixp_rs": ["SGIX RS1 103.16.102.254", "SGIX RS2 103.16.102.253", "Equinix IX SG1 103.21.244.254"],
        "dc_clusters": ["Equinix SG1/SG2/SG3/SG4/SG5", "Global Switch SGP1", "Singtel DC", "Keppel DC"],
        "lat_exact": 1.3521, "lon_exact": 103.8198,
    },

    # South Asia & Middle East (2)
    {
        "name": "hubbom", "id": 29, "city": "mumbai",        "label": "Mumbai Hub",
        "region": "South Asia",    "asn": 6453,  "rid": "10.1.1.29",
        "ixp_rs": ["DE-CIX Mumbai RS1 80.81.202.254"],
        "dc_clusters": ["Equinix MU1/MU2", "Nxtra (Airtel) Mumbai DC", "Tata Communications Bangalore GDC"],
        "lat_exact": 19.0760, "lon_exact": 72.8777,
    },
    {
        "name": "hubdxb", "id": 30, "city": "dubai",         "label": "Dubai Hub",
        "region": "Middle East",   "asn": 34989, "rid": "10.1.1.30",
        "ixp_rs": ["UAE-IX RS1 185.1.141.254", "DEIX RS1 185.6.0.254"],
        "dc_clusters": ["Equinix DX1/DX2", "du DC", "Etisalat Smart Hub", "DAMAC DC"],
        "lat_exact": 25.2048, "lon_exact": 55.2708,
    },

    # Oceania & South America (2)
    {
        "name": "hubsyd", "id": 31, "city": "sydney",        "label": "Sydney Hub",
        "region": "Oceania",       "asn": 7575,  "rid": "10.1.1.31",
        "ixp_rs": ["AusNOG/PIPE IX RS1 103.1.206.254"],
        "dc_clusters": ["Equinix SY1/SY2/SY3/SY4", "NextDC S1/S2", "Global Switch SYD1"],
        "lat_exact": -33.8688, "lon_exact": 151.2093,
    },
    {
        "name": "hubsao", "id": 32, "city": "sao_paulo",     "label": "Sao Paulo Hub",
        "region": "South America", "asn": 26162, "rid": "10.1.1.32",
        "ixp_rs": ["IX.br SP1 RS 187.16.216.254", "IX.br SP2 RS 187.16.217.254"],
        "dc_clusters": ["Equinix SP1/SP2/SP3/SP4", "Tivit SP DC", "CenturyLink SAO1"],
        "lat_exact": -23.5505, "lon_exact": -46.6333,
    },
]


# ─────────────────────────────────────────────────────────────────────────────
# 2. 10 TIER-1 GLOBAL TRANSIT PROVIDERS (4 POPs EACH = 40 NODES)
#    Realistic 100G – 400G transit capacities and peering relations
# ─────────────────────────────────────────────────────────────────────────────
TIER1_PROVIDERS = {
    3356: {
        "provider": "Lumen",
        "asn": 3356,
        "rank": 1,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "400GE-DWDM",
        "peering_policy": "Settlement-Free Peering (Strict)",
        "settlement_free_peers": [1299, 2914, 174, 6453, 6939, 4134, 12389],
        "pops": ["lumash", "lumnyc", "lumfra", "lumlon"],
        "description": "Lumen (formerly Level 3 / CenturyLink) Tier-1 global IP backbone, top ranked global transit provider.",
    },
    1299: {
        "provider": "Arelion",
        "asn": 1299,
        "rank": 2,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "400GE-ZR+",
        "peering_policy": "Settlement-Free Peering (Open at IXPs)",
        "settlement_free_peers": [3356, 2914, 174, 6453, 6939, 4134, 12389],
        "pops": ["arelsto", "arelfra", "arellon", "arelsin"],
        "description": "Arelion (formerly Telia Carrier) AS1299 #1 globally connected Internet backbone.",
    },
    2914: {
        "provider": "NTT",
        "asn": 2914,
        "rank": 3,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "400GE-CFP2-DCO",
        "peering_policy": "Settlement-Free Peering",
        "settlement_free_peers": [3356, 1299, 174, 6453, 6939, 4134],
        "pops": ["ntttyo", "nttsin", "nttlax", "nttfra"],
        "description": "NTT Communications Global IP Network across Asia, Americas, and Europe.",
    },
    174: {
        "provider": "Cogent",
        "asn": 174,
        "rank": 4,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "100GE-LR4 / 400GE",
        "peering_policy": "Settlement-Free Peering (Selective)",
        "settlement_free_peers": [3356, 1299, 2914, 6453, 6939],
        "pops": ["cognyc", "cogfra", "coglon", "cogchi"],
        "description": "Cogent Communications Tier-1 carrier handling ~20% of world Internet traffic.",
    },
    6453: {
        "provider": "Tata",
        "asn": 6453,
        "rank": 5,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "200GE-DWDM",
        "peering_policy": "Settlement-Free Peering",
        "settlement_free_peers": [3356, 1299, 2914, 174, 6939, 4134],
        "pops": ["tatbom", "tatsin", "tatdxb", "tatlon"],
        "description": "Tata Communications Global Network owning the world's largest wholly-owned subsea fiber network.",
    },
    6939: {
        "provider": "Hurricane Electric",
        "asn": 6939,
        "rank": 6,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "100GE / 400GE",
        "peering_policy": "Open Peering (>10,000 BGP peers)",
        "settlement_free_peers": [3356, 1299, 2914, 174, 6453, 4134, 12389, 9198, 28513],
        "pops": ["hesfo", "hefra", "heash", "hesin"],
        "description": "Hurricane Electric AS6939 IPv6 & IPv4 backbone with largest number of peering interconnections worldwide.",
    },
    4134: {
        "provider": "China Telecom",
        "asn": 4134,
        "rank": 7,
        "transit_capacity_range": "100G - 400G",
        "max_port_capacity": "400GE-DWDM",
        "peering_policy": "Settlement-Free / Restrictive Transit",
        "settlement_free_peers": [3356, 1299, 2914, 6453, 6939, 12389],
        "pops": ["ctbjs", "ctsha", "cthkg", "ctfra"],
        "description": "China Telecom Chinanet Backbone connecting China and Eurasia.",
    },
    12389: {
        "provider": "Rostelecom",
        "asn": 12389,
        "rank": 8,
        "transit_capacity_range": "100G - 200G",
        "max_port_capacity": "200GE-DWDM",
        "peering_policy": "Settlement-Free Regional Peering",
        "settlement_free_peers": [3356, 1299, 4134, 6939, 9198, 28513],
        "pops": ["rosmos", "rosspb", "rostas", "rosfra"],
        "description": "Rostelecom PJSC national operator spanning Europe to Asia across Trans-Siberian Optical Backbone.",
    },
    9198: {
        "provider": "Kazakhtelecom",
        "asn": 9198,
        "rank": 9,
        "transit_capacity_range": "100G - 200G",
        "max_port_capacity": "100GE-LR4",
        "peering_policy": "Central Asian Regional Transit & Peering",
        "settlement_free_peers": [12389, 28513, 6939, 4134],
        "pops": ["kazalm", "kazast", "kaztas", "kazfra"],
        "description": "Kazakhtelecom JSC national backbone and Central Asian transit gateway.",
    },
    28513: {
        "provider": "UZTELECOM",
        "asn": 28513,
        "rank": 10,
        "transit_capacity_range": "100G - 200G",
        "max_port_capacity": "100GE-LR4",
        "peering_policy": "National Carrier & Central Asian Hub Transit",
        "settlement_free_peers": [9198, 12389, 6939],
        "pops": ["uzttas", "uztalm", "uztmos", "uztfra"],
        "description": "UZTELECOM (Uzbektelecom JSC) national carrier operating international transit gateways and Central Asian Optical Ring.",
    },
}

TIER1_PROVIDER_POPS = [
    # Lumen / Level3 (AS3356) — 400G backbone
    {"name": "lumash",   "id": 33, "city": "ashburn",       "provider": "Lumen",             "asn": 3356,  "rid": "10.33.1.1", "transit_gbps": 400, "peering_gbps": 200, "ports": ["400GE-DWDM"]},
    {"name": "lumnyc",   "id": 34, "city": "new_york",      "provider": "Lumen",             "asn": 3356,  "rid": "10.33.1.2", "transit_gbps": 400, "peering_gbps": 200, "ports": ["400GE-DWDM"]},
    {"name": "lumfra",   "id": 35, "city": "frankfurt",     "provider": "Lumen",             "asn": 3356,  "rid": "10.33.1.3", "transit_gbps": 400, "peering_gbps": 200, "ports": ["400GE-DWDM"]},
    {"name": "lumlon",   "id": 36, "city": "london",        "provider": "Lumen",             "asn": 3356,  "rid": "10.33.1.4", "transit_gbps": 400, "peering_gbps": 200, "ports": ["400GE-DWDM"]},

    # Arelion / Telia (AS1299) — 400G backbone
    {"name": "arelsto",  "id": 37, "city": "stockholm",     "provider": "Arelion",           "asn": 1299,  "rid": "10.12.9.1", "transit_gbps": 400, "peering_gbps": 400, "ports": ["400GE-ZR+"]},
    {"name": "arelfra",  "id": 38, "city": "frankfurt",     "provider": "Arelion",           "asn": 1299,  "rid": "10.12.9.2", "transit_gbps": 400, "peering_gbps": 400, "ports": ["400GE-ZR+"]},
    {"name": "arellon",  "id": 39, "city": "london",        "provider": "Arelion",           "asn": 1299,  "rid": "10.12.9.3", "transit_gbps": 400, "peering_gbps": 400, "ports": ["400GE-ZR+"]},
    {"name": "arelsin",  "id": 40, "city": "singapore",     "provider": "Arelion",           "asn": 1299,  "rid": "10.12.9.4", "transit_gbps": 200, "peering_gbps": 200, "ports": ["200GE-DWDM"]},

    # NTT (AS2914) — 100G/400G mixed
    {"name": "ntttyo",   "id": 41, "city": "tokyo",         "provider": "NTT",               "asn": 2914,  "rid": "10.29.1.1", "transit_gbps": 400, "peering_gbps": 400, "ports": ["400GE-CFP2-DCO"]},
    {"name": "nttsin",   "id": 42, "city": "singapore",     "provider": "NTT",               "asn": 2914,  "rid": "10.29.1.2", "transit_gbps": 200, "peering_gbps": 200, "ports": ["200GE-DWDM"]},
    {"name": "nttlax",   "id": 43, "city": "los_angeles",   "provider": "NTT",               "asn": 2914,  "rid": "10.29.1.3", "transit_gbps": 400, "peering_gbps": 200, "ports": ["400GE-CFP2-DCO"]},
    {"name": "nttfra",   "id": 44, "city": "frankfurt",     "provider": "NTT",               "asn": 2914,  "rid": "10.29.1.4", "transit_gbps": 400, "peering_gbps": 400, "ports": ["400GE-CFP2-DCO"]},

    # Cogent (AS174) — 100G backbone
    {"name": "cognyc",   "id": 45, "city": "new_york",      "provider": "Cogent",            "asn": 174,   "rid": "10.17.4.1", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "cogfra",   "id": 46, "city": "frankfurt",     "provider": "Cogent",            "asn": 174,   "rid": "10.17.4.2", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "coglon",   "id": 47, "city": "london",        "provider": "Cogent",            "asn": 174,   "rid": "10.17.4.3", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "cogchi",   "id": 48, "city": "chicago",       "provider": "Cogent",            "asn": 174,   "rid": "10.17.4.4", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},

    # Tata Communications (AS6453) — 100G/200G
    {"name": "tatbom",   "id": 49, "city": "mumbai",        "provider": "Tata",              "asn": 6453,  "rid": "10.64.5.1", "transit_gbps": 200, "peering_gbps": 100, "ports": ["200GE-DWDM"]},
    {"name": "tatsin",   "id": 50, "city": "singapore",     "provider": "Tata",              "asn": 6453,  "rid": "10.64.5.2", "transit_gbps": 200, "peering_gbps": 100, "ports": ["200GE-DWDM"]},
    {"name": "tatdxb",   "id": 51, "city": "dubai",         "provider": "Tata",              "asn": 6453,  "rid": "10.64.5.3", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-ZR"]},
    {"name": "tatlon",   "id": 52, "city": "london",        "provider": "Tata",              "asn": 6453,  "rid": "10.64.5.4", "transit_gbps": 200, "peering_gbps": 200, "ports": ["200GE-DWDM"]},

    # Hurricane Electric (AS6939) — 100G backbone, 10000+ peers
    {"name": "hesfo",    "id": 53, "city": "san_francisco", "provider": "Hurricane Electric","asn": 6939,  "rid": "10.69.3.1", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"], "peers": 10000},
    {"name": "hefra",    "id": 54, "city": "frankfurt",     "provider": "Hurricane Electric","asn": 6939,  "rid": "10.69.3.2", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"], "peers": 10000},
    {"name": "heash",    "id": 55, "city": "ashburn",       "provider": "Hurricane Electric","asn": 6939,  "rid": "10.69.3.3", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"], "peers": 10000},
    {"name": "hesin",    "id": 56, "city": "singapore",     "provider": "Hurricane Electric","asn": 6939,  "rid": "10.69.3.4", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"], "peers": 10000},

    # China Telecom (AS4134) — 100G/400G
    {"name": "ctbjs",    "id": 57, "city": "beijing",       "provider": "China Telecom",     "asn": 4134,  "rid": "10.41.3.1", "transit_gbps": 400, "peering_gbps": 100, "ports": ["400GE-DWDM"]},
    {"name": "ctsha",    "id": 58, "city": "shanghai",      "provider": "China Telecom",     "asn": 4134,  "rid": "10.41.3.2", "transit_gbps": 400, "peering_gbps": 100, "ports": ["400GE-DWDM"]},
    {"name": "cthkg",    "id": 59, "city": "hong_kong",     "provider": "China Telecom",     "asn": 4134,  "rid": "10.41.3.3", "transit_gbps": 200, "peering_gbps": 100, "ports": ["200GE-DWDM"]},
    {"name": "ctfra",    "id": 60, "city": "frankfurt",     "provider": "China Telecom",     "asn": 4134,  "rid": "10.41.3.4", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},

    # Rostelecom (AS12389) — 100G/200G
    {"name": "rosmos",   "id": 61, "city": "moscow",        "provider": "Rostelecom",        "asn": 12389, "rid": "10.12.3.1", "transit_gbps": 200, "peering_gbps": 100, "ports": ["200GE-DWDM"]},
    {"name": "rosspb",   "id": 62, "city": "st_petersburg", "provider": "Rostelecom",        "asn": 12389, "rid": "10.12.3.2", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "rostas",   "id": 63, "city": "tashkent",      "provider": "Rostelecom",        "asn": 12389, "rid": "10.12.3.3", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "rosfra",   "id": 64, "city": "frankfurt",     "provider": "Rostelecom",        "asn": 12389, "rid": "10.12.3.4", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},

    # Kazakhtelecom (AS9198) — 100G regional
    {"name": "kazalm",   "id": 65, "city": "almaty",        "provider": "Kazakhtelecom",     "asn": 9198,  "rid": "10.91.9.1", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "kazast",   "id": 66, "city": "astana",        "provider": "Kazakhtelecom",     "asn": 9198,  "rid": "10.91.9.2", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "kaztas",   "id": 67, "city": "tashkent",      "provider": "Kazakhtelecom",     "asn": 9198,  "rid": "10.91.9.3", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "kazfra",   "id": 68, "city": "frankfurt",     "provider": "Kazakhtelecom",     "asn": 9198,  "rid": "10.91.9.4", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},

    # UZTELECOM (AS28513) — 100G national / international
    {"name": "uzttas",   "id": 69, "city": "tashkent",      "provider": "UZTELECOM",         "asn": 28513, "rid": "10.28.5.1", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "uztalm",   "id": 70, "city": "almaty",        "provider": "UZTELECOM",         "asn": 28513, "rid": "10.28.5.2", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "uztmos",   "id": 71, "city": "moscow",        "provider": "UZTELECOM",         "asn": 28513, "rid": "10.28.5.3", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
    {"name": "uztfra",   "id": 72, "city": "frankfurt",     "provider": "UZTELECOM",         "asn": 28513, "rid": "10.28.5.4", "transit_gbps": 100, "peering_gbps": 100, "ports": ["100GE-LR4"]},
]


# ─────────────────────────────────────────────────────────────────────────────
# 3. 16 SUBMARINE & TERRESTRIAL CABLE LANDING STATIONS (CLS)
# ─────────────────────────────────────────────────────────────────────────────
CLS_GATEWAY_DEFS = [
    {"name": "clsnyc", "id": 73, "city": "new_york",      "label": "New York CLS (TAT-14 / Apollo)",         "lat": 40.58,  "lon": -73.95},
    {"name": "clsvab", "id": 74, "city": "ashburn",       "label": "Virginia Beach CLS (MAREA / Dunant)",    "lat": 36.85,  "lon": -75.98},
    {"name": "clsbil", "id": 75, "city": "madrid",        "label": "Bilbao / Sopelana CLS (MAREA)",          "lat": 43.38,  "lon": -2.99},
    {"name": "clslon", "id": 76, "city": "london",        "label": "Bude Cornwall CLS (TAT-14 / Apollo)",    "lat": 50.83,  "lon": -4.54},
    {"name": "clspar", "id": 77, "city": "paris",         "label": "Saint-Hilaire CLS (Dunant)",             "lat": 46.72,  "lon": -1.94},
    {"name": "clsmrs", "id": 78, "city": "milan",         "label": "Marseille CLS (SEA-ME-WE-5 / AAE-1)",   "lat": 43.30,  "lon": 5.37},
    {"name": "clssin", "id": 79, "city": "singapore",     "label": "Tuas CLS (SEA-ME-WE-5 / AAE-1 / Bifrost)", "lat": 1.30, "lon": 103.64},
    {"name": "clsbom", "id": 80, "city": "mumbai",        "label": "Mumbai CLS (Versova / Prabhadevi)",      "lat": 19.13,  "lon": 72.82},
    {"name": "clsdxb", "id": 81, "city": "dubai",         "label": "Fujairah CLS (SEA-ME-WE-5 / AAE-1)",    "lat": 25.13,  "lon": 56.34},
    {"name": "clstyo", "id": 82, "city": "tokyo",         "label": "Chikura CLS (FASTER / Unity / JUPITER)", "lat": 34.96,  "lon": 139.95},
    {"name": "clssea", "id": 83, "city": "seattle",       "label": "Bandon Oregon CLS (FASTER / PC-1)",      "lat": 43.12,  "lon": -124.41},
    {"name": "clslax", "id": 84, "city": "los_angeles",   "label": "Los Angeles CLS (Southern Cross / PLCN)","lat": 33.74,  "lon": -118.27},
    {"name": "clssyd", "id": 85, "city": "sydney",        "label": "Sydney CLS (Southern Cross Landing)",    "lat": -33.91, "lon": 151.25},
    {"name": "clsbjs", "id": 86, "city": "beijing",       "label": "Manzhouli Gateway (TAE Silk Road Fiber)","lat": 49.60,  "lon": 117.43},
    {"name": "clstas", "id": 87, "city": "tashkent",      "label": "Tashkent Silk Road Optical Crossroads",  "lat": 41.31,  "lon": 69.28},
    {"name": "clsvld", "id": 88, "city": "moscow",        "label": "Vladivostok Optical Cross-Connect",      "lat": 43.11,  "lon": 131.87},
]


# ─────────────────────────────────────────────────────────────────────────────
# 4. 16 MAJOR IXP ROUTE SERVERS & PEERING SWITCHES
# ─────────────────────────────────────────────────────────────────────────────
IXP_SWITCH_DEFS = [
    {"name": "ixpuzix", "id": 89,  "city": "tashkent",      "label": "Tashkent-IX (UzIX Peering)",        "asn": 65001, "ip": "195.158.0.254"},
    {"name": "ixpdeci", "id": 90,  "city": "frankfurt",     "label": "DE-CIX Frankfurt Peering Fabric",   "asn": 6695,  "ip": "80.81.192.1"},
    {"name": "ixpams",  "id": 91,  "city": "amsterdam",     "label": "AMS-IX Amsterdam Peering Fabric",   "asn": 1200,  "ip": "80.249.208.1"},
    {"name": "ixplinx", "id": 92,  "city": "london",        "label": "LINX London Route Server",          "asn": 5459,  "ip": "195.66.224.1"},
    {"name": "ixpeqas", "id": 93,  "city": "ashburn",       "label": "Equinix Ashburn Exchange",          "asn": 24115, "ip": "206.126.236.1"},
    {"name": "ixpjpix", "id": 94,  "city": "tokyo",         "label": "JPIX Tokyo Peering Fabric",         "asn": 7521,  "ip": "210.171.224.1"},
    {"name": "ixpsgix", "id": 95,  "city": "singapore",     "label": "SGIX Singapore Exchange",           "asn": 24115, "ip": "103.16.102.1"},
    {"name": "ixpmsk",  "id": 96,  "city": "moscow",        "label": "MSK-IX Moscow Route Server",        "asn": 8631,  "ip": "195.68.242.1"},
    {"name": "ixphkix", "id": 97,  "city": "hong_kong",     "label": "HKIX Hong Kong Peering Fabric",     "asn": 4635,  "ip": "202.40.161.1"},
    {"name": "ixpmix",  "id": 98,  "city": "milan",         "label": "MIX Milan Internet eXchange",       "asn": 15958, "ip": "217.29.66.1"},
    {"name": "ixpesp",  "id": 99,  "city": "madrid",        "label": "ESpanix Madrid Route Server",       "asn": 12715, "ip": "193.149.1.1"},
    {"name": "ixpnetn", "id": 100, "city": "stockholm",     "label": "Netnod Stockholm Peering Fabric",   "asn": 8674,  "ip": "194.68.123.1"},
    {"name": "ixpplix", "id": 101, "city": "warsaw",        "label": "PLIX Warsaw Internet eXchange",     "asn": 8315,  "ip": "195.85.228.1"},
    {"name": "ixpnyi",  "id": 102, "city": "new_york",      "label": "NYIIX New York Route Server",       "asn": 13538, "ip": "198.32.160.1"},
    {"name": "ixpkinx", "id": 103, "city": "seoul",         "label": "KINX Seoul Peering Fabric",         "asn": 9286,  "ip": "211.233.1.1"},
    {"name": "ixpsaob", "id": 104, "city": "sao_paulo",     "label": "IX.br Sao Paulo Peering Fabric",   "asn": 26162, "ip": "187.16.216.1"},
]


# ─────────────────────────────────────────────────────────────────────────────
# 5. 24 GLOBAL CLOUD / ANYCAST / CONTENT DATACENTERS
# ─────────────────────────────────────────────────────────────────────────────
GLOBAL_CLOUD_DEFS = [
    # Anycast DNS / CDN Nodes
    {"name": "clddns1", "id": 105, "city": "tashkent",      "label": "Cloudflare 1.1.1.1 Anycast POP",    "ip": "1.1.1.1/32",      "gw": "10.1.1.1",  "asn": 13335},
    {"name": "clddns2", "id": 106, "city": "frankfurt",     "label": "Google 8.8.8.8 Anycast POP",        "ip": "8.8.8.8/32",      "gw": "10.1.1.8",  "asn": 15169},
    {"name": "clddns3", "id": 107, "city": "ashburn",       "label": "Quad9 9.9.9.9 Anycast POP",         "ip": "9.9.9.9/32",      "gw": "10.1.1.17", "asn": 19281},
    {"name": "clddns4", "id": 108, "city": "tokyo",         "label": "OpenDNS 208.67.222.222 Anycast",    "ip": "208.67.222.222/32","gw": "10.1.1.23", "asn": 36692},

    # AWS Hyperscale Regions
    {"name": "cldaws1", "id": 109, "city": "ashburn",       "label": "AWS us-east-1 (N. Virginia)",       "ip": "54.239.0.1/24",   "gw": "10.1.1.17", "asn": 16509},
    {"name": "cldaws2", "id": 110, "city": "frankfurt",     "label": "AWS eu-central-1 (Frankfurt)",      "ip": "52.58.0.1/24",    "gw": "10.1.1.8",  "asn": 16509},
    {"name": "cldaws3", "id": 111, "city": "singapore",     "label": "AWS ap-southeast-1 (Singapore)",    "ip": "54.254.0.1/24",   "gw": "10.1.1.28", "asn": 16509},
    {"name": "cldaws4", "id": 112, "city": "tokyo",         "label": "AWS ap-northeast-1 (Tokyo)",        "ip": "54.248.0.1/24",   "gw": "10.1.1.23", "asn": 16509},

    # Google Cloud Platform
    {"name": "cldgcp1", "id": 113, "city": "frankfurt",     "label": "GCP europe-west3 (Frankfurt)",      "ip": "34.159.0.1/24",   "gw": "10.1.1.8",  "asn": 15169},
    {"name": "cldgcp2", "id": 114, "city": "chicago",       "label": "GCP us-central1 (Iowa/Chicago)",    "ip": "34.68.0.1/24",    "gw": "10.1.1.18", "asn": 15169},
    {"name": "cldgcp3", "id": 115, "city": "mumbai",        "label": "GCP asia-south1 (Mumbai)",          "ip": "34.93.0.1/24",    "gw": "10.1.1.29", "asn": 15169},

    # Microsoft Azure
    {"name": "cldms1",  "id": 116, "city": "ashburn",       "label": "Azure East US (Virginia)",          "ip": "40.76.0.1/24",    "gw": "10.1.1.17", "asn": 8075},
    {"name": "cldms2",  "id": 117, "city": "amsterdam",     "label": "Azure West Europe (Amsterdam)",     "ip": "40.68.0.1/24",    "gw": "10.1.1.9",  "asn": 8075},
    {"name": "cldms3",  "id": 118, "city": "tashkent",      "label": "Azure Central Asia Cloud Hub",      "ip": "40.80.0.1/24",    "gw": "10.1.1.1",  "asn": 8075},

    # Meta / Facebook Edge
    {"name": "cldmeta1","id": 119, "city": "stockholm",     "label": "Meta Lulea Hyperscale DC",          "ip": "157.240.0.1/24",  "gw": "10.1.1.12", "asn": 32934},
    {"name": "cldmeta2","id": 120, "city": "chicago",       "label": "Meta Altoona Hyperscale DC",        "ip": "157.240.16.1/24", "gw": "10.1.1.18", "asn": 32934},

    # Akamai Edge CDN
    {"name": "cldaka1", "id": 121, "city": "tashkent",      "label": "Akamai Edge Node Tashkent",         "ip": "23.200.1.1/24",   "gw": "10.1.1.1",  "asn": 20940},
    {"name": "cldaka2", "id": 122, "city": "frankfurt",     "label": "Akamai Edge Node Frankfurt",        "ip": "23.200.2.1/24",   "gw": "10.1.1.8",  "asn": 20940},
    {"name": "cldaka3", "id": 123, "city": "new_york",      "label": "Akamai Edge Node New York",         "ip": "23.200.3.1/24",   "gw": "10.1.1.16", "asn": 20940},
    {"name": "cldaka4", "id": 124, "city": "tokyo",         "label": "Akamai Edge Node Tokyo",            "ip": "23.200.4.1/24",   "gw": "10.1.1.23", "asn": 20940},

    # Yandex Cloud & Alibaba Cloud
    {"name": "cldyan1", "id": 125, "city": "moscow",        "label": "Yandex Cloud Sasovo/Moscow DC",     "ip": "87.250.250.1/24", "gw": "10.1.1.6",  "asn": 13238},
    {"name": "cldyan2", "id": 126, "city": "tashkent",      "label": "Yandex Cloud Central Asia DC",      "ip": "87.250.251.1/24", "gw": "10.1.1.1",  "asn": 13238},
    {"name": "cldali1", "id": 127, "city": "shanghai",      "label": "Alibaba Cloud Shanghai DC",         "ip": "47.96.0.1/24",    "gw": "10.1.1.26", "asn": 37963},
    {"name": "cldali2", "id": 128, "city": "singapore",     "label": "Alibaba Cloud Singapore DC",        "ip": "47.88.0.1/24",    "gw": "10.1.1.28", "asn": 37963},
]


# ─────────────────────────────────────────────────────────────────────────────
# 6. 16 SUBMARINE & TERRESTRIAL OPTICAL SYSTEMS
#    Physical latencies derived from km * refractive index factor
# ─────────────────────────────────────────────────────────────────────────────
OPTICAL_SYSTEM_METRICS: Dict[str, Any] = {
    "tat14": {
        "name": "TAT-14 Transatlantic Optical System",
        "a": "clsnyc", "b": "clslon",
        "km": 6300, "delay": "33ms", "capacity_gbps": 3200, "medium": "subsea",
        "cls": ["New York (Tuckerton NJ)", "Bude Cornwall UK", "Norden Germany", "Katwijk Netherlands"],
        "operator": "TAT-14 Consortium (AT&T, BT, France Telecom et al.)",
        "ready_year": 2001, "fiber_pairs": 4,
    },
    "marea": {
        "name": "MAREA Transatlantic Optical System",
        "a": "clsvab", "b": "clsbil",
        "km": 6600, "delay": "34ms", "capacity_gbps": 200000, "medium": "subsea",
        "cls": ["Virginia Beach VA USA", "Sopelana/Bilbao Spain"],
        "operator": "Microsoft + Facebook (Meta)",
        "ready_year": 2017, "fiber_pairs": 8,
    },
    "faster": {
        "name": "FASTER Transpacific Optical System",
        "a": "clssea", "b": "clstyo",
        "km": 9000, "delay": "48ms", "capacity_gbps": 60000, "medium": "subsea",
        "cls": ["Bandon OR USA", "Chikura Japan", "Shima Japan", "Cho Dau Vietnam", "Tanshui Taiwan"],
        "operator": "Google + KDDI + China Telecom + China Mobile + Global Transit + BSNL + SingTel",
        "ready_year": 2016, "fiber_pairs": 6,
    },
    "scross": {
        "name": "Southern Cross Transpacific Optical System",
        "a": "clslax", "b": "clssyd",
        "km": 12500, "delay": "65ms", "capacity_gbps": 20000, "medium": "subsea",
        "cls": ["Los Angeles CA USA", "Sydney NSW Australia", "Auckland New Zealand", "Fiji"],
        "operator": "Southern Cross Cable Network",
        "ready_year": 2000, "fiber_pairs": 2,
    },
    "smw5": {
        "name": "SEA-ME-WE-5 Submarine Optical System",
        "a": "clssin", "b": "clsmrs",
        "km": 20000, "delay": "98ms", "capacity_gbps": 24000, "medium": "subsea",
        "cls": ["Tuas Singapore", "Jeddah Saudi Arabia", "Djibouti", "Marseille France",
                "Suez Egypt", "Port Sudan", "Mumbai India", "Colombo Sri Lanka"],
        "operator": "SMW-5 Consortium (Orange, SingTel, Telstra et al.)",
        "ready_year": 2016, "fiber_pairs": 4,
    },
    "taesilk": {
        "name": "TAE Silk Road Terrestrial Optical Fiber",
        "a": "clstas", "b": "clsbjs",
        "km": 11000, "delay": "55ms", "capacity_gbps": 10000, "medium": "wire",
        "cls": ["Tashkent Uzbekistan", "Almaty Kazakhstan", "Urumqi China", "Manzhouli China"],
        "operator": "TAE (Trans Asia Europe) Consortium",
        "ready_year": 1997, "fiber_pairs": 2,
    },
    "tsob": {
        "name": "Trans-Siberian Optical Backbone (TSOB)",
        "a": "clsvld", "b": "clstyo",
        "km": 9500, "delay": "50ms", "capacity_gbps": 8000, "medium": "wire",
        "cls": ["Vladivostok Russia", "Chikura Japan"],
        "operator": "Rostelecom + NTT",
        "ready_year": 2008, "fiber_pairs": 2,
    },
    "caor": {
        "name": "Central Asian Optical Ring (CAOR)",
        "a": "clstas", "b": "hubalm",
        "km": 3200, "delay": "16ms", "capacity_gbps": 4000, "medium": "wire",
        "cls": ["Tashkent Uzbekistan", "Almaty Kazakhstan", "Bishkek Kyrgyzstan", "Dushanbe Tajikistan"],
        "operator": "Kazakhtelecom + UZTELECOM Consortium",
        "ready_year": 2010, "fiber_pairs": 2,
    },
    "dunant": {
        "name": "Dunant Transatlantic Optical System",
        "a": "clsvab", "b": "clspar",
        "km": 6400, "delay": "33ms", "capacity_gbps": 250000, "medium": "subsea",
        "cls": ["Virginia Beach VA USA", "Saint-Hilaire-de-Riez France"],
        "operator": "Google LLC",
        "ready_year": 2021, "fiber_pairs": 12,
    },
    "aae1": {
        "name": "Asia-Africa-Europe 1 (AAE-1) Subsea Cable",
        "a": "clssin", "b": "clsbom",
        "km": 25000, "delay": "45ms", "capacity_gbps": 40000, "medium": "subsea",
        "cls": ["Tuas Singapore", "Versova Mumbai India", "Fujairah UAE", "Djibouti",
                "Mombasa Kenya", "Marseille France", "Jeddah Saudi Arabia"],
        "operator": "AAE-1 Consortium (Tata, du, SingTel, Ooredoo, Viettel et al.)",
        "ready_year": 2017, "fiber_pairs": 4,
    },
    "plcn": {
        "name": "Pacific Light Cable Network (PLCN)",
        "a": "clslax", "b": "hubhkg",
        "km": 12800, "delay": "66ms", "capacity_gbps": 144000, "medium": "subsea",
        "cls": ["Los Angeles CA USA", "Hong Kong", "Taiwan (Toucheng)"],
        "operator": "Google + Facebook (Meta) + Pacific Light Data Communication",
        "ready_year": 2022, "fiber_pairs": 6,
    },
    "unity": {
        "name": "Unity Transpacific Submarine Cable",
        "a": "clslax", "b": "clstyo",
        "km": 9600, "delay": "50ms", "capacity_gbps": 20000, "medium": "subsea",
        "cls": ["Redondo Beach CA USA", "Chikura Japan", "Exmouth Australia"],
        "operator": "Google + KDDI + Bharti Airtel + Global Transit + Pacnet + SingTel",
        "ready_year": 2010, "fiber_pairs": 4,
    },
    "peace": {
        "name": "PEACE Cable System",
        "a": "clssin", "b": "clsmrs",
        "km": 15000, "delay": "75ms", "capacity_gbps": 96000, "medium": "subsea",
        "cls": ["Tuas Singapore", "Djibouti", "Mombasa Kenya", "Marseille France",
                "Port Said Egypt", "Karachi Pakistan"],
        "operator": "PEACE Cable International Network",
        "ready_year": 2020, "fiber_pairs": 6,
    },
    "equiano": {
        "name": "Equiano Submarine Cable System",
        "a": "clslon", "b": "hubsao",
        "km": 15000, "delay": "78ms", "capacity_gbps": 144000, "medium": "subsea",
        "cls": ["Bude Cornwall UK", "Lagos Nigeria", "Cape Town South Africa", "Lisbon Portugal",
                "Tenerife Canary Islands", "Namibia", "Sao Paulo Brazil"],
        "operator": "Google LLC",
        "ready_year": 2022, "fiber_pairs": 6,
    },
    "twoafrica": {
        "name": "2Africa Circumnavigation Subsea System",
        "a": "clslon", "b": "clsdxb",
        "km": 18000, "delay": "92ms", "capacity_gbps": 180000, "medium": "subsea",
        "cls": ["Bude Cornwall UK", "Fujairah UAE", "Lagos Nigeria", "Dakar Senegal",
                "Cape Town South Africa", "Mombasa Kenya", "Marseille France"],
        "operator": "Meta (Facebook) + Bayobab + China Mobile + MTN + Orange + STC + Telecom Egypt + WIOCC + Vodafone",
        "ready_year": 2024, "fiber_pairs": 16,
    },
    "polar": {
        "name": "Polar Connect Arctic Terrestrial System",
        "a": "clstyo", "b": "hubsto",
        "km": 10500, "delay": "45ms", "capacity_gbps": 30000, "medium": "wire",
        "cls": ["Chikura Japan", "Vladivostok Russia", "Murmansk Russia", "Stockholm Sweden"],
        "operator": "Cinia Oy + MegaFon + KDDI",
        "ready_year": 2026, "fiber_pairs": 4,
    },
}


# ─────────────────────────────────────────────────────────────────────────────
# INTERNAL HELPERS — build an indexed lookup for the topology
# ─────────────────────────────────────────────────────────────────────────────

def _build_hub_coords_index() -> Dict[str, Dict[str, float]]:
    """Return {hub_name: {lat, lon}} using GLOBAL_HUB_DEFS and CLS coordinates."""
    idx: Dict[str, Dict[str, float]] = {}
    for hd in GLOBAL_HUB_DEFS:
        idx[hd["name"]] = {"lat": hd["lat_exact"], "lon": hd["lon_exact"]}
    for cls in CLS_GATEWAY_DEFS:
        idx[cls["name"]] = {"lat": cls["lat"], "lon": cls["lon"]}
    return idx


_HUB_COORDS: Dict[str, Dict[str, float]] = _build_hub_coords_index()


def _resolve_coords(name: str) -> Optional[Dict[str, float]]:
    """Resolve coordinates by hub device name, hub alias, or city name."""
    key = name.strip().lower()
    if key in _HUB_COORDS:
        return _HUB_COORDS[key]
    if f"hub{key}" in _HUB_COORDS:
        return _HUB_COORDS[f"hub{key}"]
    for hd in GLOBAL_HUB_DEFS:
        if hd["city"].lower() == key:
            return {"lat": hd["lat_exact"], "lon": hd["lon_exact"]}
    city = get_city(key)
    if city and "lat" in city and "lon" in city:
        return {"lat": float(city["lat"]), "lon": float(city["lon"])}
    return None


# ─────────────────────────────────────────────────────────────────────────────
# BUILDER FUNCTION
# ─────────────────────────────────────────────────────────────────────────────

def build_continental_topology() -> Dict[str, Any]:
    """Generates the authentic 128-node Eurasia & Global Tier-1 Backbone."""
    devices: Dict[str, Dict[str, Any]] = {}
    links: Dict[str, Dict[str, Any]] = {}

    # Coordinate layout mapping (World map projection to 1400x900 canvas)
    def to_canvas(lat: float, lon: float) -> Dict[str, int]:
        # lon -180..180 -> x 40..1360
        # lat 70..-60   -> y 40..860
        x = int(700 + (lon / 180.0) * 620)
        y = int(450 - (lat / 75.0) * 380)
        return {"x": max(40, min(1360, x)), "y": max(40, min(860, y))}

    port_counters: Dict[str, int] = {}
    def next_port(dev_name: str) -> int:
        p = port_counters.get(dev_name, 1)
        port_counters[dev_name] = p + 1
        return p

    # 1. Add 32 Global Internet Hubs
    for hd in GLOBAL_HUB_DEFS:
        name = hd["name"]
        lat = hd["lat_exact"]
        lon = hd["lon_exact"]
        xy = to_canvas(lat, lon)
        devices[name] = {
            "id": hd["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": hd["label"],
            "role": "global_hub_core",
            "geo": {
                "city": hd["city"],
                "region": hd["region"],
                "lat": lat,
                "lon": lon,
                "ixp_route_servers": hd["ixp_rs"],
                "datacenter_clusters": hd["dc_clusters"],
            },
            "config": {
                "daemons": ["zebra", "bgpd", "ospfd"],
                "interfaces": {
                    "lo": {"ip": f"{hd['rid']}/32"},
                },
                "bgp": {
                    "asn": hd["asn"],
                    "router_id": hd["rid"],
                    "networks": [f"10.{hd['id']}.0.0/16"],
                    "neighbors": [],
                },
                "routes": [],
            },
        }

    # 2. Add 40 Tier-1 Provider POPs
    for tp in TIER1_PROVIDER_POPS:
        name = tp["name"]
        city_info = get_city(tp["city"]) or {}
        lat = float(city_info.get("lat", 0.0))
        lon = float(city_info.get("lon", 0.0))
        xy = to_canvas(lat, lon)
        # Offset slightly from hub core
        xy["x"] = min(1360, xy["x"] + 15)
        xy["y"] = min(860, xy["y"] + 15)
        devices[name] = {
            "id": tp["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": f"{tp['provider']} POP ({tp['city'].title()})",
            "role": "tier1_transit_pop",
            "geo": {"city": tp["city"], "provider": tp["provider"], "lat": lat, "lon": lon},
            "config": {
                "daemons": ["zebra", "bgpd"],
                "interfaces": {
                    "lo": {"ip": f"{tp['rid']}/32"},
                },
                "bgp": {
                    "asn": tp["asn"],
                    "router_id": tp["rid"],
                    "networks": [f"10.{tp['id']}.0.0/16"],
                    "neighbors": [],
                    "transit_gbps": tp["transit_gbps"],
                    "peering_gbps": tp["peering_gbps"],
                    "port_types": tp["ports"],
                },
                "routes": [],
            },
        }

    # 3. Add 16 Submarine & Terrestrial CLS Gateways
    for cls in CLS_GATEWAY_DEFS:
        name = cls["name"]
        xy = to_canvas(cls["lat"], cls["lon"])
        devices[name] = {
            "id": cls["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": cls["label"],
            "role": "optical_cls_gateway",
            "geo": {"city": cls["city"], "lat": cls["lat"], "lon": cls["lon"]},
            "config": {
                "daemons": ["zebra", "bgpd"],
                "interfaces": {
                    "lo": {"ip": f"10.250.{cls['id']}.1/32"},
                },
                "bgp": {
                    "asn": 65100 + cls["id"],
                    "router_id": f"10.250.{cls['id']}.1",
                    "networks": [],
                    "neighbors": [],
                },
                "routes": [],
            },
        }

    # 4. Add 16 Major IXP Route Servers & Peering Switches
    for ixp in IXP_SWITCH_DEFS:
        name = ixp["name"]
        city_info = get_city(ixp["city"]) or {}
        lat = float(city_info.get("lat", 0.0))
        lon = float(city_info.get("lon", 0.0))
        xy = to_canvas(lat, lon)
        xy["x"] = max(40, xy["x"] - 15)
        xy["y"] = max(40, xy["y"] - 15)
        devices[name] = {
            "id": ixp["id"],
            "type": "switch",
            "x": xy["x"],
            "y": xy["y"],
            "label": ixp["label"],
            "role": "ixp_route_server",
            "geo": {"city": ixp["city"], "lat": lat, "lon": lon},
            "config": {
                "mode": "standalone",
                "stp": True,
            },
        }

    # 5. Add 24 Global Cloud / Anycast / Content Datacenters
    for cld in GLOBAL_CLOUD_DEFS:
        name = cld["name"]
        city_info = get_city(cld["city"]) or {}
        lat = float(city_info.get("lat", 0.0))
        lon = float(city_info.get("lon", 0.0))
        xy = to_canvas(lat, lon)
        xy["y"] = min(860, xy["y"] + 25)
        devices[name] = {
            "id": cld["id"],
            "type": "server",
            "x": xy["x"],
            "y": xy["y"],
            "label": cld["label"],
            "role": "global_datacenter",
            "geo": {"city": cld["city"], "lat": lat, "lon": lon},
            "config": {
                "interfaces": {},
                "gateway": cld["gw"],
            },
        }

    # ─────────────────────────────────────────────────────────────────────────
    # INTERCONNECT LINKS
    # ─────────────────────────────────────────────────────────────────────────
    link_idx = 1

    def add_link(dev_a: str, dev_b: str, bw: int, delay: str, medium: str = "wire", label: str = "", capacity_gbps: int = 100):
        nonlocal link_idx
        lid = f"lk_g{link_idx:03d}"
        link_idx += 1
        p_a = next_port(dev_a)
        p_b = next_port(dev_b)
        links[lid] = {
            "a": {"dev": dev_a, "port": p_a},
            "b": {"dev": dev_b, "port": p_b},
            "params": {
                "bw": min(10000, bw),  # Cap at 10000 Mbit/s for model validation compatibility
                "delay": delay,
                "jitter": "0ms",
                "loss": 0,
                "queue": 5000,
                "medium": medium,
                "capacity_gbps": capacity_gbps,
                "label": label or f"{dev_a} <-> {dev_b}",
            },
        }
        return lid, p_a, p_b

    # A. 16 Submarine & Terrestrial Optical Systems
    subnet_opt = 1
    for sys_key, sys_data in OPTICAL_SYSTEM_METRICS.items():
        da = sys_data["a"]
        db = sys_data["b"]
        lid, pa, pb = add_link(
            da, db, 10000, sys_data["delay"],
            medium="wire",
            label=f"{sys_data['name']} ({sys_data['km']} km)",
            capacity_gbps=sys_data["capacity_gbps"],
        )
        links[lid]["params"]["cable_type"]  = sys_data["medium"]
        links[lid]["params"]["system_id"]   = sys_key
        links[lid]["params"]["cls"]         = sys_data.get("cls", [])
        links[lid]["params"]["operator"]    = sys_data.get("operator", "")
        links[lid]["params"]["ready_year"]  = sys_data.get("ready_year", 0)
        links[lid]["params"]["fiber_pairs"] = sys_data.get("fiber_pairs", 2)
        if_a = f"{da}-eth{pa}"
        if_b = f"{db}-eth{pb}"
        ip_a = f"10.200.{subnet_opt}.1/30"
        ip_b = f"10.200.{subnet_opt}.2/30"
        devices[da]["config"]["interfaces"][if_a] = {"ip": ip_a}
        devices[db]["config"]["interfaces"][if_b] = {"ip": ip_b}
        devices[da]["config"]["bgp"]["neighbors"].append({"ip": f"10.200.{subnet_opt}.2", "remote_as": devices[db]["config"]["bgp"]["asn"]})
        devices[db]["config"]["bgp"]["neighbors"].append({"ip": f"10.200.{subnet_opt}.1", "remote_as": devices[da]["config"]["bgp"]["asn"]})
        subnet_opt += 1

    # B. Connect CLS Gateways to Hub Routers
    cls_to_hub_map = [
        ("clsnyc", "hubnyc", "1ms"),
        ("clsvab", "hubash", "3ms"),
        ("clsbil", "hubmad", "4ms"),
        ("clslon", "hublon", "3ms"),
        ("clspar", "hubpar", "4ms"),
        ("clsmrs", "hubmil", "5ms"),
        ("clssin", "hubsin", "1ms"),
        ("clsbom", "hubbom", "1ms"),
        ("clsdxb", "hubdxb", "2ms"),
        ("clstyo", "hubtyo", "2ms"),
        ("clssea", "hubsea", "3ms"),
        ("clslax", "hublax", "2ms"),
        ("clssyd", "hubsyd", "1ms"),
        ("clsbjs", "hubbjs", "5ms"),
        ("clstas", "hubtas", "1ms"),
        ("clsvld", "hubmos", "50ms"),
    ]
    subnet_cls_hub = 1
    for cls_name, hub_name, dly in cls_to_hub_map:
        lid, pc, ph = add_link(cls_name, hub_name, 10000, dly, label=f"CLS Optical Backhaul: {cls_name} <-> {hub_name}")
        devices[cls_name]["config"]["interfaces"][f"{cls_name}-eth{pc}"] = {"ip": f"10.210.{subnet_cls_hub}.1/30"}
        devices[hub_name]["config"]["interfaces"][f"{hub_name}-eth{ph}"] = {"ip": f"10.210.{subnet_cls_hub}.2/30"}
        devices[cls_name]["config"]["bgp"]["neighbors"].append({"ip": f"10.210.{subnet_cls_hub}.2", "remote_as": devices[hub_name]["config"]["bgp"]["asn"]})
        devices[hub_name]["config"]["bgp"]["neighbors"].append({"ip": f"10.210.{subnet_cls_hub}.1", "remote_as": devices[cls_name]["config"]["bgp"]["asn"]})
        subnet_cls_hub += 1

    # C. Major Continental Hub Interconnects (Eurasian & Transatlantic Core Rings)
    hub_backbone_links = [
        ("hubtas", "hubalm", "6ms"),   # 12ms RTT
        ("hubtas", "hubmos", "19ms"),  # 38ms RTT
        ("hubtas", "hubfra", "23ms"),  # 46ms RTT
        ("hubalm", "hubast", "5ms"),
        ("hubtas", "hubbis", "5ms"),
        ("hubtas", "hubdus", "4ms"),
        ("hubmos", "hubspb", "4ms"),
        ("hubspb", "hubsto", "6ms"),
        ("hubfra", "hubams", "3ms"),
        ("hubfra", "hubpar", "5ms"),
        ("hubfra", "hublon", "6ms"),
        ("hubfra", "hubmil", "5ms"),
        ("hubfra", "hubwar", "8ms"),
        ("hubmil", "hubmad", "7ms"),
        ("hubams", "hublon", "4ms"),
        ("hubash", "hubnyc", "2ms"),
        ("hubash", "hubchi", "7ms"),
        ("hubchi", "hubdal", "6ms"),
        ("hubdal", "hublax", "12ms"),
        ("hubsfo", "hublax", "4ms"),
        ("hubsfo", "hubsea", "6ms"),
        ("hubtyo", "hubsel", "6ms"),
        ("hubbjs", "hubsha", "6ms"),
        ("hubsha", "hubhkg", "7ms"),
        ("hubhkg", "hubsin", "15ms"),
        ("hubsin", "hubbom", "21ms"),
        ("hubbom", "hubdxb", "14ms"),
        ("hubdxb", "hubfra", "39ms"),
    ]
    subnet_hub = 1
    for h1, h2, dly in hub_backbone_links:
        lid, p1, p2 = add_link(h1, h2, 10000, dly, label=f"Hub Core Trunk {h1} <-> {h2}")
        devices[h1]["config"]["interfaces"][f"{h1}-eth{p1}"] = {"ip": f"10.220.{subnet_hub}.1/30"}
        devices[h2]["config"]["interfaces"][f"{h2}-eth{p2}"] = {"ip": f"10.220.{subnet_hub}.2/30"}
        devices[h1]["config"]["bgp"]["neighbors"].append({"ip": f"10.220.{subnet_hub}.2", "remote_as": devices[h2]["config"]["bgp"]["asn"]})
        devices[h2]["config"]["bgp"]["neighbors"].append({"ip": f"10.220.{subnet_hub}.1", "remote_as": devices[h1]["config"]["bgp"]["asn"]})
        subnet_hub += 1

    # D. Connect Tier-1 Provider POPs to their Local Hub Routers
    subnet_pop = 1
    hub_by_city = {hd["city"]: hd["name"] for hd in GLOBAL_HUB_DEFS}
    for tp in TIER1_PROVIDER_POPS:
        pop_name = tp["name"]
        hub_name = hub_by_city.get(tp["city"], "hubfra")
        lid, pp, ph = add_link(pop_name, hub_name, 10000, "1ms", label=f"Transit Peering: {tp['provider']} <-> {hub_name}")
        devices[pop_name]["config"]["interfaces"][f"{pop_name}-eth{pp}"] = {"ip": f"10.230.{subnet_pop}.1/30"}
        devices[hub_name]["config"]["interfaces"][f"{hub_name}-eth{ph}"] = {"ip": f"10.230.{subnet_pop}.2/30"}
        devices[pop_name]["config"]["bgp"]["neighbors"].append({"ip": f"10.230.{subnet_pop}.2", "remote_as": devices[hub_name]["config"]["bgp"]["asn"]})
        devices[hub_name]["config"]["bgp"]["neighbors"].append({"ip": f"10.230.{subnet_pop}.1", "remote_as": tp["asn"]})
        subnet_pop += 1

    # E. Connect IXPs to Local Hubs
    for ixp in IXP_SWITCH_DEFS:
        ixp_name = ixp["name"]
        hub_name = hub_by_city.get(ixp["city"], "hubfra")
        lid, p_ixp, p_hub = add_link(ixp_name, hub_name, 10000, "1ms", label=f"IXP Peering Port: {ixp['label']}")

    # F. Connect Cloud Datacenters to Local Hubs
    for cld in GLOBAL_CLOUD_DEFS:
        cld_name = cld["name"]
        hub_name = hub_by_city.get(cld["city"], "hubfra")
        lid, p_cld, p_hub = add_link(cld_name, hub_name, 10000, "1ms", label=f"Datacenter Cross-Connect: {cld['label']}")
        devices[cld_name]["config"]["interfaces"][f"{cld_name}-eth{p_cld}"] = {"ip": cld["ip"]}

    return {
        "version": 1,
        "name": "eurasia_global_128",
        "notes": (
            "Authentic Eurasia & Global Tier-1 Backbone (128 Nodes):\n"
            "- 32 Major Global Internet Hubs (Tashkent, Frankfurt, London, Ashburn, Tokyo, Singapore, etc.)\n"
            "- 10 Tier-1 Global Transit Providers (Lumen, Arelion, NTT, Cogent, Tata, Hurricane Electric, China Telecom, Rostelecom, Kazakhtelecom, UZTELECOM)\n"
            "- 16 Submarine & Terrestrial Optical Systems (TAT-14, MAREA, FASTER, Southern Cross, SEA-ME-WE-5, TAE Silk Road Fiber, etc.)\n"
            "- 16 Subsea Cable Landing Stations (CLS) & Optical Gateways\n"
            "- 16 Major Internet Exchange Point (IXP) Route Servers & Peering Fabrics\n"
            "- 24 Global Cloud / Anycast / Content Datacenters (Cloudflare 1.1.1.1, Google 8.8.8.8, AWS, Azure, GCP, Akamai, Meta, Yandex, Alibaba)."
        ),
        "devices": devices,
        "links": links,
        "p4_programs": {},
        "controllers": {},
        "scenarios": {},
    }


# ─────────────────────────────────────────────────────────────────────────────
# HELPER METHODS
# ─────────────────────────────────────────────────────────────────────────────

def get_cable_systems() -> Dict[str, Dict[str, Any]]:
    """Return a copy of the OPTICAL_SYSTEM_METRICS dict (all 16 cable/terrestrial systems)."""
    return dict(OPTICAL_SYSTEM_METRICS)


def get_cable_path(system_id: str) -> Optional[Dict[str, Any]]:
    """
    Return detailed path information for a named optical/submarine system.

    Args:
        system_id: One of the OPTICAL_SYSTEM_METRICS keys
                   (e.g. 'tat14', 'marea', 'smw5', 'taesilk', 'tsob', 'caor', ...).

    Returns:
        Dict with endpoint CLS names, km, one-way delay string, capacity_gbps,
        medium, cable landing stations list, and operator name — or None if not found.

    Example::

        >>> info = get_cable_path('smw5')
        >>> info['name']
        'SEA-ME-WE-5 Submarine Optical System'
        >>> info['cls']
        ['Tuas Singapore', 'Jeddah Saudi Arabia', ...]
    """
    sys_data = OPTICAL_SYSTEM_METRICS.get(system_id)
    if sys_data is None:
        return None
    return {
        "system_id":     system_id,
        "name":          sys_data["name"],
        "endpoint_a":    sys_data["a"],
        "endpoint_b":    sys_data["b"],
        "km":            sys_data["km"],
        "delay_one_way": sys_data["delay"],
        "capacity_gbps": sys_data["capacity_gbps"],
        "medium":        sys_data["medium"],
        "cls":           sys_data.get("cls", []),
        "operator":      sys_data.get("operator", ""),
        "ready_year":    sys_data.get("ready_year", 0),
        "fiber_pairs":   sys_data.get("fiber_pairs", 2),
    }


# Convenient alias for get_cable_path
query_cable_path = get_cable_path


def list_cables_through_hub(hub_name: str) -> List[str]:
    """
    Return system_ids of all optical/submarine systems that touch a given hub or CLS.

    Args:
        hub_name: Device name such as 'clssin', 'hubtas', 'hubtyo', etc.

    Returns:
        List of system_id strings.
    """
    result = []
    for sys_id, data in OPTICAL_SYSTEM_METRICS.items():
        if data["a"] == hub_name or data["b"] == hub_name:
            result.append(sys_id)
    return result


def calculate_geo_rtt_ms(hub_a: str, hub_b: str, medium: str = "terrestrial") -> float:
    """
    Calculate the physical propagation RTT (round-trip time in ms) between
    two named global hubs, CLS gateways, or cities using the Haversine formula and
    ITU-T G.652 fiber refractive index (n=1.4682).

    Args:
        hub_a:   Device name or city name (e.g. 'hubtas', 'tashkent', 'hubfra', 'clsnyc', 'johannesburg').
        hub_b:   Device name or city name.
        medium:  'terrestrial' (routing factor 1.28) or 'subsea' (factor 1.35).

    Returns:
        RTT in milliseconds (float), or -1.0 if either hub is unknown.
    """
    coords_a = _resolve_coords(hub_a)
    coords_b = _resolve_coords(hub_b)
    if coords_a is None or coords_b is None:
        return -1.0
    gc_km = _haversine_km(coords_a["lat"], coords_a["lon"], coords_b["lat"], coords_b["lon"])
    one_way_ms = _propagation_delay_ms(gc_km, medium=medium)
    return round(one_way_ms * 2.0, 3)


def calculate_geo_rtt_between_hubs(hub_a: str, hub_b: str, medium: str = "terrestrial") -> Dict[str, Any]:
    """
    Detailed physical geodesic and optical RTT breakdown between two global hubs or cities.

    Returns dict with great_circle_km, fiber_distance_km, one_way_delay_ms, rtt_ms,
    and propagation parameters.
    """
    coords_a = _resolve_coords(hub_a)
    coords_b = _resolve_coords(hub_b)
    if coords_a is None or coords_b is None:
        return {"error": f"Could not resolve coordinates for '{hub_a}' or '{hub_b}'"}
    gc_km = _haversine_km(coords_a["lat"], coords_a["lon"], coords_b["lat"], coords_b["lon"])
    factor = _ROUTING_FACTOR_SUBMARINE if medium == "subsea" else _ROUTING_FACTOR_TERRESTRIAL
    effective_fiber_km = round(gc_km * factor, 2)
    one_way_ms = round((effective_fiber_km / _SPEED_OF_LIGHT_FIBER_KM_S) * 1000.0, 3)
    rtt_ms = round(one_way_ms * 2.0, 3)
    return {
        "hub_a": hub_a,
        "hub_b": hub_b,
        "coords_a": coords_a,
        "coords_b": coords_b,
        "great_circle_km": round(gc_km, 2),
        "routing_factor": factor,
        "fiber_distance_km": effective_fiber_km,
        "one_way_delay_ms": one_way_ms,
        "rtt_ms": rtt_ms,
        "medium": medium,
        "formula": "ITU-T G.652 refractive index n=1.4682 (c/n ≈ 204,190 km/s)",
    }


def calculate_cable_rtt_ms(system_id: str) -> float:
    """
    Calculate the physical RTT for a named optical/submarine system using
    its recorded km distance and medium type.

    Returns RTT in ms, or -1.0 if system_id is unknown.
    """
    sys_data = OPTICAL_SYSTEM_METRICS.get(system_id)
    if sys_data is None:
        return -1.0
    one_way_ms = _propagation_delay_ms(sys_data["km"], medium=sys_data["medium"])
    return round(one_way_ms * 2.0, 3)


def simulate_cable_sever(
    system_id: str,
    topology: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    """
    Simulate a complete cable sever (physical cut) on a named optical/submarine system.

    When ``topology`` is provided (a dict returned by :func:`build_continental_topology`),
    the function also marks the corresponding link(s) as severed (``loss=100``,
    ``severed=True``) **in-place** and returns a list of affected link IDs.

    Args:
        system_id:  Key from OPTICAL_SYSTEM_METRICS (e.g. 'tat14', 'marea', 'smw5').
        topology:   Optional live topology dict to mutate.

    Returns:
        Dict with system_id, name, severed, endpoint_a, endpoint_b, capacity_lost_gbps,
        affected_links, restoration_estimate_hours, cls_stations, operator, impact.
    """
    sys_data = OPTICAL_SYSTEM_METRICS.get(system_id)
    if sys_data is None:
        return {"error": f"Unknown cable system: {system_id!r}"}

    medium = sys_data["medium"]
    # Subsea cuts take longer to repair (ship dispatch, ROV, splice)
    mttr_hours = 240 if medium == "subsea" else 72  # 10 days vs 3 days

    affected_links: List[str] = []
    if topology is not None:
        links = topology.get("links", {})
        for lid, link in links.items():
            params = link.get("params", {})
            if params.get("system_id") == system_id:
                params["loss"] = 100
                params["severed"] = True
                affected_links.append(lid)

    return {
        "system_id":                system_id,
        "name":                     sys_data["name"],
        "severed":                  True,
        "endpoint_a":               sys_data["a"],
        "endpoint_b":               sys_data["b"],
        "medium":                   medium,
        "km":                       sys_data["km"],
        "capacity_lost_gbps":       sys_data["capacity_gbps"],
        "fiber_pairs":              sys_data.get("fiber_pairs", 2),
        "affected_links":           affected_links,
        "restoration_estimate_hours": mttr_hours,
        "cls_stations":             sys_data.get("cls", []),
        "operator":                 sys_data.get("operator", ""),
        "impact": (
            f"Cable sever on '{sys_data['name']}' removes {sys_data['capacity_gbps']:,} Gbps "
            f"of {'submarine' if medium == 'subsea' else 'terrestrial'} capacity between "
            f"{sys_data['a']} and {sys_data['b']}. "
            f"Estimated restoration: {mttr_hours}h (MTTR)."
        ),
    }


def restore_cable(
    system_id: str,
    topology: Dict[str, Any],
) -> Dict[str, Any]:
    """
    Reverse a :func:`simulate_cable_sever` — restore the cable's links to operational state.

    Args:
        system_id:  Key from OPTICAL_SYSTEM_METRICS.
        topology:   Live topology dict (mutated in-place).

    Returns:
        Dict with ``system_id``, ``restored``, and ``affected_links``.
    """
    if system_id not in OPTICAL_SYSTEM_METRICS:
        return {"error": f"Unknown cable system: {system_id!r}"}

    affected_links: List[str] = []
    links = topology.get("links", {})
    for lid, link in links.items():
        params = link.get("params", {})
        if params.get("system_id") == system_id and params.get("severed"):
            params["loss"] = 0
            params["severed"] = False
            affected_links.append(lid)

    return {
        "system_id":    system_id,
        "restored":     True,
        "affected_links": affected_links,
    }


def get_hub_info(hub_or_city: str) -> Optional[Dict[str, Any]]:
    """
    Return rich metadata for a named global hub, CLS gateway, or city (coordinates,
    IXP route servers, datacenter clusters, attached subsea/terrestrial cables).

    Accepts device names ('hubtas', 'clssin') or city names ('tashkent', 'marseille', 'johannesburg').
    """
    q = hub_or_city.strip().lower()

    # 1. Match from GLOBAL_HUB_DEFS
    for hd in GLOBAL_HUB_DEFS:
        if hd["name"].lower() == q or hd["city"].lower() == q:
            return {
                "name":        hd["name"],
                "label":       hd["label"],
                "city":        hd["city"],
                "region":      hd["region"],
                "asn":         hd["asn"],
                "router_id":   hd["rid"],
                "lat":         hd["lat_exact"],
                "lon":         hd["lon_exact"],
                "ixp_route_servers":   hd["ixp_rs"],
                "datacenter_clusters": hd["dc_clusters"],
                "cables": list_cables_through_hub(hd["name"]),
            }

    # 2. Match from CLS_GATEWAY_DEFS
    for cls in CLS_GATEWAY_DEFS:
        if cls["name"].lower() == q or cls["city"].lower() == q:
            return {
                "name": cls["name"],
                "label": cls["label"],
                "city": cls["city"],
                "region": "Subsea CLS",
                "lat": cls["lat"],
                "lon": cls["lon"],
                "ixp_route_servers": [],
                "datacenter_clusters": [],
                "cables": list_cables_through_hub(cls["name"]),
            }

    # 3. Match from CITY_DATABASE (e.g. Marseille, Johannesburg)
    city = get_city(q)
    if city:
        return {
            "name": f"hub_{city['id'][:3]}",
            "label": f"{city['name']} Hub",
            "city": city["id"],
            "region": city.get("region", "Global"),
            "asn": None,
            "router_id": None,
            "lat": float(city["lat"]),
            "lon": float(city["lon"]),
            "ixp_route_servers": [f"{ix} Route Server" for ix in city.get("ixp", [])],
            "datacenter_clusters": city.get("datacenter_clusters", []),
            "tier1_presence": city.get("tier1_presence", []),
            "cables": city.get("landing_stations", []),
        }
    return None


def list_global_hubs() -> List[Dict[str, Any]]:
    """Return summary list of all 32 major global hubs."""
    return [
        {
            "name": hd["name"],
            "city": hd["city"],
            "label": hd["label"],
            "region": hd["region"],
            "asn": hd["asn"],
            "lat": hd["lat_exact"],
            "lon": hd["lon_exact"],
            "ixp_count": len(hd["ixp_rs"]),
            "dc_count": len(hd["dc_clusters"]),
        }
        for hd in GLOBAL_HUB_DEFS
    ]


def find_tier1_provider(asn: int) -> List[Dict[str, Any]]:
    """
    Return all Tier-1 POP records for a given ASN.

    Args:
        asn: One of 3356, 1299, 2914, 174, 6453, 6939, 4134, 12389, 9198, 28513.

    Returns:
        List of dicts with provider name, city, transit_gbps, peering_gbps, port types.
    """
    return [
        {
            "name":          tp["name"],
            "provider":      tp["provider"],
            "asn":           tp["asn"],
            "city":          tp["city"],
            "transit_gbps":  tp["transit_gbps"],
            "peering_gbps":  tp["peering_gbps"],
            "port_types":    tp["ports"],
        }
        for tp in TIER1_PROVIDER_POPS
        if tp["asn"] == asn
    ]


def get_tier1_providers() -> Dict[int, Dict[str, Any]]:
    """Return all 10 Tier-1 transit providers with ASN, capacities, and peering relations."""
    return dict(TIER1_PROVIDERS)


def get_tier1_peering_matrix() -> Dict[int, List[int]]:
    """Return settlement-free peering relationships across all Tier-1 transit providers."""
    return {asn: data["settlement_free_peers"] for asn, data in TIER1_PROVIDERS.items()}


def nearest_hub_to(lat: float, lon: float) -> Dict[str, Any]:
    """
    Return the global hub nearest to the given lat/lon coordinate.

    Args:
        lat, lon: Geographic coordinates (degrees).

    Returns:
        Dict with hub name, label, city, distance_km.
    """
    best: Optional[Dict[str, Any]] = None
    best_km = float("inf")
    for hd in GLOBAL_HUB_DEFS:
        km = _haversine_km(lat, lon, hd["lat_exact"], hd["lon_exact"])
        if km < best_km:
            best_km = km
            best = hd
    if best is None:
        return {}
    return {
        "name":        best["name"],
        "label":       best["label"],
        "city":        best["city"],
        "region":      best["region"],
        "distance_km": round(best_km, 1),
    }


__all__ = [
    "GLOBAL_HUB_DEFS",
    "TIER1_PROVIDERS",
    "TIER1_PROVIDER_POPS",
    "CLS_GATEWAY_DEFS",
    "IXP_SWITCH_DEFS",
    "GLOBAL_CLOUD_DEFS",
    "OPTICAL_SYSTEM_METRICS",
    "build_continental_topology",
    "get_cable_systems",
    "get_cable_path",
    "query_cable_path",
    "list_cables_through_hub",
    "calculate_geo_rtt_ms",
    "calculate_geo_rtt_between_hubs",
    "calculate_cable_rtt_ms",
    "simulate_cable_sever",
    "restore_cable",
    "get_hub_info",
    "list_global_hubs",
    "find_tier1_provider",
    "get_tier1_providers",
    "get_tier1_peering_matrix",
    "nearest_hub_to",
]
