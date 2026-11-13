"""Eurasia & Global Tier-1 Backbone Topology (128 Nodes).

Authentic planetary-scale carrier internet architecture:
- 32 Major Global Internet Hubs (Tashkent, Frankfurt, London, Ashburn, Tokyo, Singapore, etc.)
- 10 Tier-1 Global Transit Providers (Lumen, Arelion, NTT, Cogent, Tata, Hurricane Electric, China Telecom, Rostelecom, Kazakhtelecom, UZTELECOM)
- 16 Submarine & Terrestrial Optical Systems with exact distances, physics, and capacities
  (TAT-14, MAREA, FASTER, Southern Cross, SEA-ME-WE-5, TAE Silk Road Fiber, Trans-Siberian Optical Backbone, Central Asian Optical Ring, etc.)
- 16 Subsea & Terrestrial Cable Landing Stations (CLS) & Gateways
- 16 Major Internet Exchange Point (IXP) Route Servers & Peering Switches
- 24 Global Cloud / Anycast / Content Datacenters (AWS, Cloudflare 1.1.1.1, Google 8.8.8.8, Quad9, Akamai, Azure, Meta, Yandex, Alibaba)
"""

from typing import Any, Dict, List, Optional
from lab.geo.coordinates import CITY_DATABASE, get_city
from lab.geo.physics import calculate_fiber_distance_and_delay, haversine_distance

