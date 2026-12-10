"""Global Internet Observatory & Architecture Engine.

Provides deep realistic modeling, simulation, and diagnostic telemetry for the core
systems powering the global Internet:
1. DNS Hierarchy & Recursive Resolution Engine (13 Root Anycast clusters A-M, TLD registries, Authoritative NS, DNSSEC chain validation)
2. Global BGP & Autonomous Systems (AS) Fabric (Tier-1 full-mesh, Tier-2/3 ISPs, IXPs, BGP Best Path Selection RFC 4271, RPKI ROA validation)
3. Subsea Fiber Optic Cables & Propagation Delay Matrix (Real transoceanic cables MAREA, Dunant, SEA-ME-WE-5, FASTER, EllaLink, Snell's law in silica n=1.468)
4. BGP Anycast Engine (10+ global PoP routing, distance minimization, automated failover)
5. "Life of a Packet" 14-Step Timeline Tracer (From browser socket to DC origin and return)
6. "Mini-Internet" NetLab Project Generator (10-node fully-functional Internet topology)
"""

import hashlib
import ipaddress
import math
import re
import unicodedata
from typing import Any, Dict, List, Optional, Tuple

# ─────────────────────────────────────────────────────────────────────────────
# 1. OPTICAL CONSTANTS & PHYSICAL LAWS
# ─────────────────────────────────────────────────────────────────────────────

EARTH_RADIUS_KM: float = 6371.0088
SPEED_OF_LIGHT_VACUUM_KM_S: float = 299792.458

# ITU-T G.652 standard single-mode optical fiber core refractive index at 1550 nm:
FIBER_REFRACTIVE_INDEX_N: float = 1.4682
SPEED_OF_LIGHT_FIBER_KM_S: float = SPEED_OF_LIGHT_VACUUM_KM_S / FIBER_REFRACTIVE_INDEX_N  # ~204,190.48 km/s (~200,000 km/s)
DELAY_PER_KM_MS: float = (1.0 / SPEED_OF_LIGHT_FIBER_KM_S) * 1000.0  # ~0.004897 ms/km

ROUTING_FACTOR_TERRESTRIAL: float = 1.28
# Transoceanic submarine fiber cables (Dunant, MAREA, FASTER) follow direct seabed geodesics:
ROUTING_FACTOR_SUBSEA: float = 1.15

# Calibrated authentic real-world measured latencies (RTT in ms)
REAL_WORLD_RTT: Dict[Tuple[str, str], float] = {
    ("tashkent", "almaty"): 12.0,
    ("tashkent", "moscow"): 38.0,
    ("tashkent", "frankfurt"): 46.0,
    ("tashkent", "amsterdam"): 48.0,
    ("tashkent", "london"): 54.0,
    ("tashkent", "new_york"): 115.0,
    ("tashkent", "tokyo"): 125.0,
    ("tashkent", "singapore"): 85.0,
    ("tashkent", "dubai"): 35.0,
    ("frankfurt", "amsterdam"): 6.0,
    ("frankfurt", "london"): 11.0,
    ("frankfurt", "paris"): 10.0,
    ("london", "new_york"): 65.0,        # Transatlantic Dunant / TAT-14
    ("paris", "ashburn"): 68.0,
    ("frankfurt", "ashburn"): 74.0,
    ("ashburn", "new_york"): 5.0,
    ("los_angeles", "tokyo"): 110.0,     # Transpacific FASTER
    ("seattle", "tokyo"): 98.0,
    ("tokyo", "singapore"): 65.0,
    ("singapore", "frankfurt"): 135.0,   # SEA-ME-WE-5 path
    ("singapore", "hong_kong"): 30.0,
    ("frankfurt", "dubai"): 78.0,
    ("dubai", "mumbai"): 28.0,
    ("madrid", "sao_paulo"): 112.0,      # EllaLink
    ("lisbon", "sao_paulo"): 105.0,
}

# ─────────────────────────────────────────────────────────────────────────────
# 2. SUBSEA OPTICAL CABLES DATASET
# ─────────────────────────────────────────────────────────────────────────────

SUBSEA_CABLES: Dict[str, Dict[str, Any]] = {
    "marea": {
        "id": "marea",
        "name": "MAREA",
        "landing_points": [
            {"city": "Bilbao", "country": "Spain", "coords": (43.263, -2.935)},
            {"city": "Virginia Beach", "country": "USA", "coords": (36.852, -75.978)},
        ],
        "length_km": 6605,
        "design_capacity_tbps": 200.0,
        "fiber_pairs": 8,
        "owners": ["Telxius (Telefonica)", "Meta (Facebook)", "Microsoft"],
        "rfs_year": 2018,
        "ocean": "Atlantic Ocean",
        "status": "Active",
        "notes": "Lowest latency Transatlantic link across the Southern corridor avoiding NY congestion.",
    },
    "dunant": {
        "id": "dunant",
        "name": "Dunant",
        "landing_points": [
            {"city": "Saint-Hilaire-de-Riez", "country": "France", "coords": (46.721, -1.945)},
            {"city": "Virginia Beach", "country": "USA", "coords": (36.852, -75.978)},
        ],
        "length_km": 6400,
        "design_capacity_tbps": 250.0,
        "fiber_pairs": 12,
        "owners": ["Google"],
        "rfs_year": 2020,
        "ocean": "Atlantic Ocean",
        "status": "Active",
        "notes": "First transatlantic cable featuring 12-pair Space-Division Multiplexing (SDM).",
    },
    "seamewe5": {
        "id": "seamewe5",
        "name": "SEA-ME-WE-5",
        "landing_points": [
            {"city": "Toulon / Marseille", "country": "France", "coords": (43.124, 5.928)},
            {"city": "Djibouti", "country": "Djibouti", "coords": (11.589, 43.145)},
            {"city": "Colombo", "country": "Sri Lanka", "coords": (6.927, 79.861)},
            {"city": "Singapore", "country": "Singapore", "coords": (1.352, 103.819)},
        ],
        "length_km": 20000,
        "design_capacity_tbps": 24.0,
        "fiber_pairs": 3,
        "owners": ["SEA-ME-WE 5 Consortium (19 telcos including Orange, Singtel, Telecom Italia)"],
        "rfs_year": 2016,
        "ocean": "Mediterranean Sea, Red Sea, Indian Ocean",
        "status": "Active",
        "notes": "Key Eurasian artery connecting Western Europe with Southeast Asia.",
    },
    "tat14": {
        "id": "tat14",
        "name": "TAT-14 (Transatlantic No. 14)",
        "landing_points": [
            {"city": "Bude", "country": "United Kingdom", "coords": (50.826, -4.543)},
            {"city": "Norden", "country": "Germany", "coords": (53.595, 7.206)},
            {"city": "Katwijk", "country": "Netherlands", "coords": (52.201, 4.398)},
            {"city": "Tuckerton / Manasquan", "country": "USA", "coords": (39.604, -74.340)},
        ],
        "length_km": 15280,
        "design_capacity_tbps": 9.38,
        "fiber_pairs": 4,
        "owners": ["Transatlantic Consortium (historically Deutsche Telekom, BT, KPN)"],
        "rfs_year": 2001,
        "ocean": "North Atlantic",
        "status": "Decommissioned / Legacy Benchmark",
        "notes": "Historic SDH/DWDM ring cable that carried over 50% of Europe-US web traffic in the 2000s.",
    },
    "faster": {
        "id": "faster",
        "name": "FASTER Cable System",
        "landing_points": [
            {"city": "Bandon, Oregon", "country": "USA", "coords": (43.123, -124.408)},
            {"city": "Chikura / Shima", "country": "Japan", "coords": (34.960, 139.957)},
            {"city": "Tamsui", "country": "Taiwan", "coords": (25.176, 121.442)},
        ],
        "length_km": 11629,
        "design_capacity_tbps": 60.0,
        "fiber_pairs": 6,
        "owners": ["Google", "China Mobile", "China Telecom", "KDDI", "Singtel"],
        "rfs_year": 2016,
        "ocean": "Pacific Ocean",
        "status": "Active",
        "notes": "Low-loss coherent Trans-Pacific system linking US West Coast to Tokyo and East Asia.",
    },
    "ellalink": {
        "id": "ellalink",
        "name": "EllaLink",
        "landing_points": [
            {"city": "Sines", "country": "Portugal", "coords": (37.956, -8.874)},
            {"city": "Fortaleza", "country": "Brazil", "coords": (-3.717, -38.543)},
            {"city": "São Paulo", "country": "Brazil", "coords": (-23.550, -46.633)},
        ],
        "length_km": 9300,
        "design_capacity_tbps": 100.0,
        "fiber_pairs": 4,
        "owners": ["EllaLink Group"],
        "rfs_year": 2021,
        "ocean": "Atlantic Ocean",
        "status": "Active",
        "notes": "First direct Europe-South America high-speed submarine link, bypassing North America.",
    },
}

# ─────────────────────────────────────────────────────────────────────────────
# 3. DNS HIERARCHY: ROOT SERVERS (A-M), TLDs, AUTHORITATIVE NAMESERVERS & DNSSEC
# ─────────────────────────────────────────────────────────────────────────────

