"""Multi-homed BGP Anycast routing and failover simulation engine."""

from typing import Any, Dict, Optional, Tuple, Union
from lab.geo.coordinates import get_city, normalize_city_key
from lab.geo.physics import calculate_fiber_distance_and_delay

DEFAULT_ANYCAST_SERVICES: Dict[str, Dict[str, Any]] = {
    "1.1.1.1": {
        "service": "1.1.1.1",
        "name": "Cloudflare Anycast DNS / APNIC",
        "protocol": "DNS (UDP/TCP port 53 / DoH 443)",
        "anycast_prefix": "1.1.1.0/24",
        "nodes": {
            "tashkent": {
                "id": "tashkent",
                "city": "tashkent",
                "city_name": "Tashkent",
                "country": "Uzbekistan",
                "asn": 28513,
                "operator": "UZTELECOM / Cloudflare Edge POP",
                "active": True,
                "capacity_gbps": 100,
                "base_latency_ms": 1.2,
            },
            "frankfurt": {
                "id": "frankfurt",
                "city": "frankfurt",
                "city_name": "Frankfurt",
                "country": "Germany",
                "asn": 6695,
                "operator": "DE-CIX / Cloudflare FRA POP",
                "active": True,
                "capacity_gbps": 800,
                "base_latency_ms": 2.1,
            },
            "singapore": {
                "id": "singapore",
                "city": "singapore",
                "city_name": "Singapore",
                "country": "Singapore",
                "asn": 24432,
                "operator": "SGIX / Cloudflare SIN POP",
                "active": True,
                "capacity_gbps": 600,
                "base_latency_ms": 1.8,
            },
            "ashburn": {
                "id": "ashburn",
                "city": "ashburn",
                "city_name": "Ashburn / New York",
                "country": "United States",
                "asn": 13335,
                "operator": "Equinix Ashburn / Cloudflare IAD POP",
                "active": True,
                "capacity_gbps": 1200,
                "base_latency_ms": 1.5,
            },
        },
    },
    "8.8.8.8": {
        "service": "8.8.8.8",
        "name": "Google Public DNS Anycast",
        "protocol": "DNS (UDP/TCP port 53 / DoT 853)",
        "anycast_prefix": "8.8.8.0/24",
        "nodes": {
            "tashkent": {
                "id": "tashkent",
                "city": "tashkent",
                "city_name": "Tashkent",
                "country": "Uzbekistan",
                "asn": 28513,
                "operator": "Google Global Cache (GGC) Tashkent",
                "active": True,
                "capacity_gbps": 100,
                "base_latency_ms": 1.4,
            },
            "frankfurt": {
                "id": "frankfurt",
                "city": "frankfurt",
                "city_name": "Frankfurt",
                "country": "Germany",
                "asn": 15169,
                "operator": "Google Edge Frankfurt",
                "active": True,
                "capacity_gbps": 1000,
                "base_latency_ms": 1.9,
            },
            "singapore": {
                "id": "singapore",
                "city": "singapore",
                "city_name": "Singapore",
                "country": "Singapore",
                "asn": 15169,
                "operator": "Google Edge Singapore",
                "active": True,
                "capacity_gbps": 800,
                "base_latency_ms": 1.6,
            },
            "ashburn": {
                "id": "ashburn",
                "city": "ashburn",
                "city_name": "Ashburn / Washington DC",
                "country": "United States",
                "asn": 15169,
                "operator": "Google Edge Ashburn",
                "active": True,
                "capacity_gbps": 1500,
                "base_latency_ms": 1.3,
            },
        },
    },
}

