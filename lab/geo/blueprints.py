"""Real-world authentic network blueprints:

1. Uzbekistan Backbone & Central Asia Gateway (UZTELECOM AS28513, UzIX, Sarkor, East Telecom, Kazakhtelecom, Rostelecom, DE-CIX Frankfurt)
2. Global Transcontinental Tier-1 Backbone & Subsea Cables (Lumen, Arelion, NTT, Cogent, TAT-14, FASTER, Anycast DNS)
3. City FTTH GPON & 5G Base Station (Metro Core -> BNG -> OLT -> 1:32 Passive Splitters -> ONTs & 5G gNodeB)
"""

from typing import Any, Dict, List

# ─────────────────────────────────────────────────────────────────────────────
# BLUEPRINT 1: UZBEKISTAN BACKBONE
# ─────────────────────────────────────────────────────────────────────────────
def get_uzbekistan_backbone_blueprint() -> Dict[str, Any]:
    return {
        "version": 1,
        "name": "uzbekistan_backbone",
        "notes": (
            "Uzbekistan National IP Backbone & Central Asia Gateway:\n"
            "- UZTELECOM (AS28513) National Core & International Gateway\n"
            "- Tashkent-IX (UzIX) Peering LAN connecting UZTELECOM, Sarkor Telecom (AS28910), and East Telecom (AS34770)\n"
            "- High-capacity international transit routes:\n"
            "  * Tashkent <-> Almaty (Kazakhtelecom AS9198): 12ms RTT, 10G terrestrial optical fiber\n"
            "  * Tashkent <-> Moscow (Rostelecom AS12389): 38ms RTT, 10G terrestrial optical fiber\n"
            "  * Tashkent <-> Frankfurt (DE-CIX AS6695): 46ms RTT, 10G trans-Eurasian optical fiber\n"
            "- Real BGP peering sessions, route reflection, and failover scenarios."
        ),
        "p4_programs": {},
        "controllers": {},
        "devices": {
            "uztcore": {
                "id": 1,
                "type": "router",
                "x": 340,
                "y": 240,
                "geo": {"city": "tashkent", "lat": 41.2995, "lon": 69.2401},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "uztcore-eth1": {"ip": "195.158.0.1/24"},
                        "uztcore-eth2": {"ip": "84.54.64.1/24"},
                        "uztcore-eth3": {"ip": "10.28.51.1/30"},
                    },
                    "bgp": {
                        "asn": 28513,
                        "router_id": "195.158.0.1",
                        "networks": ["84.54.64.0/24"],
                        "neighbors": [
                            {"ip": "195.158.0.2", "remote_as": 28910},
                            {"ip": "195.158.0.3", "remote_as": 34770},
                            {"ip": "10.28.51.2", "remote_as": 28513, "next_hop_self": True},
                        ],
                    },
                    "routes": [],
                },
            },
            "uzix": {
                "id": 2,
                "type": "switch",
                "x": 220,
                "y": 140,
                "geo": {"city": "tashkent", "lat": 41.3111, "lon": 69.2797},
                "config": {
                    "mode": "standalone",
                    "stp": False,
                },
            },
            "sarkor": {
                "id": 3,
                "type": "router",
                "x": 100,
                "y": 80,
                "geo": {"city": "tashkent", "lat": 41.3050, "lon": 69.2600},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "sarkor-eth1": {"ip": "195.158.0.2/24"},
                        "sarkor-eth2": {"ip": "213.230.64.1/24"},
                    },
                    "bgp": {
                        "asn": 28910,
                        "router_id": "195.158.0.2",
                        "networks": ["213.230.64.0/24"],
                        "neighbors": [
                            {"ip": "195.158.0.1", "remote_as": 28513},
                        ],
                    },
                    "routes": [],
                },
            },
            "eastel": {
                "id": 4,
                "type": "router",
                "x": 340,
                "y": 80,
                "geo": {"city": "tashkent", "lat": 41.3150, "lon": 69.2850},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "eastel-eth1": {"ip": "195.158.0.3/24"},
                        "eastel-eth2": {"ip": "217.29.112.1/24"},
                    },
                    "bgp": {
                        "asn": 34770,
                        "router_id": "195.158.0.3",
                        "networks": ["217.29.112.0/24"],
                        "neighbors": [
                            {"ip": "195.158.0.1", "remote_as": 28513},
                        ],
                    },
                    "routes": [],
                },
            },
            "uztedge": {
                "id": 5,
                "type": "router",
                "x": 500,
                "y": 240,
                "geo": {"city": "tashkent", "lat": 41.3200, "lon": 69.2900},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "uztedge-eth1": {"ip": "10.28.51.2/30"},
                        "uztedge-eth2": {"ip": "82.200.0.1/30"},
                        "uztedge-eth3": {"ip": "87.226.128.1/30"},
                        "uztedge-eth4": {"ip": "80.81.192.1/30"},
                    },
                    "bgp": {
                        "asn": 28513,
                        "router_id": "10.28.51.2",
                        "networks": ["84.54.64.0/24"],
                        "neighbors": [
                            {"ip": "10.28.51.1", "remote_as": 28513, "next_hop_self": True},
                            {"ip": "82.200.0.2", "remote_as": 9198},
                            {"ip": "87.226.128.2", "remote_as": 12389},
                            {"ip": "80.81.192.2", "remote_as": 6695},
                        ],
                    },
                    "routes": [],
                },
            },
            "kaztel": {
                "id": 6,
                "type": "router",
                "x": 680,
                "y": 120,
                "geo": {"city": "almaty", "lat": 43.2220, "lon": 76.8512},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "kaztel-eth1": {"ip": "82.200.0.2/30"},
                        "kaztel-eth2": {"ip": "82.200.10.1/24"},
                    },
                    "bgp": {
                        "asn": 9198,
                        "router_id": "82.200.0.2",
                        "networks": ["82.200.10.0/24"],
                        "neighbors": [
                            {"ip": "82.200.0.1", "remote_as": 28513},
                        ],
                    },
                    "routes": [],
                },
            },
            "rostel": {
                "id": 7,
                "type": "router",
                "x": 700,
                "y": 240,
                "geo": {"city": "moscow", "lat": 55.7558, "lon": 37.6173},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "rostel-eth1": {"ip": "87.226.128.2/30"},
                        "rostel-eth2": {"ip": "87.226.10.1/24"},
                    },
                    "bgp": {
                        "asn": 12389,
                        "router_id": "87.226.128.2",
                        "networks": ["87.226.10.0/24"],
                        "neighbors": [
                            {"ip": "87.226.128.1", "remote_as": 28513},
                        ],
                    },
                    "routes": [],
                },
            },
            "decix": {
                "id": 8,
                "type": "router",
                "x": 700,
                "y": 360,
                "geo": {"city": "frankfurt", "lat": 50.1109, "lon": 8.6821},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "decix-eth1": {"ip": "80.81.192.2/30"},
                        "decix-eth2": {"ip": "93.184.216.1/24"},
                    },
                    "bgp": {
                        "asn": 6695,
                        "router_id": "80.81.192.2",
                        "networks": ["93.184.216.0/24"],
                        "neighbors": [
                            {"ip": "80.81.192.1", "remote_as": 28513},
                        ],
                    },
                    "routes": [],
                },
            },
            "clitas": {
                "id": 9,
                "type": "host",
                "x": 200,
                "y": 340,
                "geo": {"city": "tashkent", "lat": 41.2800, "lon": 69.2100},
                "config": {
                    "interfaces": {
                        "clitas-eth1": {"ip": "84.54.64.10/24"},
                    },
                    "gateway": "84.54.64.1",
                    "routes": [],
                },
            },
            "srveur": {
                "id": 10,
                "type": "server",
                "x": 840,
                "y": 360,
                "geo": {"city": "frankfurt", "lat": 50.1150, "lon": 8.6900},
                "config": {
                    "interfaces": {
                        "srveur-eth1": {"ip": "93.184.216.10/24"},
                    },
                    "gateway": "93.184.216.1",
                    "routes": [],
                },
            },
        },
        "links": {
            "l_uzix_uzt": {
                "a": {"dev": "uzix", "port": 1},
                "b": {"dev": "uztcore", "port": 1},
                "params": {"bw": 10000, "delay": "0.2ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_uzix_sar": {
                "a": {"dev": "uzix", "port": 2},
                "b": {"dev": "sarkor", "port": 1},
                "params": {"bw": 10000, "delay": "0.2ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_uzix_eas": {
                "a": {"dev": "uzix", "port": 3},
                "b": {"dev": "eastel", "port": 1},
                "params": {"bw": 10000, "delay": "0.2ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_uzt_cli": {
                "a": {"dev": "uztcore", "port": 2},
                "b": {"dev": "clitas", "port": 1},
                "params": {"bw": 1000, "delay": "0.5ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire"},
                "up": True,
            },
            "l_uzt_edge": {
                "a": {"dev": "uztcore", "port": 3},
                "b": {"dev": "uztedge", "port": 1},
                "params": {"bw": 10000, "delay": "0.5ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_edge_kaz": {
                "a": {"dev": "uztedge", "port": 2},
                "b": {"dev": "kaztel", "port": 1},
                "params": {"bw": 10000, "delay": "6ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_edge_ros": {
                "a": {"dev": "uztedge", "port": 3},
                "b": {"dev": "rostel", "port": 1},
                "params": {"bw": 10000, "delay": "19ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_edge_dec": {
                "a": {"dev": "uztedge", "port": 4},
                "b": {"dev": "decix", "port": 1},
                "params": {"bw": 10000, "delay": "23ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_dec_srv": {
                "a": {"dev": "decix", "port": 2},
                "b": {"dev": "srveur", "port": 1},
                "params": {"bw": 10000, "delay": "0.5ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
        },
        "scenarios": {
            "frankfurt_fiber_cut": {
                "duration": 40,
                "notes": "Direct Tashkent-Frankfurt optical link (l_edge_dec) is cut at t=10s, BGP reroutes via Moscow/Rostelecom, restored at t=25s.",
                "apps": [
                    {
                        "id": "ping_frankfurt",
                        "type": "ping",
                        "src": "clitas",
                        "dst": "srveur",
                        "interval": 0.5,
                        "start": 1,
                        "stop": 39,
                        "label": "ping Tashkent -> Frankfurt (46ms RTT baseline)",
                    }
                ],
                "events": [
                    {"t": 10, "action": "link_down", "link": "l_edge_dec"},
                    {"t": 25, "action": "link_up", "link": "l_edge_dec"},
                ],
            }
        },
    }


# ─────────────────────────────────────────────────────────────────────────────
# BLUEPRINT 2: GLOBAL TRANSCONTINENTAL BACKBONE & SUBSEA CABLES
# ─────────────────────────────────────────────────────────────────────────────
def get_global_transcontinental_blueprint() -> Dict[str, Any]:
    return {
        "version": 1,
        "name": "global_transcontinental",
        "notes": (
            "Global Transcontinental Internet Backbone & Subsea Optical Cables:\n"
            "- Tier-1 Transit Providers: Lumen/Level3 (AS3356), Telia/Arelion (AS1299), NTT (AS2914), Cogent (AS174)\n"
            "- Subsea Optical Cable Systems:\n"
            "  * Transatlantic TAT-14 / Dunant (London <-> Ashburn/NY): 65ms RTT (32.5ms delay), 10G subsea fiber\n"
            "  * Transpacific FASTER / Pacific Light (Tokyo <-> Seattle/LA): 110ms RTT (55ms delay), 10G subsea fiber\n"
            "  * Eurasian Subsea Cable (Singapore <-> Europe): 135ms RTT (67.5ms delay)\n"
            "- Global Internet Exchange Points: DE-CIX Frankfurt, Equinix Ashburn, JPIX Tokyo, SGIX Singapore\n"
            "- Multi-site BGP Anycast DNS nodes announcing 1.1.1.1 and 8.8.8.8."
        ),
        "p4_programs": {},
        "controllers": {},
        "devices": {
            "lumen": {
                "id": 1,
                "type": "router",
                "x": 300,
                "y": 200,
                "geo": {"city": "ashburn", "lat": 39.0438, "lon": -77.4874},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "lumen-eth1": {"ip": "198.51.100.1/24"},
                        "lumen-eth2": {"ip": "10.0.12.1/30"},  # to arelion (TAT-14 subsea)
                        "lumen-eth3": {"ip": "10.0.13.1/30"},  # to ntt (FASTER transpacific subsea)
                        "lumen-eth4": {"ip": "10.0.14.1/30"},  # to cogent
                    },
                    "bgp": {
                        "asn": 3356,
                        "router_id": "198.51.100.1",
                        "networks": ["198.51.100.0/24"],
                        "neighbors": [
                            {"ip": "10.0.12.2", "remote_as": 1299},
                            {"ip": "10.0.13.2", "remote_as": 2914},
                            {"ip": "10.0.14.2", "remote_as": 174},
                        ],
                    },
                    "routes": [],
                },
            },
            "arelion": {
                "id": 2,
                "type": "router",
                "x": 520,
                "y": 140,
                "geo": {"city": "frankfurt", "lat": 50.1109, "lon": 8.6821},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "arelion-eth1": {"ip": "198.18.0.1/24"},
                        "arelion-eth2": {"ip": "10.0.12.2/30"},  # to lumen (TAT-14)
                        "arelion-eth3": {"ip": "10.0.24.1/30"},  # to cogent
                        "arelion-eth4": {"ip": "10.0.28.1/30"},  # to singix (Eurasian cable)
                    },
                    "bgp": {
                        "asn": 1299,
                        "router_id": "198.18.0.1",
                        "networks": ["198.18.0.0/24"],
                        "neighbors": [
                            {"ip": "10.0.12.1", "remote_as": 3356},
                            {"ip": "10.0.24.2", "remote_as": 174},
                            {"ip": "10.0.28.2", "remote_as": 24432},
                        ],
                    },
                    "routes": [],
                },
            },
            "ntt": {
                "id": 3,
                "type": "router",
                "x": 760,
                "y": 200,
                "geo": {"city": "tokyo", "lat": 35.6762, "lon": 139.6503},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "ntt-eth1": {"ip": "203.0.113.1/24"},
                        "ntt-eth2": {"ip": "10.0.13.2/30"},  # to lumen (FASTER)
                        "ntt-eth3": {"ip": "10.0.34.1/30"},  # to cogent
                        "ntt-eth4": {"ip": "10.0.38.1/30"},  # to singix (APG subsea)
                    },
                    "bgp": {
                        "asn": 2914,
                        "router_id": "203.0.113.1",
                        "networks": ["203.0.113.0/24"],
                        "neighbors": [
                            {"ip": "10.0.13.1", "remote_as": 3356},
                            {"ip": "10.0.34.2", "remote_as": 174},
                            {"ip": "10.0.38.2", "remote_as": 24432},
                        ],
                    },
                    "routes": [],
                },
            },
            "cogent": {
                "id": 4,
                "type": "router",
                "x": 520,
                "y": 300,
                "geo": {"city": "new_york", "lat": 40.7128, "lon": -74.0060},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "cogent-eth1": {"ip": "10.0.14.2/30"},  # to lumen
                        "cogent-eth2": {"ip": "10.0.24.2/30"},  # to arelion
                        "cogent-eth3": {"ip": "10.0.34.2/30"},  # to ntt
                    },
                    "bgp": {
                        "asn": 174,
                        "router_id": "10.0.14.2",
                        "neighbors": [
                            {"ip": "10.0.14.1", "remote_as": 3356},
                            {"ip": "10.0.24.1", "remote_as": 1299},
                            {"ip": "10.0.34.1", "remote_as": 2914},
                        ],
                    },
                    "routes": [],
                },
            },
            "singix": {
                "id": 5,
                "type": "router",
                "x": 680,
                "y": 340,
                "geo": {"city": "singapore", "lat": 1.3521, "lon": 103.8198},
                "config": {
                    "daemons": ["bgpd"],
                    "interfaces": {
                        "singix-eth1": {"ip": "10.0.28.2/30"},  # to arelion (Eurasian cable)
                        "singix-eth2": {"ip": "10.0.38.2/30"},  # to ntt (APG subsea)
                        "singix-eth3": {"ip": "1.1.1.254/24"},  # Anycast DNS node LAN
                    },
                    "bgp": {
                        "asn": 24432,
                        "router_id": "10.0.28.2",
                        "networks": ["1.1.1.0/24"],
                        "neighbors": [
                            {"ip": "10.0.28.1", "remote_as": 1299},
                            {"ip": "10.0.38.1", "remote_as": 2914},
                        ],
                    },
                    "routes": [],
                },
            },
            "cliusa": {
                "id": 6,
                "type": "host",
                "x": 140,
                "y": 200,
                "geo": {"city": "ashburn", "lat": 39.0438, "lon": -77.4874},
                "config": {
                    "interfaces": {
                        "cliusa-eth1": {"ip": "198.51.100.10/24"},
                    },
                    "gateway": "198.51.100.1",
                    "routes": [],
                },
            },
            "clieur": {
                "id": 7,
                "type": "host",
                "x": 520,
                "y": 30,
                "geo": {"city": "frankfurt", "lat": 50.1109, "lon": 8.6821},
                "config": {
                    "interfaces": {
                        "clieur-eth1": {"ip": "198.18.0.10/24"},
                    },
                    "gateway": "198.18.0.1",
                    "routes": [],
                },
            },
            "cliasia": {
                "id": 8,
                "type": "host",
                "x": 900,
                "y": 200,
                "geo": {"city": "tokyo", "lat": 35.6762, "lon": 139.6503},
                "config": {
                    "interfaces": {
                        "cliasia-eth1": {"ip": "203.0.113.10/24"},
                    },
                    "gateway": "203.0.113.1",
                    "routes": [],
                },
            },
            "dnssrv": {
                "id": 9,
                "type": "server",
                "x": 820,
                "y": 340,
                "geo": {"city": "singapore", "lat": 1.3521, "lon": 103.8198},
                "config": {
                    "interfaces": {
                        "dnssrv-eth1": {"ip": "1.1.1.1/24"},
                    },
                    "gateway": "1.1.1.254",
                    "routes": [],
                },
            },
        },
        "links": {
            "l_cliusa": {
                "a": {"dev": "cliusa", "port": 1},
                "b": {"dev": "lumen", "port": 1},
                "params": {"bw": 10000, "delay": "1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_clieur": {
                "a": {"dev": "clieur", "port": 1},
                "b": {"dev": "arelion", "port": 1},
                "params": {"bw": 10000, "delay": "1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_cliasia": {
                "a": {"dev": "cliasia", "port": 1},
                "b": {"dev": "ntt", "port": 1},
                "params": {"bw": 10000, "delay": "1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            # Subsea cable TAT-14 / Dunant (Transatlantic)
            "l_tat14": {
                "a": {"dev": "lumen", "port": 2},
                "b": {"dev": "arelion", "port": 2},
                "params": {"bw": 10000, "delay": "32.5ms", "jitter": "0ms", "loss": 0, "queue": 2000, "medium": "wire", "cable_type": "subsea", "label": "TAT-14 / Dunant Subsea Cable (65ms RTT)"},
                "up": True,
            },
            # Subsea cable FASTER / Pacific Light (Transpacific)
            "l_faster": {
                "a": {"dev": "lumen", "port": 3},
                "b": {"dev": "ntt", "port": 2},
                "params": {"bw": 10000, "delay": "55ms", "jitter": "0ms", "loss": 0, "queue": 2000, "medium": "wire", "cable_type": "subsea", "label": "FASTER Subsea Cable (110ms RTT)"},
                "up": True,
            },
            # Transit links with Cogent
            "l_cog_lum": {
                "a": {"dev": "lumen", "port": 4},
                "b": {"dev": "cogent", "port": 1},
                "params": {"bw": 10000, "delay": "4ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_cog_are": {
                "a": {"dev": "arelion", "port": 3},
                "b": {"dev": "cogent", "port": 2},
                "params": {"bw": 10000, "delay": "4ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_cog_ntt": {
                "a": {"dev": "ntt", "port": 3},
                "b": {"dev": "cogent", "port": 3},
                "params": {"bw": 10000, "delay": "6ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            # Eurasian terrestrial/subsea routes
            "l_are_sin": {
                "a": {"dev": "arelion", "port": 4},
                "b": {"dev": "singix", "port": 1},
                "params": {"bw": 10000, "delay": "67.5ms", "jitter": "0ms", "loss": 0, "queue": 1500, "medium": "wire", "cable_type": "subsea", "label": "SEA-ME-WE Eurasian Cable (135ms RTT)"},
                "up": True,
            },
            "l_ntt_sin": {
                "a": {"dev": "ntt", "port": 4},
                "b": {"dev": "singix", "port": 2},
                "params": {"bw": 10000, "delay": "32.5ms", "jitter": "0ms", "loss": 0, "queue": 1500, "medium": "wire", "cable_type": "subsea", "label": "APG Asia Subsea Cable (65ms RTT)"},
                "up": True,
            },
            "l_sin_dns": {
                "a": {"dev": "singix", "port": 3},
                "b": {"dev": "dnssrv", "port": 1},
                "params": {"bw": 10000, "delay": "0.5ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
        },
        "scenarios": {
            "transatlantic_cable_cut": {
                "duration": 40,
                "notes": "TAT-14 subsea fiber (l_tat14) is cut at t=10s. Traffic fails over across Transpacific & Eurasian routes, restored at t=25s.",
                "apps": [
                    {
                        "id": "transatlantic_ping",
                        "type": "ping",
                        "src": "cliusa",
                        "dst": "clieur",
                        "interval": 0.5,
                        "start": 1,
                        "stop": 39,
                        "label": "ping US <-> Europe",
                    }
                ],
                "events": [
                    {"t": 10, "action": "link_down", "link": "l_tat14"},
                    {"t": 25, "action": "link_up", "link": "l_tat14"},
                ],
            }
        },
    }


# ─────────────────────────────────────────────────────────────────────────────
# BLUEPRINT 3: CITY FTTH GPON & 5G BASE STATION
# ─────────────────────────────────────────────────────────────────────────────
def get_city_ftth_gpon_blueprint() -> Dict[str, Any]:
    return {
        "version": 1,
        "name": "city_ftth_gpon",
        "notes": (
            "City FTTH GPON (Gigabit Passive Optical Network) & 5G Mobile Backhaul Architecture:\n"
            "- City Metro Core Router (metrocr) with 10G uplink\n"
            "- Broadband Network Gateway (bng01): Subscriber policy, IP pools, IPTV multicasting, and AAA\n"
            "- 4K IPTV / VoD Headend Content Server (iptv01)\n"
            "- Optical Line Terminal (olt01): GPON/XGS-PON central office optical shelf\n"
            "- 1:32 Passive Optical Splitter (split1): Optical Distribution Network (ODN) feeder/drop\n"
            "- Residential ONTs (ont01, ont02) connecting subscriber PCs and laptops via Gigabit LAN\n"
            "- 5G gNodeB base station (gnodeb) and 5G UPF (upf01) User Plane Function edge core."
        ),
        "p4_programs": {},
        "controllers": {},
        "devices": {
            "metrocr": {
                "id": 1,
                "type": "router",
                "x": 80,
                "y": 200,
                "geo": {"city": "tashkent", "lat": 41.3111, "lon": 69.2797},
                "config": {
                    "interfaces": {
                        "metrocr-eth1": {"ip": "10.100.0.1/30"},
                        "metrocr-eth2": {"ip": "10.10.0.1/30"},
                    },
                    "routes": [
                        {"prefix": "10.20.0.0/24", "via": "10.10.0.2"},
                        {"prefix": "10.50.0.0/24", "via": "10.10.0.2"},
                    ],
                },
            },
            "bng01": {
                "id": 2,
                "type": "router",
                "x": 220,
                "y": 200,
                "geo": {"city": "tashkent", "lat": 41.3100, "lon": 69.2800},
                "config": {
                    "interfaces": {
                        "bng01-eth1": {"ip": "10.10.0.2/30"},
                        "bng01-eth2": {"ip": "10.20.0.1/24"},
                        "bng01-eth3": {"ip": "10.50.0.1/24"},
                    },
                    "gateway": "10.10.0.1",
                    "routes": [],
                },
            },
            "iptv01": {
                "id": 3,
                "type": "server",
                "x": 220,
                "y": 60,
                "geo": {"city": "tashkent", "lat": 41.3120, "lon": 69.2820},
                "config": {
                    "interfaces": {
                        "iptv01-eth1": {"ip": "10.50.0.10/24"},
                    },
                    "gateway": "10.50.0.1",
                    "routes": [],
                },
            },
            "olt01": {
                "id": 4,
                "type": "switch",
                "x": 380,
                "y": 200,
                "geo": {"city": "tashkent", "lat": 41.3090, "lon": 69.2850},
                "config": {
                    "mode": "standalone",
                    "stp": False,
                },
            },
            "split1": {
                "id": 5,
                "type": "switch",
                "x": 520,
                "y": 200,
                "geo": {"city": "tashkent", "lat": 41.3050, "lon": 69.2900},
                "config": {
                    "mode": "standalone",
                    "stp": False,
                },
            },
            "ont01": {
                "id": 6,
                "type": "switch",
                "x": 680,
                "y": 120,
                "geo": {"city": "tashkent", "lat": 41.3020, "lon": 69.2920},
                "config": {
                    "mode": "standalone",
                    "stp": False,
                },
            },
            "ont02": {
                "id": 7,
                "type": "switch",
                "x": 680,
                "y": 240,
                "geo": {"city": "tashkent", "lat": 41.3010, "lon": 69.2930},
                "config": {
                    "mode": "standalone",
                    "stp": False,
                },
            },
            "subpc1": {
                "id": 8,
                "type": "host",
                "x": 820,
                "y": 120,
                "geo": {"city": "tashkent", "lat": 41.3015, "lon": 69.2925},
                "config": {
                    "interfaces": {
                        "subpc1-eth1": {"ip": "10.20.0.11/24"},
                    },
                    "gateway": "10.20.0.1",
                    "routes": [],
                },
            },
            "sublap": {
                "id": 9,
                "type": "laptop",
                "x": 820,
                "y": 240,
                "geo": {"city": "tashkent", "lat": 41.3005, "lon": 69.2935},
                "config": {
                    "interfaces": {
                        "sublap-eth1": {"ip": "10.20.0.12/24"},
                    },
                    "gateway": "10.20.0.1",
                    "routes": [],
                },
            },
            "gnodeb": {
                "id": 10,
                "type": "wifiap",
                "x": 520,
                "y": 360,
                "geo": {"city": "tashkent", "lat": 41.3040, "lon": 69.2880},
                "config": {
                    "channel": 36,
                    "txpower": 20,
                },
            },
            "upf01": {
                "id": 11,
                "type": "server",
                "x": 380,
                "y": 360,
                "geo": {"city": "tashkent", "lat": 41.3080, "lon": 69.2840},
                "config": {
                    "interfaces": {
                        "upf01-eth1": {"ip": "10.20.0.50/24"},
                    },
                    "gateway": "10.20.0.1",
                    "routes": [],
                },
            },
            "phone1": {
                "id": 12,
                "type": "smartphone",
                "x": 680,
                "y": 360,
                "geo": {"city": "tashkent", "lat": 41.3035, "lon": 69.2875},
                "config": {
                    "interfaces": {
                        "phone1-eth1": {"ip": "10.20.0.51/24"},
                    },
                    "gateway": "10.20.0.1",
                    "routes": [],
                },
            },
        },
        "links": {
            "l_metro_bng": {
                "a": {"dev": "metrocr", "port": 2},
                "b": {"dev": "bng01", "port": 1},
                "params": {"bw": 10000, "delay": "0.2ms", "jitter": "0ms", "loss": 0, "queue": 2000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_bng_iptv": {
                "a": {"dev": "bng01", "port": 3},
                "b": {"dev": "iptv01", "port": 1},
                "params": {"bw": 10000, "delay": "0.1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_bng_olt": {
                "a": {"dev": "bng01", "port": 2},
                "b": {"dev": "olt01", "port": 1},
                "params": {"bw": 10000, "delay": "0.1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_olt_split": {
                "a": {"dev": "olt01", "port": 2},
                "b": {"dev": "split1", "port": 1},
                "params": {"bw": 2500, "delay": "0.05ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber", "label": "GPON Feeder (2.5G/1.25G Single-Mode Fiber)"},
                "up": True,
            },
            "l_split_ont1": {
                "a": {"dev": "split1", "port": 2},
                "b": {"dev": "ont01", "port": 1},
                "params": {"bw": 1000, "delay": "0.01ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber", "label": "Optical Drop Cable"},
                "up": True,
            },
            "l_split_ont2": {
                "a": {"dev": "split1", "port": 3},
                "b": {"dev": "ont02", "port": 1},
                "params": {"bw": 1000, "delay": "0.01ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber", "label": "Optical Drop Cable"},
                "up": True,
            },
            "l_ont1_pc": {
                "a": {"dev": "ont01", "port": 2},
                "b": {"dev": "subpc1", "port": 1},
                "params": {"bw": 1000, "delay": "0.1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire"},
                "up": True,
            },
            "l_ont2_lap": {
                "a": {"dev": "ont02", "port": 2},
                "b": {"dev": "sublap", "port": 1},
                "params": {"bw": 1000, "delay": "0.1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire"},
                "up": True,
            },
            "l_olt_gnodeb": {
                "a": {"dev": "olt01", "port": 3},
                "b": {"dev": "gnodeb", "port": 1},
                "params": {"bw": 10000, "delay": "0.05ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber", "label": "5G Fronthaul/Backhaul"},
                "up": True,
            },
            "l_gnodeb_upf": {
                "a": {"dev": "gnodeb", "port": 2},
                "b": {"dev": "upf01", "port": 1},
                "params": {"bw": 10000, "delay": "0.1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wire", "cable_type": "fiber"},
                "up": True,
            },
            "l_gnodeb_sp": {
                "a": {"dev": "gnodeb", "port": 3},
                "b": {"dev": "phone1", "port": 1},
                "params": {"bw": 500, "delay": "1ms", "jitter": "0ms", "loss": 0, "queue": 1000, "medium": "wifi"},
                "up": True,
            },
        },
        "scenarios": {
            "gpon_iptv_stream": {
                "duration": 30,
                "notes": "4K IPTV video multicasting from iptv01 to subscriber PC and laptop over GPON network.",
                "apps": [
                    {
                        "id": "video_stream",
                        "type": "udp",
                        "src": "iptv01",
                        "dst": "subpc1",
                        "rate": "25Mbps",
                        "size": 1316,
                        "start": 1,
                        "stop": 29,
                        "label": "4K IPTV Stream (25 Mbps)",
                    }
                ],
                "events": [],
            }
        },
    }


BLUEPRINTS: Dict[str, Dict[str, Any]] = {
    "uzbekistan_backbone": get_uzbekistan_backbone_blueprint(),
    "global_transcontinental": get_global_transcontinental_blueprint(),
    "city_ftth_gpon": get_city_ftth_gpon_blueprint(),
}


def list_blueprints() -> List[Dict[str, Any]]:
    """Returns metadata summary of available network blueprints."""
    out = []
    for key, bp in BLUEPRINTS.items():
        devs = bp.get("devices") or {}
        links = bp.get("links") or {}
        asns = set()
        for d in devs.values():
            bgp_cfg = (d.get("config") or {}).get("bgp") or {}
            if bgp_cfg.get("asn"):
                asns.add(bgp_cfg["asn"])
        out.append({
            "id": key,
            "name": bp.get("name"),
            "notes": bp.get("notes"),
            "devices_count": len(devs),
            "links_count": len(links),
            "asns": sorted(list(asns)),
        })
    return out


def get_blueprint(name: str) -> Dict[str, Any]:
    """Retrieves a blueprint by name."""
    import copy
    if name not in BLUEPRINTS:
        raise ValueError(f"Blueprint '{name}' not found. Available: {list(BLUEPRINTS.keys())}")
    return copy.deepcopy(BLUEPRINTS[name])