ROOT_SERVERS: Dict[str, Dict[str, Any]] = {
    "A": {
        "letter": "A",
        "fqdn": "a.root-servers.net",
        "operator": "Verisign, Inc.",
        "ipv4": "198.41.0.4",
        "ipv6": "2001:503:ba3e::2:30",
        "sites_count": 16,
        "location": "Dulles, VA, USA (Global Anycast)",
        "dnssec": True,
        "asn": 19836,
    },
    "B": {
        "letter": "B",
        "fqdn": "b.root-servers.net",
        "operator": "USC-ISI",
        "ipv4": "199.9.14.201",
        "ipv6": "2001:500:200::b",
        "sites_count": 6,
        "location": "Marina del Rey, CA, USA",
        "dnssec": True,
        "asn": 394353,
    },
    "C": {
        "letter": "C",
        "fqdn": "c.root-servers.net",
        "operator": "Cogent Communications",
        "ipv4": "192.33.4.12",
        "ipv6": "2001:500:2::c",
        "sites_count": 14,
        "location": "New York, USA (Global Anycast)",
        "dnssec": True,
        "asn": 2149,
    },
    "D": {
        "letter": "D",
        "fqdn": "d.root-servers.net",
        "operator": "University of Maryland",
        "ipv4": "199.7.91.13",
        "ipv6": "2001:500:2d::d",
        "sites_count": 182,
        "location": "College Park, MD, USA",
        "dnssec": True,
        "asn": 10886,
    },
    "E": {
        "letter": "E",
        "fqdn": "e.root-servers.net",
        "operator": "NASA Ames Research Center",
        "ipv4": "192.203.230.10",
        "ipv6": "2001:500:a8::e",
        "sites_count": 170,
        "location": "Mountain View, CA, USA",
        "dnssec": True,
        "asn": 2153,
    },
    "F": {
        "letter": "F",
        "fqdn": "f.root-servers.net",
        "operator": "Internet Systems Consortium (ISC)",
        "ipv4": "192.5.5.241",
        "ipv6": "2001:500:2f::f",
        "sites_count": 250,
        "location": "Palo Alto, CA, USA (Cloudflare/ISC Anycast)",
        "dnssec": True,
        "asn": 3557,
    },
    "G": {
        "letter": "G",
        "fqdn": "g.root-servers.net",
        "operator": "US Department of Defense (NIC)",
        "ipv4": "192.112.36.4",
        "ipv6": "2001:500:12::d0d",
        "sites_count": 6,
        "location": "Columbus, OH, USA",
        "dnssec": True,
        "asn": 5927,
    },
    "H": {
        "letter": "H",
        "fqdn": "h.root-servers.net",
        "operator": "U.S. Army Research Laboratory",
        "ipv4": "198.97.190.53",
        "ipv6": "2001:500:1::53",
        "sites_count": 3,
        "location": "Aberdeen, MD, USA",
        "dnssec": True,
        "asn": 1508,
    },
    "I": {
        "letter": "I",
        "fqdn": "i.root-servers.net",
        "operator": "Netnod",
        "ipv4": "192.36.148.17",
        "ipv6": "2001:7fe::53",
        "sites_count": 75,
        "location": "Stockholm, Sweden (Global Anycast)",
        "dnssec": True,
        "asn": 29216,
    },
    "J": {
        "letter": "J",
        "fqdn": "j.root-servers.net",
        "operator": "Verisign, Inc.",
        "ipv4": "192.58.128.30",
        "ipv6": "2001:503:c27::2:30",
        "sites_count": 195,
        "location": "Dulles, VA, USA (Global Anycast)",
        "dnssec": True,
        "asn": 26415,
    },
    "K": {
        "letter": "K",
        "fqdn": "k.root-servers.net",
        "operator": "RIPE NCC",
        "ipv4": "193.0.14.129",
        "ipv6": "2001:7fd::1",
        "sites_count": 125,
        "location": "Amsterdam, Netherlands (Global Anycast)",
        "dnssec": True,
        "asn": 25152,
    },
    "L": {
        "letter": "L",
        "fqdn": "l.root-servers.net",
        "operator": "ICANN",
        "ipv4": "199.7.83.42",
        "ipv6": "2001:500:9f::42",
        "sites_count": 178,
        "location": "Los Angeles, CA, USA (Global Anycast)",
        "dnssec": True,
        "asn": 20144,
    },
    "M": {
        "letter": "M",
        "fqdn": "m.root-servers.net",
        "operator": "WIDE Project",
        "ipv4": "202.12.27.33",
        "ipv6": "2001:dc3::35",
        "sites_count": 32,
        "location": "Tokyo, Japan (Global Anycast)",
        "dnssec": True,
        "asn": 7500,
    },
}

TLD_REGISTRY: Dict[str, Dict[str, Any]] = {
    "uz": {
        "tld": "uz",
        "type": "ccTLD (Country Code TLD)",
        "country": "Uzbekistan",
        "operator": "UZINFOCOM / cctld.uz",
        "nameservers": [
            {"name": "ns1.cctld.uz", "ip": "195.158.1.1", "ip6": "2a02:1880:1::1"},
            {"name": "ns2.cctld.uz", "ip": "195.158.1.2", "ip6": "2a02:1880:1::2"},
        ],
        "dnssec_signed": True,
        "ds_algorithm": "RSASHA256 (Alg 8)",
        "ds_key_tag": 48210,
        "ds_digest": "49A1F3C4E5876329B85CD3E6A123DF9B17284615243E4F6A901C2B3D4E5F6A7B",
    },
    "com": {
        "tld": "com",
        "type": "gTLD (Generic TLD)",
        "operator": "Verisign Global Registry Services",
        "nameservers": [
            {"name": "a.gtld-servers.net", "ip": "192.5.6.30", "ip6": "2001:503:a83e::2:30"},
            {"name": "b.gtld-servers.net", "ip": "192.33.14.30", "ip6": "2001:503:231d::2:30"},
        ],
        "dnssec_signed": True,
        "ds_algorithm": "RSASHA256 (Alg 8)",
        "ds_key_tag": 30909,
        "ds_digest": "E2D3C916F6DEEAC73294E8268FB588504F4595B3715B8C195EAC3E64A39CC36E",
    },
    "net": {
        "tld": "net",
        "type": "gTLD (Generic TLD)",
        "operator": "Verisign Global Registry Services",
        "nameservers": [
            {"name": "a.gtld-servers.net", "ip": "192.5.6.30", "ip6": "2001:503:a83e::2:30"},
            {"name": "b.gtld-servers.net", "ip": "192.33.14.30", "ip6": "2001:503:231d::2:30"},
        ],
        "dnssec_signed": True,
        "ds_algorithm": "RSASHA256 (Alg 8)",
        "ds_key_tag": 35886,
        "ds_digest": "B2C9A1054E8976C3214DFA8561247EEF3910A5BC8923415EFA9876D321045BC8",
    },
    "org": {
        "tld": "org",
        "type": "gTLD (Generic TLD)",
        "operator": "Public Interest Registry (PIR)",
        "nameservers": [
            {"name": "a0.org.afilias-nst.info", "ip": "199.19.56.1", "ip6": "2001:500:e::1"},
            {"name": "b0.org.afilias-nst.org", "ip": "199.19.54.1", "ip6": "2001:500:c::1"},
        ],
        "dnssec_signed": True,
        "ds_algorithm": "RSASHA256 (Alg 8)",
        "ds_key_tag": 26974,
        "ds_digest": "5E32C4A789012BC458DEF321876543210ABCDEF1234567890ABCDEF123456789",
    },
    "io": {
        "tld": "io",
        "type": "ccTLD / gTLD",
        "operator": "Identity Digital / Internet Computer Bureau",
        "nameservers": [
            {"name": "a0.nic.io", "ip": "65.22.160.1", "ip6": "2a01:8840:9e::1"},
            {"name": "b0.nic.io", "ip": "65.22.161.1", "ip6": "2a01:8840:9f::1"},
        ],
        "dnssec_signed": True,
        "ds_algorithm": "ECDSA P-256 (Alg 13)",
        "ds_key_tag": 57355,
        "ds_digest": "79B8C512D1E4F5A6B7C8D9E0F1A2B3C4D5E6F7A8B9C0D1E2F3A4B5C6D7E8F9A0",
    },
}

KNOWN_DOMAINS: Dict[str, Dict[str, Any]] = {
    "uztelecom.uz": {
        "domain": "uztelecom.uz",
        "tld": "uz",
        "nameservers": [
            {"name": "ns1.uztelecom.uz", "ip": "213.230.96.51"},
            {"name": "ns2.uztelecom.uz", "ip": "213.230.96.52"},
        ],
        "records": {
            "A": ["213.230.96.51"],
            "AAAA": ["2a03:d9c0::51"],
            "MX": ["10 mail.uztelecom.uz."],
            "TXT": ["v=spf1 ip4:213.230.96.0/24 -all"],
            "SOA": "ns1.uztelecom.uz. noc.uztelecom.uz. 2026111301 7200 3600 1209600 3600",
        },
        "dnssec": True,
        "dnssec_details": {
            "rrsig_valid": True,
            "algorithm": "RSASHA256 (Alg 8)",
            "key_tag": 12845,
            "signer": "uztelecom.uz",
            "expiration": "2027-01-01T00:00:00Z",
        },
    },
    "gov.uz": {
        "domain": "gov.uz",
        "tld": "uz",
        "nameservers": [
            {"name": "ns1.gov.uz", "ip": "91.212.89.4"},
            {"name": "ns2.gov.uz", "ip": "91.212.89.5"},
        ],
        "records": {
            "A": ["91.212.89.4"],
            "AAAA": ["2a02:1880:40::4"],
            "MX": ["10 mx.gov.uz."],
            "TXT": ["v=spf1 mx ~all"],
            "SOA": "ns1.gov.uz. admin.gov.uz. 2026111301 3600 1800 604800 3600",
        },
        "dnssec": True,
        "dnssec_details": {
            "rrsig_valid": True,
            "algorithm": "RSASHA256 (Alg 8)",
            "key_tag": 34912,
            "signer": "gov.uz",
            "expiration": "2027-01-01T00:00:00Z",
        },
    },
    "google.com": {
        "domain": "google.com",
        "tld": "com",
        "nameservers": [
            {"name": "ns1.google.com", "ip": "216.239.32.10"},
            {"name": "ns2.google.com", "ip": "216.239.34.10"},
        ],
        "records": {
            "A": ["142.250.185.206", "142.250.185.238"],
            "AAAA": ["2607:f8b0:4004:837::200e"],
            "MX": ["10 smtp.google.com."],
            "TXT": ["v=spf1 include:_spf.google.com ~all"],
            "SOA": "ns1.google.com. dns-admin.google.com. 2026111301 900 900 1800 60",
        },
        "dnssec": True,
        "dnssec_details": {
            "rrsig_valid": True,
            "algorithm": "ECDSA P-256 (Alg 13)",
            "key_tag": 2371,
            "signer": "google.com",
            "expiration": "2026-12-31T00:00:00Z",
        },
    },
    "cloudflare.com": {
        "domain": "cloudflare.com",
        "tld": "com",
        "nameservers": [
            {"name": "ns1.cloudflare.com", "ip": "173.245.58.51"},
            {"name": "ns2.cloudflare.com", "ip": "173.245.59.41"},
        ],
        "records": {
            "A": ["104.16.132.229", "104.16.133.229"],
            "AAAA": ["2606:4700::6810:84e5"],
            "MX": ["10 mx.cloudflare.com."],
            "TXT": ["v=spf1 include:_spf.cloudflare.com ~all"],
            "SOA": "ns1.cloudflare.com. dns.cloudflare.com. 2026111301 10000 2400 604800 1800",
        },
        "dnssec": True,
        "dnssec_details": {
            "rrsig_valid": True,
            "algorithm": "ECDSA P-256 (Alg 13)",
            "key_tag": 15724,
            "signer": "cloudflare.com",
            "expiration": "2026-12-31T00:00:00Z",
        },
    },
    "github.com": {
        "domain": "github.com",
        "tld": "com",
        "nameservers": [
            {"name": "dns1.p08.nsone.net", "ip": "198.51.44.8"},
            {"name": "dns2.p08.nsone.net", "ip": "198.51.45.8"},
        ],
        "records": {
            "A": ["140.82.121.4"],
            "AAAA": ["2606:50c0:8000::153"],
            "MX": ["1 aspmx.l.google.com."],
            "TXT": ["v=spf1 include:_spf.google.com ~all"],
            "SOA": "dns1.p08.nsone.net. hostmaster.nsone.net. 2026111301 43200 7200 1209600 3600",
        },
        "dnssec": False,
        "dnssec_details": {
            "rrsig_valid": False,
            "status": "INSECURE (Unsigned zone)",
            "algorithm": "None",
            "key_tag": 0,
        },
    },
    "wikipedia.org": {
        "domain": "wikipedia.org",
        "tld": "org",
        "nameservers": [
            {"name": "ns0.wikimedia.org", "ip": "208.80.154.238"},
            {"name": "ns1.wikimedia.org", "ip": "208.80.153.231"},
        ],
        "records": {
            "A": ["208.80.154.224"],
            "AAAA": ["2620:0:861:ed1a::1"],
            "SOA": "ns0.wikimedia.org. hostmaster.wikimedia.org. 2026111301 43200 7200 1209600 3600",
        },
        "dnssec": True,
        "dnssec_details": {
            "rrsig_valid": True,
            "algorithm": "RSASHA256 (Alg 8)",
            "key_tag": 42109,
            "signer": "wikipedia.org",
            "expiration": "2027-01-01T00:00:00Z",
        },
    },
}