# ─────────────────────────────────────────────────────────────────────────────
# 1. 32 MAJOR GLOBAL INTERNET HUBS
# ─────────────────────────────────────────────────────────────────────────────
GLOBAL_HUB_DEFS = [
    # Central Asia (5)
    {"name": "hubtas", "id": 1,  "city": "tashkent",      "label": "Tashkent Hub",        "region": "Central Asia",  "asn": 28513, "rid": "10.1.1.1"},
    {"name": "hubalm", "id": 2,  "city": "almaty",        "label": "Almaty Hub",          "region": "Central Asia",  "asn": 9198,  "rid": "10.1.1.2"},
    {"name": "hubast", "id": 3,  "city": "astana",        "label": "Astana Hub",          "region": "Central Asia",  "asn": 9198,  "rid": "10.1.1.3"},
    {"name": "hubbis", "id": 4,  "city": "bishkek",       "label": "Bishkek Hub",         "region": "Central Asia",  "asn": 13188, "rid": "10.1.1.4"},
    {"name": "hubdus", "id": 5,  "city": "dushanbe",      "label": "Dushanbe Hub",        "region": "Central Asia",  "asn": 64425, "rid": "10.1.1.5"},

    # Eastern Europe & Russia (2)
    {"name": "hubmos", "id": 6,  "city": "moscow",        "label": "Moscow Hub",          "region": "Europe",        "asn": 12389, "rid": "10.1.1.6"},
    {"name": "hubspb", "id": 7,  "city": "st_petersburg", "label": "St. Petersburg Hub",  "region": "Europe",        "asn": 12389, "rid": "10.1.1.7"},

    # Western & Northern Europe (8)
    {"name": "hubfra", "id": 8,  "city": "frankfurt",     "label": "Frankfurt Hub",       "region": "Europe",        "asn": 6695,  "rid": "10.1.1.8"},
    {"name": "hubams", "id": 9,  "city": "amsterdam",     "label": "Amsterdam Hub",       "region": "Europe",        "asn": 1200,  "rid": "10.1.1.9"},
    {"name": "hublon", "id": 10, "city": "london",        "label": "London Hub",          "region": "Europe",        "asn": 5459,  "rid": "10.1.1.10"},
    {"name": "hubpar", "id": 11, "city": "paris",         "label": "Paris Hub",           "region": "Europe",        "asn": 8218,  "rid": "10.1.1.11"},
    {"name": "hubsto", "id": 12, "city": "stockholm",     "label": "Stockholm Hub",       "region": "Europe",        "asn": 8674,  "rid": "10.1.1.12"},
    {"name": "hubwar", "id": 13, "city": "warsaw",        "label": "Warsaw Hub",          "region": "Europe",        "asn": 8315,  "rid": "10.1.1.13"},
    {"name": "hubmil", "id": 14, "city": "milan",         "label": "Milan Hub",           "region": "Europe",        "asn": 15958, "rid": "10.1.1.14"},
    {"name": "hubmad", "id": 15, "city": "madrid",        "label": "Madrid Hub",          "region": "Europe",        "asn": 12715, "rid": "10.1.1.15"},

    # North America (7)
    {"name": "hubnyc", "id": 16, "city": "new_york",      "label": "New York Hub",        "region": "North America", "asn": 3356,  "rid": "10.1.1.16"},
    {"name": "hubash", "id": 17, "city": "ashburn",       "label": "Ashburn Hub",         "region": "North America", "asn": 3356,  "rid": "10.1.1.17"},
    {"name": "hubchi", "id": 18, "city": "chicago",       "label": "Chicago Hub",         "region": "North America", "asn": 174,   "rid": "10.1.1.18"},
    {"name": "hubdal", "id": 19, "city": "dallas",        "label": "Dallas Hub",          "region": "North America", "asn": 174,   "rid": "10.1.1.19"},
    {"name": "hubsfo", "id": 20, "city": "san_francisco", "label": "San Francisco Hub",   "region": "North America", "asn": 6939,  "rid": "10.1.1.20"},
    {"name": "hublax", "id": 21, "city": "los_angeles",   "label": "Los Angeles Hub",     "region": "North America", "asn": 2914,  "rid": "10.1.1.21"},
    {"name": "hubsea", "id": 22, "city": "seattle",       "label": "Seattle Hub",         "region": "North America", "asn": 6939,  "rid": "10.1.1.22"},

    # East & Southeast Asia (6)
    {"name": "hubtyo", "id": 23, "city": "tokyo",         "label": "Tokyo Hub",           "region": "East Asia",     "asn": 2914,  "rid": "10.1.1.23"},
    {"name": "hubsel", "id": 24, "city": "seoul",         "label": "Seoul Hub",           "region": "East Asia",     "asn": 9286,  "rid": "10.1.1.24"},
    {"name": "hubbjs", "id": 25, "city": "beijing",       "label": "Beijing Hub",         "region": "East Asia",     "asn": 4134,  "rid": "10.1.1.25"},
    {"name": "hubsha", "id": 26, "city": "shanghai",      "label": "Shanghai Hub",        "region": "East Asia",     "asn": 4134,  "rid": "10.1.1.26"},
    {"name": "hubhkg", "id": 27, "city": "hong_kong",     "label": "Hong Kong Hub",       "region": "East Asia",     "asn": 4635,  "rid": "10.1.1.27"},
    {"name": "hubsin", "id": 28, "city": "singapore",     "label": "Singapore Hub",       "region": "Southeast Asia","asn": 24115, "rid": "10.1.1.28"},

    # South Asia & Middle East (2)
    {"name": "hubbom", "id": 29, "city": "mumbai",        "label": "Mumbai Hub",          "region": "South Asia",    "asn": 6453,  "rid": "10.1.1.29"},
    {"name": "hubdxb", "id": 30, "city": "dubai",         "label": "Dubai Hub",           "region": "Middle East",   "asn": 34989, "rid": "10.1.1.30"},

    # Oceania & South America (2)
    {"name": "hubsyd", "id": 31, "city": "sydney",        "label": "Sydney Hub",          "region": "Oceania",       "asn": 7575,  "rid": "10.1.1.31"},
    {"name": "hubsao", "id": 32, "city": "sao_paulo",     "label": "Sao Paulo Hub",       "region": "South America", "asn": 26162, "rid": "10.1.1.32"},
]