STANDARD_CLIENT_LOCATIONS = [
    {"id": "client_tashkent", "city": "tashkent", "label": "Client Tashkent (Uzbekistan)"},
    {"id": "client_samarkand", "city": "samarkand", "label": "Client Samarkand (Uzbekistan)"},
    {"id": "client_almaty", "city": "almaty", "label": "Client Almaty (Kazakhstan)"},
    {"id": "client_london", "city": "london", "label": "Client London (UK)"},
    {"id": "client_paris", "city": "paris", "label": "Client Paris (France)"},
    {"id": "client_newyork", "city": "new_york", "label": "Client New York (US)"},
    {"id": "client_chicago", "city": "chicago", "label": "Client Chicago (US)"},
    {"id": "client_tokyo", "city": "tokyo", "label": "Client Tokyo (Japan)"},
    {"id": "client_hongkong", "city": "hong_kong", "label": "Client Hong Kong"},
    {"id": "client_dubai", "city": "dubai", "label": "Client Dubai (UAE)"},
    {"id": "client_sydney", "city": "sydney", "label": "Client Sydney (Australia)"},
]


class AnycastEngine:
    """Simulates BGP Anycast edge route selection, latency metric evaluation,

    and link/node failover.
    """

    def __init__(self, services: Optional[Dict[str, Dict[str, Any]]] = None):
        import copy
        self.services = copy.deepcopy(services or DEFAULT_ANYCAST_SERVICES)

    def get_service(self, service_ip: str) -> Dict[str, Any]:
        if service_ip not in self.services:
            raise ValueError(f"Unknown Anycast service IP: {service_ip}. Available: {list(self.services.keys())}")
        return self.services[service_ip]

    def set_node_active(self, service_ip: str, node_id: str, active: bool) -> Dict[str, Any]:
        """Enables or disables an Anycast POP node."""
        srv = self.get_service(service_ip)
        nodes = srv.get("nodes") or {}
        if node_id not in nodes:
            raise ValueError(f"Node '{node_id}' not found in service {service_ip}")
        nodes[node_id]["active"] = bool(active)
        return {
            "service": service_ip,
            "node_id": node_id,
            "active": nodes[node_id]["active"],
            "operator": nodes[node_id]["operator"],
        }

    def resolve(
        self,
        client_city_or_coords: Union[str, Dict[str, Any], Tuple[float, float]],
        service_ip: str = "1.1.1.1",
    ) -> Dict[str, Any]:
        """Finds the topologically nearest active Anycast POP for the given client."""
        srv = self.get_service(service_ip)
        nodes = srv.get("nodes") or {}

        candidates = []
        for nid, n in nodes.items():
            if not n.get("active", True):
                candidates.append({
                    "node_id": nid,
                    "city": n["city_name"],
                    "country": n["country"],
                    "asn": n["asn"],
                    "active": False,
                    "rtt_ms": None,
                    "selected": False,
                    "reason": "Node administratively down or withdrawn",
                })
                continue

            try:
                # If client and node are in the exact same city, use base LAN latency
                client_slug = normalize_city_key(str(client_city_or_coords)) if isinstance(client_city_or_coords, str) else None
                node_slug = normalize_city_key(n["city"])

                if client_slug and client_slug == node_slug:
                    rtt = n.get("base_latency_ms", 1.2)
                    dist_km = 8.0
                else:
                    calc = calculate_fiber_distance_and_delay(client_city_or_coords, n["city"])
                    rtt = calc["rtt_ms"] + n.get("base_latency_ms", 1.0)
                    dist_km = calc["distance_km"]

                candidates.append({
                    "node_id": nid,
                    "city": n["city_name"],
                    "country": n["country"],
                    "asn": n["asn"],
                    "active": True,
                    "distance_km": round(dist_km, 1),
                    "rtt_ms": round(rtt, 2),
                    "operator": n["operator"],
                    "selected": False,
                })
            except Exception as e:
                candidates.append({
                    "node_id": nid,
                    "city": n["city_name"],
                    "active": True,
                    "rtt_ms": 999.0,
                    "selected": False,
                    "error": str(e),
                })

        # Pick best active candidate with lowest RTT
        valid_candidates = [c for c in candidates if c["active"] and "error" not in c and c.get("rtt_ms") is not None]
        if not valid_candidates:
            active_errors = [c["error"] for c in candidates if c["active"] and "error" in c]
            if active_errors:
                raise ValueError(active_errors[0])
            return {
                "service": service_ip,
                "client": str(client_city_or_coords),
                "selected_node": None,
                "status": "ALL_NODES_DOWN",
                "candidates": candidates,
            }

        valid_candidates.sort(key=lambda c: c["rtt_ms"])
        best = valid_candidates[0]
        best["selected"] = True

        client_name = client_city_or_coords
        if isinstance(client_city_or_coords, str):
            c_info = get_city(client_city_or_coords)
            if c_info:
                client_name = f"{c_info['name']}, {c_info['country']}"

        return {
            "ok": True,
            "service": service_ip,
            "service_name": srv["name"],
            "client": client_name,
            "selected_node": best["node_id"],
            "selected_city": best["city"],
            "selected_asn": best["asn"],
            "operator": best.get("operator"),
            "rtt_ms": best["rtt_ms"],
            "one_way_delay_ms": round(best["rtt_ms"] / 2.0, 2),
            "candidates": candidates,
        }

    def simulate_failover(
        self,
        service_ip: str = "1.1.1.1",
        failed_node: str = "tashkent",
        client_city: str = "tashkent",
    ) -> Dict[str, Any]:
        """Simulates failover when an Anycast node goes down or a primary fiber cable is cut."""
        srv = self.get_service(service_ip)
        nodes = srv["nodes"]
        if failed_node not in nodes:
            raise ValueError(f"Unknown node '{failed_node}'")

        orig_state = nodes[failed_node].get("active", True)
        try:
            # 1. State before failure
            nodes[failed_node]["active"] = True
            before = self.resolve(client_city, service_ip)

            # 2. Simulate failure
            nodes[failed_node]["active"] = False
            after = self.resolve(client_city, service_ip)
        finally:
            nodes[failed_node]["active"] = orig_state

        prev_node = before.get("selected_node")
        new_node = after.get("selected_node")
        prev_rtt = before.get("rtt_ms", 0.0)
        new_rtt = after.get("rtt_ms", 0.0)
        delta_rtt = round(new_rtt - prev_rtt, 2)

        return {
            "ok": True,
            "service": service_ip,
            "client": client_city,
            "failed_node": failed_node,
            "previous_edge": {
                "node_id": prev_node,
                "city": before.get("selected_city"),
                "rtt_ms": prev_rtt,
            },
            "failover_edge": {
                "node_id": new_node,
                "city": after.get("selected_city"),
                "rtt_ms": new_rtt,
            },
            "rerouted": prev_node != new_node,
            "rtt_delta_ms": delta_rtt,
            "bgp_convergence": "BGP withdrawal advertised; traffic shifted to next closest Anycast POP via AS_PATH metric",
        }

    def get_status(self) -> Dict[str, Any]:
        """Returns overall Anycast status and client-to-POP mapping matrix."""
        status_services = {}
        client_matrix = []

        for sip, srv in self.services.items():
            status_services[sip] = {
                "name": srv["name"],
                "protocol": srv["protocol"],
                "prefix": srv["anycast_prefix"],
                "nodes": list(srv["nodes"].values()),
            }

        # Resolve for standard clients against primary service 1.1.1.1
        for cl in STANDARD_CLIENT_LOCATIONS:
            try:
                res1 = self.resolve(cl["city"], "1.1.1.1")
                res8 = self.resolve(cl["city"], "8.8.8.8")
                client_matrix.append({
                    "client_id": cl["id"],
                    "label": cl["label"],
                    "city": cl["city"],
                    "dns_1_1_1_1": {
                        "pop": res1.get("selected_node"),
                        "city": res1.get("selected_city"),
                        "rtt_ms": res1.get("rtt_ms"),
                    },
                    "dns_8_8_8_8": {
                        "pop": res8.get("selected_node"),
                        "city": res8.get("selected_city"),
                        "rtt_ms": res8.get("rtt_ms"),
                    },
                })
            except Exception:
                pass

        return {
            "ok": True,
            "services": status_services,
            "clients": client_matrix,
        }


# Global singleton instance
anycast_manager = AnycastEngine()