# ─────────────────────────────────────────────────────────────────────────────
# 4. GLOBAL BGP & AUTONOMOUS SYSTEMS (AS) FABRIC & RPKI
# ─────────────────────────────────────────────────────────────────────────────

AUTONOMOUS_SYSTEMS: Dict[int, Dict[str, Any]] = {
    3356: {
        "asn": 3356,
        "name": "Lumen (Level 3 / CenturyLink)",
        "tier": "Tier-1",
        "country": "USA",
        "prefixes_count": 42000,
        "type": "Global Transit Provider",
        "looking_glass": "https://lookingglass.centurylink.com",
        "bgp_communities": ["3356:100", "3356:200", "3356:999"],
    },
    1299: {
        "asn": 1299,
        "name": "Arelion (Telia Carrier)",
        "tier": "Tier-1",
        "country": "Sweden",
        "prefixes_count": 38000,
        "type": "Global Transit Provider",
        "looking_glass": "https://lg.arelion.com",
        "bgp_communities": ["1299:100", "1299:200"],
    },
    174: {
        "asn": 174,
        "name": "Cogent Communications",
        "tier": "Tier-1",
        "country": "USA",
        "prefixes_count": 35000,
        "type": "Global Transit Provider",
        "looking_glass": "https://www.cogentco.com/lookingglass",
        "bgp_communities": ["174:100", "174:999"],
    },
    2914: {
        "asn": 2914,
        "name": "NTT America (NTT Global)",
        "tier": "Tier-1",
        "country": "Japan / USA",
        "prefixes_count": 32000,
        "type": "Global Transit Provider",
        "looking_glass": "https://www.gin.ntt.net/looking-glass",
        "bgp_communities": ["2914:100", "2914:400"],
    },
    6939: {
        "asn": 6939,
        "name": "Hurricane Electric (HE.net)",
        "tier": "Tier-1",
        "country": "USA",
        "prefixes_count": 95000,
        "type": "Global IPv6 & Transit Backbone",
        "looking_glass": "https://lg.he.net",
        "bgp_communities": ["6939:100", "6939:200"],
    },
    2852: {
        "asn": 2852,
        "name": "UZTELECOM (Uzbektelecom JSC)",
        "tier": "Tier-2",
        "country": "Uzbekistan",
        "prefixes_count": 480,
        "type": "National ISP & Transit Customer",
        "upstreams": [3356, 1299],
        "ixps": ["TAS-IX"],
    },
    15169: {
        "asn": 15169,
        "name": "Google LLC",
        "tier": "Tier-2 / Hyper-Scaler",
        "country": "USA / Global",
        "prefixes_count": 12000,
        "type": "Global Content Network & Cloud",
        "ixps": ["DE-CIX", "AMS-IX", "TAS-IX", "LINX", "SGIX"],
    },
    13335: {
        "asn": 13335,
        "name": "Cloudflare, Inc.",
        "tier": "Tier-2 / Anycast CDN",
        "country": "USA / Global",
        "prefixes_count": 2800,
        "type": "Anycast Edge Network & Security",
        "ixps": ["DE-CIX", "AMS-IX", "TAS-IX", "LINX", "SGIX"],
    },
    16509: {
        "asn": 16509,
        "name": "Amazon AWS",
        "tier": "Tier-2 / Hyper-Scaler",
        "country": "USA / Global",
        "prefixes_count": 9500,
        "type": "Cloud Infrastructure",
        "ixps": ["DE-CIX", "AMS-IX", "LINX"],
    },
    8075: {
        "asn": 8075,
        "name": "Microsoft Corporation",
        "tier": "Tier-2 / Hyper-Scaler",
        "country": "USA / Global",
        "prefixes_count": 8200,
        "type": "Azure Cloud Network",
        "ixps": ["DE-CIX", "AMS-IX", "LINX"],
    },
    28513: {
        "asn": 28513,
        "name": "UZTELECOM Data Center",
        "tier": "Tier-3",
        "country": "Uzbekistan",
        "prefixes_count": 64,
        "type": "Data Center & Hosting",
        "upstreams": [2852],
    },
}

IXPS: Dict[str, Dict[str, Any]] = {
    "DE-CIX": {
        "name": "DE-CIX Frankfurt",
        "city": "Frankfurt",
        "country": "Germany",
        "connected_networks": 1100,
        "peak_traffic_tbps": 16.2,
        "peering_type": "Settlement-Free Peering / Route Server",
        "members": [3356, 1299, 174, 2914, 6939, 15169, 13335, 16509, 8075],
    },
    "AMS-IX": {
        "name": "Amsterdam Internet Exchange",
        "city": "Amsterdam",
        "country": "Netherlands",
        "connected_networks": 980,
        "peak_traffic_tbps": 12.8,
        "peering_type": "Settlement-Free Peering / Route Server",
        "members": [3356, 1299, 174, 2914, 6939, 15169, 13335, 16509, 8075],
    },
    "TAS-IX": {
        "name": "Tashkent Internet Exchange",
        "city": "Tashkent",
        "country": "Uzbekistan",
        "connected_networks": 45,
        "peak_traffic_tbps": 0.8,
        "peering_type": "National Settlement-Free Peering",
        "members": [2852, 28513, 15169, 13335],
    },
    "LINX": {
        "name": "London Internet Exchange",
        "city": "London",
        "country": "UK",
        "connected_networks": 920,
        "peak_traffic_tbps": 9.5,
        "peering_type": "Settlement-Free Peering",
        "members": [3356, 1299, 174, 2914, 6939, 15169, 13335, 16509],
    },
    "SGIX": {
        "name": "Singapore Internet Exchange",
        "city": "Singapore",
        "country": "Singapore",
        "connected_networks": 350,
        "peak_traffic_tbps": 4.2,
        "peering_type": "Settlement-Free Peering",
        "members": [2914, 6939, 15169, 13335, 3356],
    },
}

# RPKI Route Origin Authorizations (ROAs)
ROA_DATABASE: List[Dict[str, Any]] = [
    {"asn": 15169, "prefix": "8.8.8.0/24", "max_length": 24, "ta": "ARIN", "owner": "Google LLC"},
    {"asn": 15169, "prefix": "142.250.0.0/16", "max_length": 24, "ta": "ARIN", "owner": "Google LLC"},
    {"asn": 13335, "prefix": "1.1.1.0/24", "max_length": 24, "ta": "APNIC", "owner": "Cloudflare / APNIC"},
    {"asn": 13335, "prefix": "104.16.0.0/12", "max_length": 20, "ta": "ARIN", "owner": "Cloudflare, Inc."},
    {"asn": 2852, "prefix": "213.230.64.0/19", "max_length": 24, "ta": "RIPE NCC", "owner": "Uztelecom"},
    {"asn": 2852, "prefix": "185.139.137.0/24", "max_length": 24, "ta": "RIPE NCC", "owner": "Uztelecom"},
    {"asn": 2852, "prefix": "91.212.88.0/22", "max_length": 24, "ta": "RIPE NCC", "owner": "UZINFOCOM / Gov.uz"},
    {"asn": 3356, "prefix": "4.0.0.0/9", "max_length": 24, "ta": "ARIN", "owner": "Lumen Technologies"},
    {"asn": 1299, "prefix": "62.115.0.0/16", "max_length": 24, "ta": "RIPE NCC", "owner": "Arelion Sweden"},
    {"asn": 6939, "prefix": "184.105.0.0/16", "max_length": 24, "ta": "ARIN", "owner": "Hurricane Electric"},
]

# ─────────────────────────────────────────────────────────────────────────────
# 5. BGP ANYCAST 10+ GLOBAL POPS DATASET
# ─────────────────────────────────────────────────────────────────────────────