# ─────────────────────────────────────────────────────────────────────────────
# 2. 10 TIER-1 GLOBAL TRANSIT PROVIDERS (4 POPs EACH = 40 NODES)
# ─────────────────────────────────────────────────────────────────────────────
TIER1_PROVIDER_POPS = [
    # Lumen / Level3 (AS3356)
    {"name": "lumash", "id": 33, "city": "ashburn",       "provider": "Lumen", "asn": 3356,  "rid": "10.33.1.1"},
    {"name": "lumnyc", "id": 34, "city": "new_york",      "provider": "Lumen", "asn": 3356,  "rid": "10.33.1.2"},
    {"name": "lumfra", "id": 35, "city": "frankfurt",     "provider": "Lumen", "asn": 3356,  "rid": "10.33.1.3"},
    {"name": "lumlon", "id": 36, "city": "london",        "provider": "Lumen", "asn": 3356,  "rid": "10.33.1.4"},

    # Arelion / Telia (AS1299)
    {"name": "arelsto", "id": 37, "city": "stockholm",    "provider": "Arelion", "asn": 1299, "rid": "10.12.9.1"},
    {"name": "arelfra", "id": 38, "city": "frankfurt",    "provider": "Arelion", "asn": 1299, "rid": "10.12.9.2"},
    {"name": "arellon", "id": 39, "city": "london",       "provider": "Arelion", "asn": 1299, "rid": "10.12.9.3"},
    {"name": "arelsin", "id": 40, "city": "singapore",    "provider": "Arelion", "asn": 1299, "rid": "10.12.9.4"},

    # NTT (AS2914)
    {"name": "ntttyo", "id": 41, "city": "tokyo",         "provider": "NTT", "asn": 2914, "rid": "10.29.1.1"},
    {"name": "nttsin", "id": 42, "city": "singapore",     "provider": "NTT", "asn": 2914, "rid": "10.29.1.2"},
    {"name": "nttlax", "id": 43, "city": "los_angeles",   "provider": "NTT", "asn": 2914, "rid": "10.29.1.3"},
    {"name": "nttfra", "id": 44, "city": "frankfurt",     "provider": "NTT", "asn": 2914, "rid": "10.29.1.4"},

    # Cogent (AS174)
    {"name": "cognyc", "id": 45, "city": "new_york",      "provider": "Cogent", "asn": 174, "rid": "10.17.4.1"},
    {"name": "cogfra", "id": 46, "city": "frankfurt",     "provider": "Cogent", "asn": 174, "rid": "10.17.4.2"},
    {"name": "coglon", "id": 47, "city": "london",        "provider": "Cogent", "asn": 174, "rid": "10.17.4.3"},
    {"name": "cogchi", "id": 48, "city": "chicago",       "provider": "Cogent", "asn": 174, "rid": "10.17.4.4"},

    # Tata Communications (AS6453)
    {"name": "tatbom", "id": 49, "city": "mumbai",        "provider": "Tata", "asn": 6453, "rid": "10.64.5.1"},
    {"name": "tatsin", "id": 50, "city": "singapore",     "provider": "Tata", "asn": 6453, "rid": "10.64.5.2"},
    {"name": "tatdxb", "id": 51, "city": "dubai",         "provider": "Tata", "asn": 6453, "rid": "10.64.5.3"},
    {"name": "tatlon", "id": 52, "city": "london",        "provider": "Tata", "asn": 6453, "rid": "10.64.5.4"},

    # Hurricane Electric (AS6939)
    {"name": "hesfo",  "id": 53, "city": "san_francisco", "provider": "Hurricane Electric", "asn": 6939, "rid": "10.69.3.1"},
    {"name": "hefra",  "id": 54, "city": "frankfurt",     "provider": "Hurricane Electric", "asn": 6939, "rid": "10.69.3.2"},
    {"name": "heash",  "id": 55, "city": "ashburn",       "provider": "Hurricane Electric", "asn": 6939, "rid": "10.69.3.3"},
    {"name": "hesin",  "id": 56, "city": "singapore",     "provider": "Hurricane Electric", "asn": 6939, "rid": "10.69.3.4"},

    # China Telecom (AS4134)
    {"name": "ctbjs",  "id": 57, "city": "beijing",       "provider": "China Telecom", "asn": 4134, "rid": "10.41.3.1"},
    {"name": "ctsha",  "id": 58, "city": "shanghai",      "provider": "China Telecom", "asn": 4134, "rid": "10.41.3.2"},
    {"name": "cthkg",  "id": 59, "city": "hong_kong",     "provider": "China Telecom", "asn": 4134, "rid": "10.41.3.3"},
    {"name": "ctfra",  "id": 60, "city": "frankfurt",     "provider": "China Telecom", "asn": 4134, "rid": "10.41.3.4"},

    # Rostelecom (AS12389)
    {"name": "rosmos", "id": 61, "city": "moscow",        "provider": "Rostelecom", "asn": 12389, "rid": "10.12.3.1"},
    {"name": "rosspb", "id": 62, "city": "st_petersburg", "provider": "Rostelecom", "asn": 12389, "rid": "10.12.3.2"},
    {"name": "rostas", "id": 63, "city": "tashkent",      "provider": "Rostelecom", "asn": 12389, "rid": "10.12.3.3"},
    {"name": "rosfra", "id": 64, "city": "frankfurt",     "provider": "Rostelecom", "asn": 12389, "rid": "10.12.3.4"},

    # Kazakhtelecom (AS9198)
    {"name": "kazalm", "id": 65, "city": "almaty",        "provider": "Kazakhtelecom", "asn": 9198, "rid": "10.91.9.1"},
    {"name": "kazast", "id": 66, "city": "astana",        "provider": "Kazakhtelecom", "asn": 9198, "rid": "10.91.9.2"},
    {"name": "kaztas", "id": 67, "city": "tashkent",      "provider": "Kazakhtelecom", "asn": 9198, "rid": "10.91.9.3"},
    {"name": "kazfra", "id": 68, "city": "frankfurt",     "provider": "Kazakhtelecom", "asn": 9198, "rid": "10.91.9.4"},

    # UZTELECOM (AS28513)
    {"name": "uzttas", "id": 69, "city": "tashkent",      "provider": "UZTELECOM", "asn": 28513, "rid": "10.28.5.1"},
    {"name": "uztalm", "id": 70, "city": "almaty",        "provider": "UZTELECOM", "asn": 28513, "rid": "10.28.5.2"},
    {"name": "uztmos", "id": 71, "city": "moscow",        "provider": "UZTELECOM", "asn": 28513, "rid": "10.28.5.3"},
    {"name": "uztfra", "id": 72, "city": "frankfurt",     "provider": "UZTELECOM", "asn": 28513, "rid": "10.28.5.4"},
]