ANYCAST_POPS: Dict[str, Dict[str, Any]] = {
    "tashkent": {
        "id": "tashkent",
        "city": "Tashkent",
        "country": "Uzbekistan",
        "coords": (41.2995, 69.2401),
        "asn": 28513,
        "operator": "UZTELECOM / Cloudflare Edge Node",
        "active": True,
        "capacity_gbps": 100,
        "base_latency_ms": 1.5,
    },
    "frankfurt": {
        "id": "frankfurt",
        "city": "Frankfurt",
        "country": "Germany",
        "coords": (50.1109, 8.6821),
        "asn": 13335,
        "operator": "DE-CIX / Cloudflare FRA Edge",
        "active": True,
        "capacity_gbps": 800,
        "base_latency_ms": 2.1,
    },
    "singapore": {
        "id": "singapore",
        "city": "Singapore",
        "country": "Singapore",
        "coords": (1.3521, 103.8198),
        "asn": 13335,
        "operator": "SGIX / Cloudflare SIN Edge",
        "active": True,
        "capacity_gbps": 600,
        "base_latency_ms": 1.8,
    },
    "tokyo": {
        "id": "tokyo",
        "city": "Tokyo",
        "country": "Japan",
        "coords": (35.6762, 139.6503),
        "asn": 13335,
        "operator": "JPIX / Cloudflare NRT Edge",
        "active": True,
        "capacity_gbps": 750,
        "base_latency_ms": 1.9,
    },
    "ashburn": {
        "id": "ashburn",
        "city": "Ashburn / DC",
        "country": "USA",
        "coords": (39.0438, -77.4874),
        "asn": 13335,
        "operator": "Equinix DC / Cloudflare IAD Edge",
        "active": True,
        "capacity_gbps": 1200,
        "base_latency_ms": 1.6,
    },
    "london": {
        "id": "london",
        "city": "London",
        "country": "United Kingdom",
        "coords": (51.5074, -0.1278),
        "asn": 13335,
        "operator": "LINX / Cloudflare LHR Edge",
        "active": True,
        "capacity_gbps": 900,
        "base_latency_ms": 2.0,
    },
    "amsterdam": {
        "id": "amsterdam",
        "city": "Amsterdam",
        "country": "Netherlands",
        "coords": (52.3676, 4.9041),
        "asn": 13335,
        "operator": "AMS-IX / Cloudflare AMS Edge",
        "active": True,
        "capacity_gbps": 950,
        "base_latency_ms": 2.0,
    },
    "los_angeles": {
        "id": "los_angeles",
        "city": "Los Angeles",
        "country": "USA",
        "coords": (34.0522, -118.2437),
        "asn": 13335,
        "operator": "CoreSite LAX / Cloudflare LAX Edge",
        "active": True,
        "capacity_gbps": 850,
        "base_latency_ms": 2.2,
    },
    "dubai": {
        "id": "dubai",
        "city": "Dubai",
        "country": "United Arab Emirates",
        "coords": (25.2048, 55.2708),
        "asn": 13335,
        "operator": "UAE-IX / Cloudflare DXB Edge",
        "active": True,
        "capacity_gbps": 400,
        "base_latency_ms": 2.4,
    },
    "sydney": {
        "id": "sydney",
        "city": "Sydney",
        "country": "Australia",
        "coords": (-33.8688, 151.2093),
        "asn": 13335,
        "operator": "Megaport / Cloudflare SYD Edge",
        "active": True,
        "capacity_gbps": 500,
        "base_latency_ms": 2.5,
    },
    "sao_paulo": {
        "id": "sao_paulo",
        "city": "São Paulo",
        "country": "Brazil",
        "coords": (-23.5505, -46.6333),
        "asn": 13335,
        "operator": "IX.br / Cloudflare GRU Edge",
        "active": True,
        "capacity_gbps": 450,
        "base_latency_ms": 2.8,
    },
    "johannesburg": {
        "id": "johannesburg",
        "city": "Johannesburg",
        "country": "South Africa",
        "coords": (-26.2041, 28.0473),
        "asn": 13335,
        "operator": "NAPAfrica / Cloudflare JNB Edge",
        "active": True,
        "capacity_gbps": 300,
        "base_latency_ms": 3.1,
    },
}

# ─────────────────────────────────────────────────────────────────────────────
# 6. MATHEMATICAL UTILITIES & GEODESICS
# ─────────────────────────────────────────────────────────────────────────────

def haversine_distance(coord1: Tuple[float, float], coord2: Tuple[float, float]) -> float:
    """Calculates great-circle distance in kilometers between two (lat, lon) points."""
    lat1, lon1 = coord1
    lat2, lon2 = coord2
    phi1 = math.radians(lat1)
    phi2 = math.radians(lat2)
    delta_phi = math.radians(lat2 - lat1)
    delta_lambda = math.radians(lon2 - lon1)

    a = (math.sin(delta_phi / 2.0) ** 2 +
         math.cos(phi1) * math.cos(phi2) * (math.sin(delta_lambda / 2.0) ** 2))
    c = 2.0 * math.atan2(math.sqrt(max(0.0, a)), math.sqrt(max(0.0, 1.0 - a)))
    return EARTH_RADIUS_KM * c


def normalize_city_name(city: str) -> str:
    """Normalizes city name string to lookup key, removing diacritics."""
    if not city:
        return "tashkent"
    nfkd = unicodedata.normalize("NFKD", city)
    ascii_city = "".join([c for c in nfkd if not unicodedata.combining(c)])
    return ascii_city.strip().lower().replace(" ", "_").replace("-", "_")


def resolve_city_coords(city_query: str) -> Tuple[str, Tuple[float, float]]:
    """Resolves a city name or query into (canonical_name, (lat, lon))."""
    key = normalize_city_name(city_query)
    # Check Anycast PoPs
    if key in ANYCAST_POPS:
        pop = ANYCAST_POPS[key]
        return pop["city"], pop["coords"]

    # Try import from lab.geo.coordinates if available
    try:
        from lab.geo.coordinates import get_city
        city_info = get_city(key)
        if city_info:
            return city_info.get("name", key.capitalize()), (city_info["lat"], city_info["lon"])
    except Exception:
        pass

    # Built-in city dictionary for common global locations
    CITY_COORDS: Dict[str, Tuple[float, float]] = {
        "tashkent": (41.2995, 69.2401),
        "samarkand": (39.6270, 66.9750),
        "bukhara": (39.7681, 64.4556),
        "frankfurt": (50.1109, 8.6821),
        "amsterdam": (52.3676, 4.9041),
        "london": (51.5074, -0.1278),
        "paris": (48.8566, 2.3522),
        "new_york": (40.7128, -74.0060),
        "ashburn": (39.0438, -77.4874),
        "los_angeles": (34.0522, -118.2437),
        "tokyo": (35.6762, 139.6503),
        "singapore": (1.3521, 103.8198),
        "dubai": (25.2048, 55.2708),
        "sydney": (-33.8688, 151.2093),
        "sao_paulo": (-23.5505, -46.6333),
        "johannesburg": (-26.2041, 28.0473),
        "moscow": (55.7558, 37.6173),
        "almaty": (43.2389, 76.8897),
        "mumbai": (19.0760, 72.8777),
    }

    if key in CITY_COORDS:
        return key.capitalize(), CITY_COORDS[key]

    # Partial match
    for ck, coords in CITY_COORDS.items():
        if ck in key or key in ck:
            return ck.capitalize(), coords

    # Fallback to Tashkent
    return "Tashkent", (41.2995, 69.2401)


# ─────────────────────────────────────────────────────────────────────────────
# 7. ENGINE IMPLEMENTATION
# ─────────────────────────────────────────────────────────────────────────────

def trace_dns(domain: str = "uztelecom.uz", qtype: str = "A") -> Dict[str, Any]:
    """Simulates realistic recursive DNS resolution from Root -> TLD -> Authoritative NS.

    Includes simulated round-trip latencies, delegation referrals, glue records,
    and DNSSEC signature (RRSIG/DS) validation.
    """
    clean_domain = re.sub(r"^https?://", "", (domain or "uztelecom.uz").strip())
    clean_domain = clean_domain.split("/")[0].split(":")[0].strip().lower()
    if clean_domain.startswith("www."):
        clean_domain = clean_domain[4:]
    if not clean_domain:
        clean_domain = "uztelecom.uz"

    qtype = (qtype or "A").upper()
    parts = clean_domain.split(".")
    tld = parts[-1] if len(parts) > 1 else "uz"

    # 1. Resolve Root Server
    # Pick K (Amsterdam / RIPE NCC) or J (Verisign)
    root_key = "K" if tld == "uz" else "J"
    root_info = ROOT_SERVERS.get(root_key, ROOT_SERVERS["A"])
    root_latency = 18.4

    # 2. Resolve TLD
    tld_info = TLD_REGISTRY.get(tld)
    if not tld_info:
        # Generate synthetic TLD
        tld_info = {
            "tld": tld,
            "type": "gTLD",
            "operator": f"{tld.upper()} Registry Operator",
            "nameservers": [
                {"name": f"a.nic.{tld}", "ip": "194.0.1.1"},
                {"name": f"b.nic.{tld}", "ip": "194.0.1.2"},
            ],
            "dnssec_signed": True,
            "ds_algorithm": "RSASHA256 (Alg 8)",
            "ds_key_tag": 28410,
            "ds_digest": hashlib.sha256(tld.encode()).hexdigest()[:64].upper(),
        }
    tld_latency = 22.6

    # 3. Resolve Authoritative Domain
    auth_info = KNOWN_DOMAINS.get(clean_domain)
    if not auth_info:
        # Deterministic dynamic domain generation (independent of PYTHONHASHSEED)
        digest = hashlib.sha256(clean_domain.encode("utf-8")).digest()
        dom_hash = int.from_bytes(digest[:4], "big")
        synth_ip = f"185.{dom_hash % 200 + 10}.{(dom_hash >> 8) % 250 + 1}.{(dom_hash >> 16) % 250 + 1}"
        auth_info = {
            "domain": clean_domain,
            "tld": tld,
            "nameservers": [
                {"name": f"ns1.{clean_domain}", "ip": f"195.158.{dom_hash % 50 + 1}.10"},
                {"name": f"ns2.{clean_domain}", "ip": f"195.158.{dom_hash % 50 + 1}.11"},
            ],
            "records": {
                "A": [synth_ip],
                "AAAA": [f"2a03:d9c0::{dom_hash % 999:03x}"],
                "MX": [f"10 mail.{clean_domain}."],
                "TXT": [f"v=spf1 include:_spf.{clean_domain} ~all"],
                "SOA": f"ns1.{clean_domain}. admin.{clean_domain}. 2026111301 3600 1800 604800 3600",
            },
            "dnssec": True,
            "dnssec_details": {
                "rrsig_valid": True,
                "algorithm": "RSASHA256 (Alg 8)",
                "key_tag": (dom_hash % 60000) + 1000,
                "signer": clean_domain,
                "expiration": "2027-01-01T00:00:00Z",
            },
        }

    auth_latency = 14.2
    total_latency_ms = round(root_latency + tld_latency + auth_latency, 2)

    answers = auth_info.get("records", {}).get(qtype, auth_info.get("records", {}).get("A", ["213.230.96.51"]))
    if isinstance(answers, str):
        answers = [answers]
    elif not isinstance(answers, list):
        answers = list(answers)
    final_ip = answers[0] if answers else "213.230.96.51"

    # Construct step-by-step resolution trace
    step1_root = {
        "step_num": 1,
        "level": "ROOT",
        "title": f"Query Root Server ({root_info['letter']}.root-servers.net)",
        "server_name": root_info["fqdn"],
        "server_ip": root_info["ipv4"],
        "server_operator": root_info["operator"],
        "query": f"{clean_domain} IN {qtype}",
        "response_type": "REFERRAL",
        "status": "NOERROR",
        "records": [
            f"{tld}. IN NS {tld_info['nameservers'][0]['name']}",
            f"{tld_info['nameservers'][0]['name']} IN A {tld_info['nameservers'][0]['ip']} (GLUE)",
            f"{tld}. IN DS {tld_info.get('ds_key_tag', 48210)} {tld_info.get('ds_algorithm', 'RSASHA256')} {tld_info.get('ds_digest', '49A1F3...')[:24]}...",
        ],
        "dnssec_status": "SECURE",
        "dnssec_validation": "Root Zone KSK signed DS delegation for TLD",
        "latency_ms": root_latency,
    }

    step2_tld = {
        "step_num": 2,
        "level": "TLD",
        "title": f"Query TLD Registry (.{tld})",
        "server_name": tld_info["nameservers"][0]["name"],
        "server_ip": tld_info["nameservers"][0]["ip"],
        "server_operator": tld_info["operator"],
        "query": f"{clean_domain} IN {qtype}",
        "response_type": "REFERRAL",
        "status": "NOERROR",
        "records": [
            f"{clean_domain}. IN NS {auth_info['nameservers'][0]['name']}",
            f"{auth_info['nameservers'][0]['name']} IN A {auth_info['nameservers'][0]['ip']} (GLUE)",
        ],
        "dnssec_status": "SECURE" if auth_info.get("dnssec") else "INSECURE",
        "dnssec_validation": "TLD Zone ZSK validates DS record for authoritative zone" if auth_info.get("dnssec") else "No DS record published by parent TLD",
        "latency_ms": tld_latency,
    }

    step3_auth = {
        "step_num": 3,
        "level": "AUTHORITATIVE",
        "title": f"Query Authoritative Name Server ({auth_info['nameservers'][0]['name']})",
        "server_name": auth_info["nameservers"][0]["name"],
        "server_ip": auth_info["nameservers"][0]["ip"],
        "server_operator": f"Authoritative DNS for {clean_domain}",
        "query": f"{clean_domain} IN {qtype}",
        "response_type": "ANSWER",
        "status": "NOERROR",
        "records": [f"{clean_domain}. 3600 IN {qtype} {ans}" for ans in answers],
        "dnssec_status": "SECURE" if auth_info.get("dnssec") else "INSECURE",
        "dnssec_validation": f"RRSIG valid: signature verified with Key Tag {auth_info.get('dnssec_details', {}).get('key_tag', 'N/A')}" if auth_info.get("dnssec") else "Unsigned response",
        "latency_ms": auth_latency,
    }

    dnssec_chain = [
        "Root Trust Anchor (KSK-2017 / KSK-2024)",
        f"Root DS -> .{tld} KSK/ZSK",
        f".{tld} DS -> {clean_domain} KSK" if auth_info.get("dnssec") else f".{tld} No DS (Insecure chain)",
        f"{clean_domain} ZSK -> RRSIG ({qtype})" if auth_info.get("dnssec") else "Zone unsigned",
    ]

    return {
        "ok": True,
        "domain": clean_domain,
        "qtype": qtype,
        "final_ip": final_ip,
        "answers": answers,
        "total_latency_ms": total_latency_ms,
        "dnssec": {
            "valid": bool(auth_info.get("dnssec")),
            "status": "SECURE" if auth_info.get("dnssec") else "INSECURE",
            "algorithm": auth_info.get("dnssec_details", {}).get("algorithm", "RSASHA256 (Alg 8)"),
            "key_tag": auth_info.get("dnssec_details", {}).get("key_tag", 0),
            "chain": dnssec_chain,
        },
        "steps": [step1_root, step2_tld, step3_auth],
    }


def validate_rpki(asn: int, prefix: str, max_length: Optional[int] = None) -> Dict[str, Any]:
    """Validates an IP prefix announcement against the RPKI Route Origin Authorization (ROA) database."""
    asn = int(asn)
    prefix_clean = (prefix or "").strip()

    # Search for exact or covering ROA via CIDR containment
    matching_roas: List[Dict[str, Any]] = []
    announced_net = None
    try:
        announced_net = ipaddress.ip_network(prefix_clean, strict=False)
        for r in ROA_DATABASE:
            roa_net = ipaddress.ip_network(r["prefix"], strict=False)
            if announced_net.version == roa_net.version and announced_net.subnet_of(roa_net):
                matching_roas.append(r)
        # Most specific ROA first
        matching_roas.sort(key=lambda r: ipaddress.ip_network(r["prefix"], strict=False).prefixlen, reverse=True)
    except ValueError:
        matching_roas = [r for r in ROA_DATABASE if r["prefix"] == prefix_clean]

    if not matching_roas:
        # Prefix not in database -> NOT_FOUND
        return {
            "status": "NOT_FOUND",
            "asn": asn,
            "prefix": prefix_clean,
            "valid": False,
            "reason": "No matching ROA found in RPKI Trust Anchors (ARIN, RIPE NCC, APNIC, LACNIC, AFRINIC)",
            "roa": None,
        }

    current_len = announced_net.prefixlen if announced_net is not None else None
    if current_len is None:
        try:
            current_len = int(prefix_clean.split("/")[1])
        except Exception:
            current_len = None

    # RFC 6811: VALID if any covering ROA matches ASN and max_length
    for roa in matching_roas:
        eff_maxlen = roa["max_length"] if max_length is None else int(max_length)
        if roa["asn"] == asn and (current_len is None or current_len <= eff_maxlen):
            return {
                "status": "VALID",
                "asn": asn,
                "prefix": prefix_clean,
                "valid": True,
                "reason": f"Announced by authorized AS{asn} ({roa['owner']}) within max_length /{eff_maxlen}",
                "roa": roa,
            }

    # Check if ASN matched a covering ROA but prefix length exceeded max_length
    asn_roas = [r for r in matching_roas if r["asn"] == asn]
    if asn_roas and current_len is not None:
        roa = asn_roas[0]
        eff_maxlen = roa["max_length"] if max_length is None else int(max_length)
        return {
            "status": "INVALID_MAX_LENGTH",
            "asn": asn,
            "prefix": prefix_clean,
            "valid": False,
            "reason": f"Prefix length /{current_len} exceeds ROA max_length /{eff_maxlen}",
            "roa": roa,
        }

    roa = matching_roas[0]
    return {
        "status": "INVALID_ASN",
        "asn": asn,
        "prefix": prefix_clean,
        "valid": False,
        "reason": f"BGP Origin Hijack detected! Announced by AS{asn}, but authorized owner is AS{roa['asn']} ({roa['owner']})",
        "roa": roa,
    }


def calculate_bgp_path(
    source_as: int = 2852,
    dest_as: int = 15169,
    prefix: Optional[str] = None,
) -> Dict[str, Any]:
    """Calculates the BGP Best Path between two Autonomous Systems using RFC 4271 BGP decision rules.

    Evaluates:
    1. Highest LOCAL_PREF (Customer: 200 > Peer: 150 > Transit Provider: 100)
    2. Shortest AS_PATH length
    3. Lowest Origin code (IGP < EGP < Incomplete)
    4. Lowest MED (Multi-Exit Discriminator)
    5. eBGP over iBGP
    6. Lowest IGP metric to Next-Hop
    """
    source_as = int(source_as or 2852)
    dest_as = int(dest_as or 15169)
    prefix_val = prefix or ("8.8.8.0/24" if dest_as == 15169 else "1.1.1.0/24" if dest_as == 13335 else "213.230.64.0/19")

    rpki_result = validate_rpki(dest_as, prefix_val)

    # Candidate paths generation based on realistic network graph
    candidate_paths: List[Dict[str, Any]] = []

    if source_as == 2852 and dest_as == 15169:
        # Path 1: Direct Peering at TAS-IX (Uztelecom <-> Google Cache/Peering at TAS-IX)
        candidate_paths.append({
            "path_id": "P1-TAS-IX",
            "as_path": [2852, 15169],
            "as_path_names": ["AS2852 Uztelecom", "AS15169 Google"],
            "as_path_len": 2,
            "relationship": "Settlement-Free Peering (TAS-IX)",
            "local_pref": 150,
            "origin": "IGP",
            "med": 0,
            "ebgp": True,
            "igp_cost": 5,
            "status": "BEST_PATH",
            "decision_note": "Direct Settlement-Free Peer via TAS-IX route server (highest LOCAL_PREF 150 & shortest AS_PATH 2).",
        })
        # Path 2: Via Tier-1 Lumen (AS3356)
        candidate_paths.append({
            "path_id": "P2-LUMEN",
            "as_path": [2852, 3356, 15169],
            "as_path_names": ["AS2852 Uztelecom", "AS3356 Lumen", "AS15169 Google"],
            "as_path_len": 3,
            "relationship": "Paid IP Transit (Lumen)",
            "local_pref": 100,
            "origin": "IGP",
            "med": 10,
            "ebgp": True,
            "igp_cost": 25,
            "status": "BACKUP",
            "decision_note": "Lower LOCAL_PREF (100) and longer AS_PATH (3 hops) than direct peer.",
        })
        # Path 3: Via Tier-1 Telia / Arelion (AS1299)
        candidate_paths.append({
            "path_id": "P3-TELIA",
            "as_path": [2852, 1299, 15169],
            "as_path_names": ["AS2852 Uztelecom", "AS1299 Arelion", "AS15169 Google"],
            "as_path_len": 3,
            "relationship": "Paid IP Transit (Arelion)",
            "local_pref": 100,
            "origin": "IGP",
            "med": 20,
            "ebgp": True,
            "igp_cost": 28,
            "status": "BACKUP",
            "decision_note": "Lower LOCAL_PREF (100) and higher MED (20) than Lumen.",
        })
    elif source_as == 2852 and dest_as == 13335:
        # Path 1: Direct Cloudflare peering at TAS-IX
        candidate_paths.append({
            "path_id": "P1-TAS-IX",
            "as_path": [2852, 13335],
            "as_path_names": ["AS2852 Uztelecom", "AS13335 Cloudflare"],
            "as_path_len": 2,
            "relationship": "Settlement-Free Peering (TAS-IX)",
            "local_pref": 150,
            "origin": "IGP",
            "med": 0,
            "ebgp": True,
            "igp_cost": 4,
            "status": "BEST_PATH",
            "decision_note": "Direct Settlement-Free Peer via TAS-IX (LOCAL_PREF 150).",
        })
        # Path 2: Via Telia (AS1299)
        candidate_paths.append({
            "path_id": "P2-TELIA",
            "as_path": [2852, 1299, 13335],
            "as_path_names": ["AS2852 Uztelecom", "AS1299 Arelion", "AS13335 Cloudflare"],
            "as_path_len": 3,
            "relationship": "Paid IP Transit (Arelion)",
            "local_pref": 100,
            "origin": "IGP",
            "med": 15,
            "ebgp": True,
            "igp_cost": 26,
            "status": "BACKUP",
            "decision_note": "Transit provider path with lower LOCAL_PREF (100).",
        })
    else:
        # General AS path generation (avoid duplicate ASNs if source/dest is a Tier-1 or identical)
        if source_as == dest_as:
            p1_path = [source_as]
            p2_path = [source_as]
        else:
            p1_path = [source_as, 3356, dest_as] if source_as != 3356 and dest_as != 3356 else [source_as, dest_as]
            p2_path = [source_as, 1299, dest_as] if source_as != 1299 and dest_as != 1299 else [source_as, dest_as]
        candidate_paths.append({
            "path_id": "P1-DIRECT-TRANSIT",
            "as_path": p1_path,
            "as_path_names": [f"AS{a}" for a in p1_path],
            "as_path_len": len(p1_path),
            "relationship": "Primary Transit / Peer",
            "local_pref": 150 if dest_as in (15169, 13335) else 100,
            "origin": "IGP",
            "med": 0,
            "ebgp": True,
            "igp_cost": 15,
            "status": "BEST_PATH",
            "decision_note": "Shortest AS_PATH and preferred Tier-1 backbone.",
        })
        candidate_paths.append({
            "path_id": "P2-SECONDARY-TRANSIT",
            "as_path": p2_path,
            "as_path_names": [f"AS{a}" if a != 1299 else "AS1299 Arelion" for a in p2_path],
            "as_path_len": len(p2_path),
            "relationship": "Secondary Transit",
            "local_pref": 100,
            "origin": "IGP",
            "med": 10,
            "ebgp": True,
            "igp_cost": 22,
            "status": "BACKUP",
            "decision_note": "Secondary Tier-1 route with higher IGP cost.",
        })

    # Sort according to BGP best path rules:
    # 1. highest local_pref, 2. shortest as_path_len, 3. lowest med, 4. lowest igp_cost
    candidate_paths.sort(key=lambda p: (-p["local_pref"], p["as_path_len"], p["med"], p["igp_cost"]))

    # Mark first as winner
    for i, p in enumerate(candidate_paths):
        if i == 0:
            p["status"] = "SELECTED_BEST_PATH"
        else:
            p["status"] = "DISCARDED"

    best_path = candidate_paths[0]

    return {
        "ok": True,
        "source_as": source_as,
        "dest_as": dest_as,
        "prefix": prefix_val,
        "rpki": rpki_result,
        "best_path": best_path["as_path"],
        "best_path_names": best_path["as_path_names"],
        "winning_reason": f"Path '{best_path['path_id']}' won via BGP Decision Rule: Highest LOCAL_PREF ({best_path['local_pref']}) and shortest AS_PATH (length {best_path['as_path_len']}).",
        "candidates": candidate_paths,
    }