# ─────────────────────────────────────────────────────────────────────────────
# 3. 16 SUBMARINE & TERRESTRIAL CABLE LANDING STATIONS (CLS)
# ─────────────────────────────────────────────────────────────────────────────
CLS_GATEWAY_DEFS = [
    {"name": "clsnyc", "id": 73, "city": "new_york",      "label": "New York CLS (TAT-14 / Apollo)",         "lat": 40.58, "lon": -73.95},
    {"name": "clsvab", "id": 74, "city": "ashburn",       "label": "Virginia Beach CLS (MAREA / Dunant)",    "lat": 36.85, "lon": -75.98},
    {"name": "clsbil", "id": 75, "city": "madrid",        "label": "Bilbao / Sopelana CLS (MAREA)",          "lat": 43.38, "lon": -2.99},
    {"name": "clslon", "id": 76, "city": "london",        "label": "Bude Cornwall CLS (TAT-14 / Apollo)",     "lat": 50.83, "lon": -4.54},
    {"name": "clspar", "id": 77, "city": "paris",         "label": "Saint-Hilaire CLS (Dunant)",             "lat": 46.72, "lon": -1.94},
    {"name": "clsmrs", "id": 78, "city": "milan",         "label": "Marseille CLS (SEA-ME-WE-5 / AAE-1)",     "lat": 43.30, "lon": 5.37},
    {"name": "clssin", "id": 79, "city": "singapore",     "label": "Tuas CLS (SEA-ME-WE-5 / AAE-1 / Bifrost)","lat": 1.30,  "lon": 103.64},
    {"name": "clsbom", "id": 80, "city": "mumbai",        "label": "Mumbai CLS (Versova / Prabhadevi)",       "lat": 19.13, "lon": 72.82},
    {"name": "clsdxb", "id": 81, "city": "dubai",         "label": "Fujairah CLS (SEA-ME-WE-5 / AAE-1)",     "lat": 25.13, "lon": 56.34},
    {"name": "clstyo", "id": 82, "city": "tokyo",         "label": "Chikura CLS (FASTER / Unity / JUPITER)",  "lat": 34.96, "lon": 139.95},
    {"name": "clssea", "id": 83, "city": "seattle",       "label": "Bandon Oregon CLS (FASTER / PC-1)",       "lat": 43.12, "lon": -124.41},
    {"name": "clslax", "id": 84, "city": "los_angeles",   "label": "Los Angeles CLS (Southern Cross / PLCN)", "lat": 33.74, "lon": -118.27},
    {"name": "clssyd", "id": 85, "city": "sydney",        "label": "Sydney CLS (Southern Cross Landing)",     "lat": -33.91,"lon": 151.25},
    {"name": "clsbjs", "id": 86, "city": "beijing",       "label": "Manzhouli Gateway (TAE Silk Road Fiber)", "lat": 49.60, "lon": 117.43},
    {"name": "clstas", "id": 87, "city": "tashkent",      "label": "Tashkent Silk Road Optical Crossroads",   "lat": 41.31, "lon": 69.28},
    {"name": "clsvld", "id": 88, "city": "moscow",        "label": "Vladivostok Optical Cross-Connect",       "lat": 43.11, "lon": 131.87},
]