def calculate_subsea_latency(city_a: str, city_b: str) -> Dict[str, Any]:
    """Calculates geodesic distance, fiber routing distance, propagation delay, and RTT.

    Accounts for speed of light in silica fiber (n = 1.4682), routing inflation
    factors, and identifies real-world subsea cables traversed.
    """
    name_a, coords_a = resolve_city_coords(city_a)
    name_b, coords_b = resolve_city_coords(city_b)

    key_a = normalize_city_name(city_a)
    key_b = normalize_city_name(city_b)

    geodesic_km = haversine_distance(coords_a, coords_b)

    # Determine if route crosses transatlantic, transpacific, or eurasian subsea paths
    transpacific = (
        ("tokyo" in (key_a, key_b) or "singapore" in (key_a, key_b)) and
        ("los_angeles" in (key_a, key_b) or "ashburn" in (key_a, key_b) or "seattle" in (key_a, key_b))
    )
    transatlantic = (
        ("new_york" in (key_a, key_b) or "ashburn" in (key_a, key_b)) and
        ("london" in (key_a, key_b) or "frankfurt" in (key_a, key_b) or "paris" in (key_a, key_b) or "amsterdam" in (key_a, key_b))
    )
    south_atlantic = (
        ("sao_paulo" in (key_a, key_b)) and
        ("madrid" in (key_a, key_b) or "lisbon" in (key_a, key_b) or "london" in (key_a, key_b) or "frankfurt" in (key_a, key_b))
    )
    eurasian = (
        ("tashkent" in (key_a, key_b) or "dubai" in (key_a, key_b) or "mumbai" in (key_a, key_b)) and
        ("frankfurt" in (key_a, key_b) or "singapore" in (key_a, key_b) or "london" in (key_a, key_b))
    )

    # Select subsea cables involved
    traversed_cables: List[Dict[str, Any]] = []
    if transatlantic:
        traversed_cables.extend([SUBSEA_CABLES["dunant"], SUBSEA_CABLES["marea"], SUBSEA_CABLES["tat14"]])
    elif transpacific:
        traversed_cables.append(SUBSEA_CABLES["faster"])
    elif south_atlantic:
        traversed_cables.append(SUBSEA_CABLES["ellalink"])
    elif eurasian and "singapore" in (key_a, key_b):
        traversed_cables.append(SUBSEA_CABLES["seamewe5"])

    # Routing factor
    has_subsea = len(traversed_cables) > 0 or geodesic_km > 3000
    routing_factor = ROUTING_FACTOR_SUBSEA if has_subsea else ROUTING_FACTOR_TERRESTRIAL
    fiber_distance_km = round(geodesic_km * routing_factor, 1)

    # Theoretical optical propagation delay
    one_way_propagation_ms = round(fiber_distance_km * DELAY_PER_KM_MS, 2)
    theoretical_rtt_ms = round(one_way_propagation_ms * 2.0, 2)

    # Check calibrated real-world RTT
    calibrated_key1 = (key_a, key_b)
    calibrated_key2 = (key_b, key_a)
    real_world_rtt = REAL_WORLD_RTT.get(calibrated_key1, REAL_WORLD_RTT.get(calibrated_key2))

    if real_world_rtt is None:
        # Model realistic router buffering, optical amplifiers (EDFA), and FEC overhead (~15-25% over theoretical RTT)
        real_world_rtt = round(theoretical_rtt_ms * 1.22 + 2.5, 1)

    optical_efficiency_pct = round((theoretical_rtt_ms / real_world_rtt) * 100.0, 1) if real_world_rtt > 0 else 85.0

    return {
        "ok": True,
        "city_a": name_a,
        "city_b": name_b,
        "coords_a": coords_a,
        "coords_b": coords_b,
        "geodesic_distance_km": round(geodesic_km, 1),
        "fiber_distance_km": fiber_distance_km,
        "routing_factor": routing_factor,
        "optical_speed_km_s": round(SPEED_OF_LIGHT_FIBER_KM_S, 1),
        "refractive_index_n": FIBER_REFRACTIVE_INDEX_N,
        "one_way_propagation_ms": one_way_propagation_ms,
        "theoretical_rtt_ms": theoretical_rtt_ms,
        "real_world_measured_rtt_ms": real_world_rtt,
        "optical_efficiency_pct": optical_efficiency_pct,
        "subsea_cables_traversed": [c["name"] for c in traversed_cables],
        "cables_details": traversed_cables,
        "breakdown": {
            "optical_transit_ms": theoretical_rtt_ms,
            "router_forwarding_ms": round(max(0.0, real_world_rtt - theoretical_rtt_ms) * 0.6, 2),
            "edfa_repeater_fec_ms": round(max(0.0, real_world_rtt - theoretical_rtt_ms) * 0.4, 2),
        },
    }


def simulate_anycast(
    client_location: str = "Tashkent",
    anycast_ip: str = "1.1.1.1",
) -> Dict[str, Any]:
    """Simulates multi-homed BGP Anycast routing for a global IP (e.g. 1.1.1.1 or 8.8.8.8).

    Calculates distances to 10+ global Anycast Points of Presence (PoPs), selects
    the optimal PoP via shortest BGP path and latency, and simulates automated failover.
    """
    client_name, client_coords = resolve_city_coords(client_location)
    anycast_ip = anycast_ip or "1.1.1.1"

    evaluated_pops: List[Dict[str, Any]] = []

    for pop_id, pop in ANYCAST_POPS.items():
        if not pop.get("active", True):
            continue
        dist_km = haversine_distance(client_coords, pop["coords"])
        fiber_km = dist_km * (ROUTING_FACTOR_SUBSEA if dist_km > 3000 else ROUTING_FACTOR_TERRESTRIAL)
        # Latency is one-way optical propagation + base POP processing delay
        latency_ms = round(fiber_km * DELAY_PER_KM_MS + pop["base_latency_ms"], 2)

        # BGP AS hops estimation
        bgp_hops = 1 if pop_id == "tashkent" and "tashkent" in normalize_city_name(client_location) else (2 if dist_km < 3500 else 3)

        evaluated_pops.append({
            "id": pop["id"],
            "city": pop["city"],
            "country": pop["country"],
            "coords": pop["coords"],
            "operator": pop["operator"],
            "asn": pop["asn"],
            "active": pop["active"],
            "capacity_gbps": pop["capacity_gbps"],
            "distance_km": round(dist_km, 1),
            "fiber_km": round(fiber_km, 1),
            "latency_ms": latency_ms,
            "bgp_hops": bgp_hops,
        })

    # Sort by latency
    evaluated_pops.sort(key=lambda p: p["latency_ms"])

    # Winner: lowest latency
    selected_pop = evaluated_pops[0]
    # Failover: second lowest
    failover_pop = evaluated_pops[1] if len(evaluated_pops) > 1 else evaluated_pops[0]

    return {
        "ok": True,
        "anycast_ip": anycast_ip,
        "client_location": client_name,
        "client_coords": client_coords,
        "total_active_pops": len(ANYCAST_POPS),
        "selected_pop": selected_pop,
        "failover_pop": failover_pop,
        "failover_latency_delta_ms": round(failover_pop["latency_ms"] - selected_pop["latency_ms"], 2),
        "all_pops": evaluated_pops,
        "summary": f"Traffic from {client_name} to {anycast_ip} routed to nearest Anycast PoP '{selected_pop['city']}' ({selected_pop['latency_ms']} ms). If failed, reroutes to '{failover_pop['city']}' ({failover_pop['latency_ms']} ms).",
    }