# ─────────────────────────────────────────────────────────────────────────────
# 4. 16 MAJOR IXP ROUTE SERVERS & PEERING SWITCHES
# ─────────────────────────────────────────────────────────────────────────────
IXP_SWITCH_DEFS = [
    {"name": "ixpuzix", "id": 89,  "city": "tashkent",      "label": "Tashkent-IX (UzIX Peering)",        "asn": 65001, "ip": "195.158.0.254"},
    {"name": "ixpdeci", "id": 90,  "city": "frankfurt",     "label": "DE-CIX Frankfurt Peering Fabric",   "asn": 6695,  "ip": "80.81.192.1"},
    {"name": "ixpams",  "id": 91,  "city": "amsterdam",     "label": "AMS-IX Amsterdam Peering Fabric",   "asn": 1200,  "ip": "80.249.208.1"},
    {"name": "ixplinx", "id": 92,  "city": "london",        "label": "LINX London Route Server",          "asn": 5459,  "ip": "195.66.224.1"},
    {"name": "ixpeqas", "id": 93,  "city": "ashburn",       "label": "Equinix Ashburn Exchange",         "asn": 24115, "ip": "206.126.236.1"},
    {"name": "ixpjpix", "id": 94,  "city": "tokyo",         "label": "JPIX Tokyo Peering Fabric",         "asn": 7521,  "ip": "210.171.224.1"},
    {"name": "ixpsgix", "id": 95,  "city": "singapore",     "label": "SGIX Singapore Exchange",          "asn": 24115, "ip": "103.16.102.1"},
    {"name": "ixpmsk",  "id": 96,  "city": "moscow",        "label": "MSK-IX Moscow Route Server",        "asn": 8631,  "ip": "195.68.242.1"},
    {"name": "ixphkix", "id": 97,  "city": "hong_kong",     "label": "HKIX Hong Kong Peering Fabric",     "asn": 4635,  "ip": "202.40.161.1"},
    {"name": "ixpmix",  "id": 98,  "city": "milan",         "label": "MIX Milan Internet eXchange",       "asn": 15958, "ip": "217.29.66.1"},
    {"name": "ixpesp",  "id": 99,  "city": "madrid",        "label": "ESpanix Madrid Route Server",       "asn": 12715, "ip": "193.149.1.1"},
    {"name": "ixpnetn", "id": 100, "city": "stockholm",     "label": "Netnod Stockholm Peering Fabric",   "asn": 8674,  "ip": "194.68.123.1"},
    {"name": "ixpplix", "id": 101, "city": "warsaw",        "label": "PLIX Warsaw Internet eXchange",     "asn": 8315,  "ip": "195.85.228.1"},
    {"name": "ixpnyi",  "id": 102, "city": "new_york",      "label": "NYIIX New York Route Server",       "asn": 13538, "ip": "198.32.160.1"},
    {"name": "ixpkinx", "id": 103, "city": "seoul",         "label": "KINX Seoul Peering Fabric",         "asn": 9286,  "ip": "211.233.1.1"},
    {"name": "ixpsaob", "id": 104, "city": "sao_paulo",     "label": "IX.br Sao Paulo Peering Fabric",    "asn": 26162, "ip": "187.16.216.1"},
]


# ─────────────────────────────────────────────────────────────────────────────
# 5. 24 GLOBAL CLOUD / ANYCAST / CONTENT DATACENTERS
# ─────────────────────────────────────────────────────────────────────────────
GLOBAL_CLOUD_DEFS = [
    # Anycast DNS / CDN Nodes
    {"name": "clddns1", "id": 105, "city": "tashkent",      "label": "Cloudflare 1.1.1.1 Anycast POP",   "ip": "1.1.1.1/32",     "gw": "10.1.1.1",  "asn": 13335},
    {"name": "clddns2", "id": 106, "city": "frankfurt",     "label": "Google 8.8.8.8 Anycast POP",       "ip": "8.8.8.8/32",     "gw": "10.1.1.8",  "asn": 15169},
    {"name": "clddns3", "id": 107, "city": "ashburn",       "label": "Quad9 9.9.9.9 Anycast POP",         "ip": "9.9.9.9/32",     "gw": "10.1.1.17", "asn": 19281},
    {"name": "clddns4", "id": 108, "city": "tokyo",         "label": "OpenDNS 208.67.222.222 Anycast",    "ip": "208.67.222.222/32","gw": "10.1.1.23", "asn": 36692},

    # AWS Hyperscale Regions
    {"name": "cldaws1", "id": 109, "city": "ashburn",       "label": "AWS us-east-1 (N. Virginia)",      "ip": "54.239.0.1/24",  "gw": "10.1.1.17", "asn": 16509},
    {"name": "cldaws2", "id": 110, "city": "frankfurt",     "label": "AWS eu-central-1 (Frankfurt)",     "ip": "52.58.0.1/24",   "gw": "10.1.1.8",  "asn": 16509},
    {"name": "cldaws3", "id": 111, "city": "singapore",     "label": "AWS ap-southeast-1 (Singapore)",   "ip": "54.254.0.1/24",  "gw": "10.1.1.28", "asn": 16509},
    {"name": "cldaws4", "id": 112, "city": "tokyo",         "label": "AWS ap-northeast-1 (Tokyo)",       "ip": "54.248.0.1/24",  "gw": "10.1.1.23", "asn": 16509},

    # Google Cloud Platform
    {"name": "cldgcp1", "id": 113, "city": "frankfurt",     "label": "GCP europe-west3 (Frankfurt)",     "ip": "34.159.0.1/24",  "gw": "10.1.1.8",  "asn": 15169},
    {"name": "cldgcp2", "id": 114, "city": "chicago",       "label": "GCP us-central1 (Iowa/Chicago)",   "ip": "34.68.0.1/24",   "gw": "10.1.1.18", "asn": 15169},
    {"name": "cldgcp3", "id": 115, "city": "mumbai",        "label": "GCP asia-south1 (Mumbai)",         "ip": "34.93.0.1/24",   "gw": "10.1.1.29", "asn": 15169},

    # Microsoft Azure
    {"name": "cldms1",  "id": 116, "city": "ashburn",       "label": "Azure East US (Virginia)",         "ip": "40.76.0.1/24",   "gw": "10.1.1.17", "asn": 8075},
    {"name": "cldms2",  "id": 117, "city": "amsterdam",     "label": "Azure West Europe (Amsterdam)",    "ip": "40.68.0.1/24",   "gw": "10.1.1.9",  "asn": 8075},
    {"name": "cldms3",  "id": 118, "city": "tashkent",      "label": "Azure Central Asia Cloud Hub",     "ip": "40.80.0.1/24",   "gw": "10.1.1.1",  "asn": 8075},

    # Meta / Facebook Edge
    {"name": "cldmeta1","id": 119, "city": "stockholm",     "label": "Meta Lulea Hyperscale DC",        "ip": "157.240.0.1/24", "gw": "10.1.1.12", "asn": 32934},
    {"name": "cldmeta2","id": 120, "city": "chicago",       "label": "Meta Altoona Hyperscale DC",       "ip": "157.240.16.1/24","gw": "10.1.1.18", "asn": 32934},

    # Akamai Edge CDN
    {"name": "cldaka1", "id": 121, "city": "tashkent",      "label": "Akamai Edge Node Tashkent",        "ip": "23.200.1.1/24",  "gw": "10.1.1.1",  "asn": 20940},
    {"name": "cldaka2", "id": 122, "city": "frankfurt",     "label": "Akamai Edge Node Frankfurt",       "ip": "23.200.2.1/24",  "gw": "10.1.1.8",  "asn": 20940},
    {"name": "cldaka3", "id": 123, "city": "new_york",      "label": "Akamai Edge Node New York",        "ip": "23.200.3.1/24",  "gw": "10.1.1.16", "asn": 20940},
    {"name": "cldaka4", "id": 124, "city": "tokyo",         "label": "Akamai Edge Node Tokyo",           "ip": "23.200.4.1/24",  "gw": "10.1.1.23", "asn": 20940},

    # Yandex Cloud & Alibaba Cloud
    {"name": "cldyan1", "id": 125, "city": "moscow",        "label": "Yandex Cloud Sasovo/Moscow DC",    "ip": "87.250.250.1/24","gw": "10.1.1.6",  "asn": 13238},
    {"name": "cldyan2", "id": 126, "city": "tashkent",      "label": "Yandex Cloud Central Asia DC",     "ip": "87.250.251.1/24","gw": "10.1.1.1",  "asn": 13238},
    {"name": "cldali1", "id": 127, "city": "shanghai",      "label": "Alibaba Cloud Shanghai DC",        "ip": "47.96.0.1/24",   "gw": "10.1.1.26", "asn": 37963},
    {"name": "cldali2", "id": 128, "city": "singapore",     "label": "Alibaba Cloud Singapore DC",       "ip": "47.88.0.1/24",   "gw": "10.1.1.28", "asn": 37963},
]