def trace_packet_journey(
    url: str = "https://www.google.com",
    client_geo: str = "Tashkent",
) -> Dict[str, Any]:
    """Generates the authoritative 14-Step Timeline 'Life of a Packet'.

    Traces packet from browser socket creation in client host across local LAN,
    ISP FTTH, BGP transit, subsea optical fiber, IXP peering, datacenter leaf-spine,
    Anycast load balancer, TLS 1.3 termination, and origin web server render.
    """
    url_clean = (url or "https://www.google.com").strip()
    client_name, _ = resolve_city_coords(client_geo or "Tashkent")

    hops = [
        {
            "step": 1,
            "name": "Browser Socket Initialization",
            "layer": "L7 Application / OS Syscall",
            "device": "Client PC (Browser Engine)",
            "protocol": "POSIX socket() / TLS Context",
            "description": "User enters URL or presses Enter. Browser calls getaddrinfo(), initializes TLS 1.3 cryptographic context, and reserves ephemeral TCP client port 54321.",
            "headers": "AF_INET, SOCK_STREAM, SO_REUSEADDR, TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384",
            "latency_inc_ms": 0.2,
            "cumulative_ms": 0.2,
            "security": "Sandboxed process context, Content Security Policy (CSP)",
        },
        {
            "step": 2,
            "name": "Recursive DNS Query & DNSSEC Validation",
            "layer": "L7 / L4 Transport",
            "device": "Local Stub Resolver -> DNS Cache",
            "protocol": "DNS / UDP Port 53 (or DoH 443)",
            "description": "Checks OS DNS cache (cache miss). Dispatches UDP query to recursive resolver. Resolver queries Root K-cluster, .com TLD registry, and authoritative nameserver. Validates DNSSEC chain.",
            "headers": "Query: google.com IN A, Flags: RD (Recursion Desired), EDNS0 DO=1 (DNSSEC OK)",
            "latency_inc_ms": 12.0,
            "cumulative_ms": 12.2,
            "security": "DNSSEC RRSIG and DS digest validated against Root KSK-2017",
        },
        {
            "step": 3,
            "name": "ARP Gateway Address Resolution",
            "layer": "L2 Data Link",
            "device": "Client Network Interface Card (NIC)",
            "protocol": "ARP (EtherType 0x0806)",
            "description": "Destination IP is outside client subnet (192.168.1.0/24). Client queries ARP broadcast to find MAC address of default gateway (192.168.1.1). Router replies with its MAC.",
            "headers": "ARP Request: Who has 192.168.1.1? Tell 192.168.1.100 (ff:ff:ff:ff:ff:ff)",
            "latency_inc_ms": 0.4,
            "cumulative_ms": 12.6,
            "security": "Dynamic ARP Inspection (DAI) / DHCP Snooping check",
        },
        {
            "step": 4,
            "name": "LAN Switch Ingress & MAC Switching",
            "layer": "L2 Data Link",
            "device": "Access Switch (Layer 2)",
            "protocol": "IEEE 802.3 Ethernet / 802.1Q VLAN",
            "description": "Ethernet frame arrives on port eth1. Switch examines destination MAC, consults Content Addressable Memory (CAM table), and forwards out port eth2 toward gateway router.",
            "headers": "Src: 02:42:c0:a8:01:64, Dst: 02:42:c0:a8:01:01, EtherType: 0x0800, VLAN 10",
            "latency_inc_ms": 0.1,
            "cumulative_ms": 12.7,
            "security": "Port Security (max 1 MAC), BPDU Guard enabled",
        },
        {
            "step": 5,
            "name": "Home Gateway NAT & Conntrack",
            "layer": "L3 Network / L4 Transport",
            "device": "CPE Router / Home Gateway",
            "protocol": "IPv4 / NAT Port Address Translation (PAT)",
            "description": "Router applies PAT (masquerade), translating private source 192.168.1.100:54321 to public WAN IP 185.139.137.50:49152. Decrements IPv4 TTL from 64 to 63.",
            "headers": "Src IP: 185.139.137.50:49152, Dst IP: 142.250.185.206:443, TTL: 63",
            "latency_inc_ms": 0.5,
            "cumulative_ms": 13.2,
            "security": "Stateful Firewall Conntrack table (ESTABLISHED,RELATED)",
        },
        {
            "step": 6,
            "name": "Access ISP Aggregation (Uztelecom FTTH)",
            "layer": "L2 / L3 Metro Network",
            "device": "GPON OLT -> BRAS / BNG Gateway",
            "protocol": "PPPoE / IPoE / MPLS VPN",
            "description": "Optical network unit (ONT) modulates optical signal at 1310 nm into passive optical splitter. BRAS/BNG authenticates subscriber via RADIUS and applies QoS rate shaping (CIR/PIR).",
            "headers": "PPPoE Session ID: 0x1a40, MPLS Inner Label: 104201, DSCP: CS0",
            "latency_inc_ms": 3.5,
            "cumulative_ms": 16.7,
            "security": "Subscriber isolation, anti-spoofing uRPF (Unicast Reverse Path Forwarding)",
        },
        {
            "step": 7,
            "name": "BGP Core Transit Hop (Tier-1 Lumen AS3356)",
            "layer": "L3 Core Routing",
            "device": "Regional Core Border Router (Cisco 8000 / Juniper PTX)",
            "protocol": "BGP4 / MPLS Segment Routing (SR-MPLS)",
            "description": "Uztelecom AS2852 border router hands packet to Tier-1 provider Lumen AS3356 via eBGP. Router performs Longest Prefix Match (LPM) in FIB lookup engine.",
            "headers": "eBGP Next-Hop: 213.230.96.2, AS_PATH: [2852, 3356], TTL: 61",
            "latency_inc_ms": 14.0,
            "cumulative_ms": 30.7,
            "security": "RPKI ROA validated (Valid Route Origin AS15169)",
        },
        {
            "step": 8,
            "name": "Subsea Optical Fiber Crossing",
            "layer": "L1 Physical Layer",
            "device": "Subsea Optical Transponder (DWDM)",
            "protocol": "OTN (OTU4) / 100G QPSK Modulation",
            "description": "Signal is modulated at 1550 nm C-Band laser across transatlantic fiber cable (Dunant / MAREA). Submerged optical amplifiers (EDFA) boost laser photons every 60 km across the seabed.",
            "headers": "DWDM Wavelength: 193.1 THz (Channel 31), FEC (Forward Error Correction)",
            "latency_inc_ms": 24.0,
            "cumulative_ms": 54.7,
            "security": "Optical dispersion compensation, submarine cable physical protection",
        },
        {
            "step": 9,
            "name": "Internet Exchange Point (IXP Peering Fabric)",
            "layer": "L2 / L3 Peering Fabric",
            "device": "DE-CIX Frankfurt / AMS-IX Route Server",
            "protocol": "Ethernet Switching / BGP RS (AS6777)",
            "description": "Transit provider hands packet over IXP switching matrix to Google AS15169 via settlement-free cross-connect. 100 Gbps LR4 optical transceiver forwards frame across route server peering fabric.",
            "headers": "IXP Peering VLAN: 400, Jumbo Frame MTU 9000, BGP MED 0",
            "latency_inc_ms": 2.0,
            "cumulative_ms": 56.7,
            "security": "IXP MAC-limit filtering, BGP Prefix filtering & RPKI drop-invalid",
        },
        {
            "step": 10,
            "name": "Datacenter Border Leaf Gateway",
            "layer": "L3 Datacenter Fabric",
            "device": "Google Datacenter Border Router",
            "protocol": "BGP EVPN / VXLAN Overlay",
            "description": "Packet arrives at cloud datacenter campus perimeter. Ingress leaf router encapsulates IPv4 packet inside VXLAN overlay header (VNI 50001) across 400G spine-leaf Clos network.",
            "headers": "Outer UDP: 4789, VXLAN VNI: 50001, Inner Dest IP: 10.200.4.15",
            "latency_inc_ms": 1.5,
            "cumulative_ms": 58.2,
            "security": "Border DDoS mitigation (Google Project Shield / Cloud Armor)",
        },
        {
            "step": 11,
            "name": "Anycast Layer-4 Load Balancer",
            "layer": "L4 Load Balancing",
            "device": "Maglev / Katran Consistent Hashing Director",
            "protocol": "Consistent Hashing Ring / IP-in-IP (GRE)",
            "description": "Maglev Layer-4 load balancer receives packet. Evaluates 5-tuple (src_ip, src_port, dst_ip, dst_port, proto) against lookup ring table without maintaining shared connection state.",
            "headers": "Lookup Table Index: 48102, Target Proxy VIP: 10.200.4.15:443",
            "latency_inc_ms": 0.3,
            "cumulative_ms": 58.5,
            "security": "SYN Cookie flood protection, zero-loss rolling backend updates",
        },
        {
            "step": 12,
            "name": "Reverse Proxy & TLS 1.3 Termination",
            "layer": "L7 Application / Cryptography",
            "device": "Envoy / Nginx Edge Reverse Proxy",
            "protocol": "TLS 1.3 / HTTP/2 (ALPN h2)",
            "description": "Proxy completes TLS 1.3 handshake (ECDHE key exchange via Curve25519, AES-256-GCM cipher). Decrypts application payload, parses HTTP GET headers, and initiates internal gRPC RPC call.",
            "headers": "TLS_AES_256_GCM_SHA384, SNI: google.com, :method: GET, :path: /",
            "latency_inc_ms": 2.5,
            "cumulative_ms": 61.0,
            "security": "Mutual TLS (mTLS) to internal microservices, WAF inspection",
        },
        {
            "step": 13,
            "name": "Origin Web Application Microservice",
            "layer": "L7 Application Backend",
            "device": "Origin Container Pod (Python / Go / Node)",
            "protocol": "HTTP/2 / gRPC / PostgreSQL",
            "description": "Web service container receives request. Queries in-memory Redis cache and distributed database, renders HTML/JSON response stream, and returns HTTP 200 OK.",
            "headers": "HTTP/2 200 OK, Content-Type: text/html, Cache-Control: max-age=3600",
            "latency_inc_ms": 8.0,
            "cumulative_ms": 69.0,
            "security": "Database parameterized query (SQLi immune), RBAC auth context",
        },
        {
            "step": 14,
            "name": "Response Stream Return & DOM Rendering",
            "layer": "L1 - L7 Full Return Loop",
            "device": "Browser Rendering Engine (Blink / Gecko)",
            "protocol": "TCP ACK / Optical Return / DOM Tree",
            "description": "Response packet traverses reverse optical path across subsea fiber and access ISP. Browser TCP stack acknowledges segments, reassembles payload, parses DOM tree, and paints page.",
            "headers": "TCP ACK Window: 65535, First Contentful Paint (FCP): 138 ms",
            "latency_inc_ms": 69.0,
            "cumulative_ms": 138.0,
            "security": "Subresource Integrity (SRI) verified, Secure Cookie flagged",
        },
    ]

    return {
        "ok": True,
        "url": url_clean,
        "client_geo": client_name,
        "target_ip": "142.250.185.206",
        "total_hops": len(hops),
        "one_way_latency_ms": 69.0,
        "total_rtt_ms": 138.0,
        "hops": hops,
    }