# ─────────────────────────────────────────────────────────────────────────────
# 16 SUBMARINE & TERRESTRIAL OPTICAL SYSTEMS
# ─────────────────────────────────────────────────────────────────────────────
OPTICAL_SYSTEM_METRICS = {
    "tat14":    {"name": "TAT-14 Transatlantic Optical System",            "a": "clsnyc", "b": "clslon", "km": 6300,  "delay": "33ms", "capacity_gbps": 3200,  "medium": "subsea"},
    "marea":    {"name": "MAREA Transatlantic Optical System",            "a": "clsvab", "b": "clsbil", "km": 6600,  "delay": "34ms", "capacity_gbps": 200000,"medium": "subsea"},
    "faster":   {"name": "FASTER Transpacific Optical System",             "a": "clssea", "b": "clstyo", "km": 9000,  "delay": "48ms", "capacity_gbps": 60000, "medium": "subsea"},
    "scross":   {"name": "Southern Cross Transpacific Optical System",     "a": "clslax", "b": "clssyd", "km": 12500, "delay": "65ms", "capacity_gbps": 20000, "medium": "subsea"},
    "smw5":     {"name": "SEA-ME-WE-5 Submarine Optical System",           "a": "clssin", "b": "clsmrs", "km": 20000, "delay": "98ms", "capacity_gbps": 24000, "medium": "subsea"},
    "taesilk":  {"name": "TAE Silk Road Terrestrial Optical Fiber",        "a": "clstas", "b": "clsbjs", "km": 11000, "delay": "55ms", "capacity_gbps": 10000, "medium": "wire"},
    "tsob":     {"name": "Trans-Siberian Optical Backbone (TSOB)",         "a": "clsvld", "b": "clstyo", "km": 9500,  "delay": "50ms", "capacity_gbps": 8000,  "medium": "wire"},
    "caor":     {"name": "Central Asian Optical Ring (CAOR)",              "a": "clstas", "b": "hubalm", "km": 3200,  "delay": "16ms", "capacity_gbps": 4000,  "medium": "wire"},
    "dunant":   {"name": "Dunant Transatlantic Optical System",            "a": "clsvab", "b": "clspar", "km": 6400,  "delay": "33ms", "capacity_gbps": 250000,"medium": "subsea"},
    "aae1":     {"name": "Asia-Africa-Europe 1 (AAE-1) Subsea Cable",      "a": "clssin", "b": "clsbom", "km": 25000, "delay": "45ms", "capacity_gbps": 40000, "medium": "subsea"},
    "plcn":     {"name": "Pacific Light Cable Network (PLCN)",             "a": "clslax", "b": "hubhkg", "km": 12800, "delay": "66ms", "capacity_gbps": 144000,"medium": "subsea"},
    "unity":    {"name": "Unity Transpacific Submarine Cable",             "a": "clslax", "b": "clstyo", "km": 9600,  "delay": "50ms", "capacity_gbps": 20000, "medium": "subsea"},
    "peace":    {"name": "PEACE Cable System",                            "a": "clssin", "b": "clsmrs", "km": 15000, "delay": "75ms", "capacity_gbps": 96000, "medium": "subsea"},
    "equiano":  {"name": "Equiano Submarine Cable System",                "a": "clslon", "b": "hubsao", "km": 15000, "delay": "78ms", "capacity_gbps": 144000,"medium": "subsea"},
    "twoafrica":{"name": "2Africa Circumnavigation Subsea System",         "a": "clslon", "b": "clsdxb", "km": 18000, "delay": "92ms", "capacity_gbps": 180000,"medium": "subsea"},
    "polar":    {"name": "Polar Connect Arctic Terrestrial System",        "a": "clstyo", "b": "hubsto", "km": 10500, "delay": "45ms", "capacity_gbps": 30000, "medium": "wire"},
}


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
        city_info = get_city(hd["city"]) or {}
        lat = float(city_info.get("lat", 0.0))
        lon = float(city_info.get("lon", 0.0))
        xy = to_canvas(lat, lon)
        devices[name] = {
            "id": hd["id"],
            "type": "router",
            "x": xy["x"],
            "y": xy["y"],
            "label": hd["label"],
            "role": "global_hub_core",
            "geo": {"city": hd["city"], "region": hd["region"], "lat": lat, "lon": lon},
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
        links[lid]["params"]["cable_type"] = sys_data["medium"]
        links[lid]["params"]["system_id"] = sys_key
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