def generate_mini_internet_project() -> Dict[str, Any]:
    """Generates a complete, authentic NetLab project dict simulating the Internet in miniature.

    Complies with NetLab project schema:
    - Host PC (client in Tashkent)
    - Home NAT Gateway Router (rhome)
    - National Access ISP (risp, AS2852 Uztelecom)
    - Tier-1 Transit Provider A (rlumen, AS3356 Lumen)
    - Tier-1 Transit Provider B (rtelia, AS1299 Arelion)
    - Central IXP Peering Switch (sixp, DE-CIX)
    - Cloud Datacenter Border Router (rcloud, AS15169 Google)
    - Root DNS Server Cluster (dnsroot, K-Root)
    - National TLD DNS Server (dnstld, .uz TLD)
    - Origin Web Server (sorigin, HTTP/HTTPS)
    """
    return {
        "version": 1,
        "name": "mini_internet",
        "notes": "Miniature Global Internet simulation: Host PC (Tashkent), Home Router with NAT, Access ISP (Uztelecom AS2852), Tier-1 Transit (Lumen AS3356 & Telia AS1299), IXP Peering Fabric (DE-CIX), Root & TLD DNS, and Cloud Datacenter Origin.",
        "p4_programs": {},
        "controllers": {},
        "scenarios": {
            "subsea_cable_cut": {
                "name": "subsea_cable_cut",
                "label": "Dunant Subsea Cable Cut (Failover to MAREA)",
                "events": [
                    {"time": 5, "action": "link_down", "target": "8"},
                    {"time": 25, "action": "link_up", "target": "8"},
                ],
            }
        },
        "devices": {
            "client": {
                "id": 1,
                "type": "host",
                "x": 60,
                "y": 320,
                "config": {
                    "interfaces": {"client-eth1": {"ip": "192.168.1.100/24"}},
                    "gateway": "192.168.1.1",
                    "routes": [],
                },
            },
            "rhome": {
                "id": 2,
                "type": "router",
                "x": 180,
                "y": 320,
                "config": {
                    "interfaces": {
                        "rhome-eth1": {"ip": "192.168.1.1/24"},
                        "rhome-eth2": {"ip": "185.139.137.50/30"},
                    },
                    "gateway": "185.139.137.49",
                    "routes": [{"prefix": "0.0.0.0/0", "via": "185.139.137.49"}],
                },
            },
            "risp": {
                "id": 3,
                "type": "router",
                "x": 320,
                "y": 320,
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "risp-eth1": {"ip": "185.139.137.49/30"},
                        "risp-eth2": {"ip": "195.158.1.254/24"},
                        "risp-eth3": {"ip": "213.230.96.1/30"},
                        "risp-eth4": {"ip": "213.230.96.5/30"},
                    },
                    "bgp": {
                        "asn": 2852,
                        "router_id": "213.230.96.1",
                        "networks": ["185.139.137.0/24", "195.158.1.0/24"],
                        "neighbors": [
                            {"ip": "213.230.96.2", "remote_as": 3356},
                            {"ip": "213.230.96.6", "remote_as": 1299},
                        ],
                    },
                },
            },
            "rlumen": {
                "id": 4,
                "type": "router",
                "x": 480,
                "y": 220,
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "rlumen-eth1": {"ip": "213.230.96.2/30"},
                        "rlumen-eth2": {"ip": "193.0.14.254/24"},
                        "rlumen-eth3": {"ip": "4.69.130.1/30"},
                        "rlumen-eth4": {"ip": "4.69.140.1/24"},
                    },
                    "bgp": {
                        "asn": 3356,
                        "router_id": "4.69.130.1",
                        "networks": ["193.0.14.0/24"],
                        "neighbors": [
                            {"ip": "213.230.96.1", "remote_as": 2852},
                            {"ip": "4.69.130.2", "remote_as": 1299},
                            {"ip": "4.69.140.10", "remote_as": 15169},
                        ],
                    },
                },
            },
            "rtelia": {
                "id": 5,
                "type": "router",
                "x": 480,
                "y": 420,
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "rtelia-eth1": {"ip": "213.230.96.6/30"},
                        "rtelia-eth2": {"ip": "4.69.130.2/30"},
                        "rtelia-eth3": {"ip": "4.69.140.2/24"},
                    },
                    "bgp": {
                        "asn": 1299,
                        "router_id": "4.69.130.2",
                        "neighbors": [
                            {"ip": "213.230.96.5", "remote_as": 2852},
                            {"ip": "4.69.130.1", "remote_as": 3356},
                            {"ip": "4.69.140.10", "remote_as": 15169},
                        ],
                    },
                },
            },
            "sixp": {
                "id": 6,
                "type": "switch",
                "x": 640,
                "y": 320,
                "config": {
                    "mode": "standalone",
                    "stp": False,
                },
            },
            "rcloud": {
                "id": 7,
                "type": "router",
                "x": 780,
                "y": 320,
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "rcloud-eth1": {"ip": "4.69.140.10/24"},
                        "rcloud-eth2": {"ip": "142.250.185.1/24"},
                    },
                    "bgp": {
                        "asn": 15169,
                        "router_id": "142.250.185.1",
                        "networks": ["142.250.185.0/24"],
                        "neighbors": [
                            {"ip": "4.69.140.1", "remote_as": 3356},
                            {"ip": "4.69.140.2", "remote_as": 1299},
                        ],
                    },
                },
            },
            "dnsroot": {
                "id": 8,
                "type": "server",
                "x": 480,
                "y": 80,
                "config": {
                    "interfaces": {"dnsroot-eth1": {"ip": "193.0.14.129/24"}},
                    "gateway": "193.0.14.254",
                    "routes": [],
                },
            },
            "dnstld": {
                "id": 9,
                "type": "server",
                "x": 320,
                "y": 80,
                "config": {
                    "interfaces": {"dnstld-eth1": {"ip": "195.158.1.1/24"}},
                    "gateway": "195.158.1.254",
                    "routes": [],
                },
            },
            "sorigin": {
                "id": 10,
                "type": "server",
                "x": 920,
                "y": 320,
                "config": {
                    "interfaces": {"sorigin-eth1": {"ip": "142.250.185.206/24"}},
                    "gateway": "142.250.185.1",
                    "routes": [],
                },
            },
        },
        "links": {
            "1": {"a": {"dev": "client", "port": 1}, "b": {"dev": "rhome", "port": 1}, "params": {"delay": "1ms", "bandwidth": 1000}},
            "2": {"a": {"dev": "rhome", "port": 2}, "b": {"dev": "risp", "port": 1}, "params": {"delay": "2ms", "bandwidth": 1000}},
            "3": {"a": {"dev": "risp", "port": 2}, "b": {"dev": "dnstld", "port": 1}, "params": {"delay": "3ms", "bandwidth": 1000}},
            "4": {"a": {"dev": "risp", "port": 3}, "b": {"dev": "rlumen", "port": 1}, "params": {"delay": "18ms", "bandwidth": 10000}},
            "5": {"a": {"dev": "risp", "port": 4}, "b": {"dev": "rtelia", "port": 1}, "params": {"delay": "20ms", "bandwidth": 10000}},
            "6": {"a": {"dev": "rlumen", "port": 2}, "b": {"dev": "dnsroot", "port": 1}, "params": {"delay": "4ms", "bandwidth": 1000}},
            "7": {"a": {"dev": "rlumen", "port": 3}, "b": {"dev": "rtelia", "port": 2}, "params": {"delay": "5ms", "bandwidth": 40000}},
            "8": {"a": {"dev": "rlumen", "port": 4}, "b": {"dev": "sixp", "port": 1}, "params": {"delay": "45ms", "bandwidth": 100000}},
            "9": {"a": {"dev": "rtelia", "port": 3}, "b": {"dev": "sixp", "port": 2}, "params": {"delay": "42ms", "bandwidth": 100000}},
            "10": {"a": {"dev": "sixp", "port": 3}, "b": {"dev": "rcloud", "port": 1}, "params": {"delay": "1ms", "bandwidth": 100000}},
            "11": {"a": {"dev": "rcloud", "port": 2}, "b": {"dev": "sorigin", "port": 1}, "params": {"delay": "1ms", "bandwidth": 10000}},
        },
    }


def get_observatory_info() -> Dict[str, Any]:
    """Returns metadata and statistics for the Global Internet Observatory."""
    return {
        "ok": True,
        "name": "Global Internet Observatory & Architecture Engine",
        "description": "Comprehensive simulation engine of global internet routing, optical physics, DNS hierarchy, and packet lifecycles.",
        "root_servers": list(ROOT_SERVERS.values()),
        "root_servers_count": len(ROOT_SERVERS),
        "tlds": list(TLD_REGISTRY.values()),
        "tier1_providers": [as_info for as_info in AUTONOMOUS_SYSTEMS.values() if as_info.get("tier") == "Tier-1"],
        "all_autonomous_systems": list(AUTONOMOUS_SYSTEMS.values()),
        "ixps": list(IXPS.values()),
        "subsea_cables": list(SUBSEA_CABLES.values()),
        "anycast_pops": list(ANYCAST_POPS.values()),
        "physical_constants": {
            "speed_of_light_vacuum_km_s": SPEED_OF_LIGHT_VACUUM_KM_S,
            "refractive_index_fiber_n": FIBER_REFRACTIVE_INDEX_N,
            "speed_of_light_fiber_km_s": round(SPEED_OF_LIGHT_FIBER_KM_S, 2),
            "delay_per_km_ms": round(DELAY_PER_KM_MS, 6),
            "routing_factor_terrestrial": ROUTING_FACTOR_TERRESTRIAL,
            "routing_factor_subsea": ROUTING_FACTOR_SUBSEA,
        },
        "packet_journey_steps_count": 14,
    }


class InternetObservatoryEngine:
    """Class wrapper providing object-oriented access to all Internet Observatory methods."""

    def trace_dns(self, domain: str = "uztelecom.uz", qtype: str = "A") -> Dict[str, Any]:
        return trace_dns(domain, qtype)

    def calculate_bgp_path(self, source_as: int = 2852, dest_as: int = 15169, prefix: Optional[str] = None) -> Dict[str, Any]:
        return calculate_bgp_path(source_as, dest_as, prefix)

    def validate_rpki(self, asn: int, prefix: str, max_length: Optional[int] = None) -> Dict[str, Any]:
        return validate_rpki(asn, prefix, max_length)

    def calculate_subsea_latency(self, city_a: str, city_b: str) -> Dict[str, Any]:
        return calculate_subsea_latency(city_a, city_b)

    def simulate_anycast(self, client_location: str = "Tashkent", anycast_ip: str = "1.1.1.1") -> Dict[str, Any]:
        return simulate_anycast(client_location, anycast_ip)

    def trace_packet_journey(self, url: str = "https://www.google.com", client_geo: str = "Tashkent") -> Dict[str, Any]:
        return trace_packet_journey(url, client_geo)

    def generate_mini_internet_project(self) -> Dict[str, Any]:
        return generate_mini_internet_project()

    def get_info(self) -> Dict[str, Any]:
        return get_observatory_info()


# Global singleton instance
internet_observatory = InternetObservatoryEngine()
