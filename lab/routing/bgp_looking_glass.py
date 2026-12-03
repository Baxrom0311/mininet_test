"""NetLab BGP Looking Glass and Global AS-Path Visualizer.

Provides an RFC 4271 compliant BGP Best-Path Decision Engine,
Looking Glass interactive query interface (show ip bgp, show ip bgp summary,
show ip bgp <prefix>), RPKI Route Origin Validation (ROV), and an AS-Path
Visualizer with route leak and hijack detection.
"""

from __future__ import annotations

import ipaddress
import time
from dataclasses import dataclass, field
from enum import Enum, IntEnum
from typing import Any, Dict, Iterator, List, Optional, Set, Tuple


class BGPOrigin(IntEnum):
    """BGP Origin Attribute codes (RFC 4271 §4.3)."""
    IGP = 0
    EGP = 1
    INCOMPLETE = 2

    def __str__(self) -> str:
        return self.name

    @property
    def code(self) -> str:
        """Single character code for routing table displays."""
        if self == BGPOrigin.IGP:
            return "i"
        elif self == BGPOrigin.EGP:
            return "e"
        return "?"


class BGPCommunity:
    """Standard and well-known BGP community strings (RFC 1997, RFC 7999)."""
    NO_EXPORT = "no-export"                  # 65535:65281
    NO_ADVERTISE = "no-advertise"            # 65535:65282
    BLACKHOLE = "blackhole"                  # 65535:666
    NO_EXPORT_SUBCONFED = "no-export-subconfed"  # 65535:65283

    # Numeric representations for compatibility
    NO_EXPORT_NUM = "65535:65281"
    NO_ADVERTISE_NUM = "65535:65282"
    BLACKHOLE_NUM = "65535:666"

    @classmethod
    def is_no_export(cls, comm: str) -> bool:
        c = comm.lower()
        return c in (cls.NO_EXPORT, cls.NO_EXPORT_NUM)

    @classmethod
    def is_no_advertise(cls, comm: str) -> bool:
        c = comm.lower()
        return c in (cls.NO_ADVERTISE, cls.NO_ADVERTISE_NUM)

    @classmethod
    def is_blackhole(cls, comm: str) -> bool:
        c = comm.lower()
        return c in (cls.BLACKHOLE, cls.BLACKHOLE_NUM)


class BGPNeighborState(str, Enum):
    """BGP FSM States (RFC 4271 §8.2.2)."""
    IDLE = "IDLE"
    CONNECT = "CONNECT"
    ACTIVE = "ACTIVE"
    OPENSENT = "OPENSENT"
    OPENCONFIRM = "OPENCONFIRM"
    ESTABLISHED = "ESTABLISHED"


class RPKIStatus(str, Enum):
    """RPKI Route Origin Validation status (RFC 6811)."""
    VALID = "VALID"
    INVALID = "INVALID"
    NOT_FOUND = "NOT_FOUND"


@dataclass
class BGPPathAttribute:
    """Path attributes associated with a BGP route."""
    as_path: List[int] = field(default_factory=list)
    next_hop: str = "0.0.0.0"
    origin: BGPOrigin = BGPOrigin.IGP
    local_pref: int = 100
    med: int = 0
    weight: int = 0  # Cisco proprietary weight (local router only)
    communities: List[str] = field(default_factory=list)
    originator_id: Optional[str] = None
    cluster_list: List[str] = field(default_factory=list)
    igp_metric: int = 0  # Interior routing metric to next_hop
    locally_originated: bool = False

    def as_path_str(self) -> str:
        if not self.as_path:
            return ""
        return " ".join(str(asn) for asn in self.as_path)


@dataclass(eq=False)
class BGPRoute:
    """Represents an advertised or learned BGP prefix route."""
    prefix: str
    attributes: BGPPathAttribute
    peer_ip: str
    peer_as: int
    received_time: float = field(default_factory=time.time)
    is_best: bool = False
    is_valid: bool = True
    rpki_status: RPKIStatus = RPKIStatus.NOT_FOUND
    reason: Optional[str] = None
    peer_router_id: Optional[str] = None

    @property
    def origin_as(self) -> Optional[int]:
        """Origin AS is the rightmost / last AS in the AS-Path, or peer_as if empty."""
        if self.attributes.as_path:
            return self.attributes.as_path[-1]
        return self.peer_as

    def to_dict(self) -> Dict[str, Any]:
        return {
            "prefix": self.prefix,
            "peer_ip": self.peer_ip,
            "peer_as": self.peer_as,
            "is_best": self.is_best,
            "is_valid": self.is_valid,
            "rpki_status": self.rpki_status.value if hasattr(self.rpki_status, "value") else str(self.rpki_status),
            "reason": self.reason,
            "peer_router_id": self.peer_router_id,
            "attributes": {
                "as_path": self.attributes.as_path,
                "next_hop": self.attributes.next_hop,
                "origin": self.attributes.origin.name,
                "local_pref": self.attributes.local_pref,
                "med": self.attributes.med,
                "weight": self.attributes.weight,
                "communities": self.attributes.communities,
            },
        }


@dataclass
class BGPNeighbor:
    """BGP Neighbor peering session state."""
    peer_ip: str
    peer_as: int
    local_as: int
    state: str = "ESTABLISHED"  # IDLE, CONNECT, ACTIVE, OPENSENT, OPENCONFIRM, ESTABLISHED
    uptime_sec: float = 0.0
    pfx_rcvd: int = 0
    pfx_sent: int = 0
    hold_time: int = 180
    keepalive: int = 60
    peering_type: str = "ebgp"  # ebgp or ibgp
    router_id: Optional[str] = None
    description: str = ""

    def __post_init__(self) -> None:
        if self.peer_as == self.local_as:
            self.peering_type = "ibgp"
        elif not self.peering_type:
            self.peering_type = "ebgp"

    def to_dict(self) -> Dict[str, Any]:
        return {
            "peer_ip": self.peer_ip,
            "peer_as": self.peer_as,
            "local_as": self.local_as,
            "state": self.state,
            "uptime_sec": self.uptime_sec,
            "pfx_rcvd": self.pfx_rcvd,
            "pfx_sent": self.pfx_sent,
            "hold_time": self.hold_time,
            "keepalive": self.keepalive,
            "peering_type": self.peering_type,
            "router_id": self.router_id,
            "description": self.description,
        }


@dataclass
class AutonomousSystem:
    """Autonomous System model for topology and validation."""
    asn: int
    name: str
    tier: str  # tier1, tier2, tier3, stub, ixp
    country: str
    prefixes: List[str] = field(default_factory=list)
    neighbors: List[int] = field(default_factory=list)
    router_id: Optional[str] = None


@dataclass
class ROA:
    """Route Origin Authorization record for RPKI validation."""
    prefix: str
    asn: int
    max_len: Optional[int] = None

    def __post_init__(self) -> None:
        net = ipaddress.ip_network(self.prefix, strict=False)
        if self.max_len is None:
            self.max_len = net.prefixlen


@dataclass
class BestPathResult:
    """Result of the RFC 4271 best-path decision algorithm."""
    winner: Optional[BGPRoute]
    reasons: Dict[BGPRoute, str] = field(default_factory=dict)
    decision_step: str = ""

    def __iter__(self) -> Iterator[Any]:
        """Allow tuple unpacking: winner, reasons = select_best_path(...)."""
        yield self.winner
        yield self.reasons


class RPKIValidator:
    """RPKI Route Origin Validation Engine (RFC 6811)."""

    def __init__(self) -> None:
        self.roas: List[ROA] = []

    def add_roa(self, prefix: str, asn: int, max_len: Optional[int] = None) -> ROA:
        roa = ROA(prefix=prefix, asn=asn, max_len=max_len)
        self.roas.append(roa)
        return roa

    def clear(self) -> None:
        self.roas.clear()

    def validate_origin(self, prefix: str, origin_as: Optional[int]) -> RPKIStatus:
        """Validates prefix and origin AS against loaded ROAs."""
        try:
            route_net = ipaddress.ip_network(prefix, strict=False)
        except ValueError:
            return RPKIStatus.INVALID

        covering_roas: List[ROA] = []
        for roa in self.roas:
            try:
                roa_net = ipaddress.ip_network(roa.prefix, strict=False)
                if route_net.version == roa_net.version and route_net.subnet_of(roa_net):
                    covering_roas.append(roa)
            except ValueError:
                continue

        if not covering_roas:
            return RPKIStatus.NOT_FOUND

        if origin_as is None:
            return RPKIStatus.INVALID

        for roa in covering_roas:
            max_len = roa.max_len if roa.max_len is not None else ipaddress.ip_network(roa.prefix).prefixlen
            if roa.asn == origin_as and route_net.prefixlen <= max_len:
                return RPKIStatus.VALID

        return RPKIStatus.INVALID

    def validate_route(self, route: BGPRoute) -> RPKIStatus:
        status = self.validate_origin(route.prefix, route.origin_as)
        route.rpki_status = status
        return status


def _ip_to_int(ip_str: str) -> int:
    """Helper to convert IPv4 string to integer for comparison."""
    try:
        return int(ipaddress.IPv4Address(ip_str))
    except Exception:
        # Fallback for arbitrary strings
        return sum(ord(c) << (i * 8) for i, c in enumerate(reversed(ip_str)))


def _as_path_len(route: BGPRoute, ignore_prepends: bool = False) -> int:
    """Calculates AS-Path length, optionally ignoring consecutive prepends."""
    path = route.attributes.as_path
    if not path:
        return 0
    if not ignore_prepends:
        return len(path)
    # Deduplicate consecutive AS numbers (AS prepends)
    dedup = [path[0]]
    for asn in path[1:]:
        if asn != dedup[-1]:
            dedup.append(asn)
    return len(dedup)


def select_best_path(
    candidates: List[BGPRoute],
    local_as: int = 65000,
    ignore_prepends: bool = False,
    always_compare_med: bool = False,
    neighbor_map: Optional[Dict[str, BGPNeighbor]] = None,
) -> BestPathResult:
    """RFC 4271 Best Path Decision Algorithm across all 9 standard tie-breakers.

    Tie-breaker hierarchy:
      1. Highest Weight (Cisco proprietary, default 0)
      2. Highest Local Preference (default 100)
      3. Locally Originated routes preferred over learned routes
      4. Shortest AS-Path length (prepends counted by default)
      5. Lowest Origin code (IGP < EGP < INCOMPLETE)
      6. Lowest Multi-Exit Discriminator (MED) (comparing routes from same neighbor AS)
      7. eBGP preferred over iBGP
      8. Lowest IGP metric to next hop
      9. Lowest BGP Router-ID / Peer IP

    Returns:
      BestPathResult(winner, reasons, decision_step)
    """
    def _finish_result(winner: Optional[BGPRoute], reasons: Dict[BGPRoute, str], decision_step: str) -> BestPathResult:
        for r, reas in reasons.items():
            r.reason = reas
        if winner:
            winner.is_best = True
        return BestPathResult(winner=winner, reasons=reasons, decision_step=decision_step)

    reasons: Dict[BGPRoute, str] = {}
    for r in candidates:
        r.is_best = False
        r.reason = None

    valid_candidates = [r for r in candidates if r.is_valid]
    for r in candidates:
        if not r.is_valid:
            reasons[r] = "Invalid path: Route marked invalid"

    if not valid_candidates:
        return _finish_result(winner=None, reasons=reasons, decision_step="No valid candidates")

    if len(valid_candidates) == 1:
        winner = valid_candidates[0]
        reasons[winner] = "Selected: Only valid path available"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Only valid path")

    pool = list(valid_candidates)

    # -------------------------------------------------------------
    # Step 1: Highest Weight (Cisco proprietary)
    # -------------------------------------------------------------
    max_weight = max(r.attributes.weight for r in pool)
    survivors = []
    for r in pool:
        if r.attributes.weight < max_weight:
            reasons[r] = f"Lost at Step 1: Lower Weight ({r.attributes.weight} < {max_weight})"
        else:
            survivors.append(r)
    pool = survivors
    if len(pool) == 1:
        winner = pool[0]
        reasons[winner] = f"Selected at Step 1: Highest Weight ({max_weight})"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Step 1: Weight")

    # -------------------------------------------------------------
    # Step 2: Highest Local Preference
    # -------------------------------------------------------------
    max_pref = max(r.attributes.local_pref for r in pool)
    survivors = []
    for r in pool:
        if r.attributes.local_pref < max_pref:
            reasons[r] = f"Lost at Step 2: Lower Local Preference ({r.attributes.local_pref} < {max_pref})"
        else:
            survivors.append(r)
    pool = survivors
    if len(pool) == 1:
        winner = pool[0]
        reasons[winner] = f"Selected at Step 2: Highest Local Preference ({max_pref})"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Step 2: Local Preference")

    # -------------------------------------------------------------
    # Step 3: Locally Originated routes preferred over learned routes
    # -------------------------------------------------------------
    def _is_local(r: BGPRoute) -> bool:
        if r.attributes.locally_originated:
            return True
        if r.peer_ip in ("0.0.0.0", "127.0.0.1"):
            return True
        if r.peer_as == local_as and len(r.attributes.as_path) == 0:
            return True
        return False

    local_routes = [r for r in pool if _is_local(r)]
    if 0 < len(local_routes) < len(pool):
        for r in pool:
            if not _is_local(r):
                reasons[r] = "Lost at Step 3: Learned route not preferred over locally originated route"
        pool = local_routes
        if len(pool) == 1:
            winner = pool[0]
            reasons[winner] = "Selected at Step 3: Locally Originated route"
            return _finish_result(winner=winner, reasons=reasons, decision_step="Step 3: Locally Originated")

    # -------------------------------------------------------------
    # Step 4: Shortest AS-Path length
    # -------------------------------------------------------------
    min_len = min(_as_path_len(r, ignore_prepends) for r in pool)
    survivors = []
    for r in pool:
        cur_len = _as_path_len(r, ignore_prepends)
        if cur_len > min_len:
            reasons[r] = f"Lost at Step 4: Longer AS-Path length ({cur_len} > {min_len})"
        else:
            survivors.append(r)
    pool = survivors
    if len(pool) == 1:
        winner = pool[0]
        reasons[winner] = f"Selected at Step 4: Shortest AS-Path length ({min_len})"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Step 4: AS-Path Length")

    # -------------------------------------------------------------
    # Step 5: Lowest Origin code (IGP < EGP < INCOMPLETE)
    # -------------------------------------------------------------
    min_origin = min(int(r.attributes.origin) for r in pool)
    survivors = []
    for r in pool:
        if int(r.attributes.origin) > min_origin:
            reasons[r] = f"Lost at Step 5: Higher Origin code ({r.attributes.origin.name} > {BGPOrigin(min_origin).name})"
        else:
            survivors.append(r)
    pool = survivors
    if len(pool) == 1:
        winner = pool[0]
        reasons[winner] = f"Selected at Step 5: Lowest Origin code ({BGPOrigin(min_origin).name})"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Step 5: Origin Code")

    # -------------------------------------------------------------
    # Step 6: Lowest Multi-Exit Discriminator (MED)
    # -------------------------------------------------------------
    if always_compare_med:
        min_med = min(r.attributes.med for r in pool)
        survivors = []
        for r in pool:
            if r.attributes.med > min_med:
                reasons[r] = f"Lost at Step 6: Higher MED ({r.attributes.med} > {min_med})"
            else:
                survivors.append(r)
        pool = survivors
    else:
        # Standard RFC 4271: MED compared only among routes from same neighboring AS
        as_groups: Dict[int, List[BGPRoute]] = {}
        for r in pool:
            nas = r.attributes.as_path[0] if r.attributes.as_path else r.peer_as
            as_groups.setdefault(nas, []).append(r)

        survivors = []
        for nas, group in as_groups.items():
            if len(group) > 1:
                group_min_med = min(r.attributes.med for r in group)
                for r in group:
                    if r.attributes.med > group_min_med:
                        reasons[r] = f"Lost at Step 6: Higher MED ({r.attributes.med} > {group_min_med}) from peer AS {nas}"
                    else:
                        survivors.append(r)
            else:
                survivors.extend(group)
        pool = survivors

    if len(pool) == 1:
        winner = pool[0]
        reasons[winner] = f"Selected at Step 6: Lowest MED ({pool[0].attributes.med})"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Step 6: MED")

    # -------------------------------------------------------------
    # Step 7: eBGP preferred over iBGP
    # -------------------------------------------------------------
    def _is_ebgp(r: BGPRoute) -> bool:
        if neighbor_map and r.peer_ip in neighbor_map:
            return neighbor_map[r.peer_ip].peering_type.lower() == "ebgp"
        return r.peer_as != local_as

    ebgp_routes = [r for r in pool if _is_ebgp(r)]
    if 0 < len(ebgp_routes) < len(pool):
        for r in pool:
            if not _is_ebgp(r):
                reasons[r] = "Lost at Step 7: iBGP path not preferred over eBGP path"
        pool = ebgp_routes
        if len(pool) == 1:
            winner = pool[0]
            reasons[winner] = "Selected at Step 7: eBGP preferred over iBGP"
            return _finish_result(winner=winner, reasons=reasons, decision_step="Step 7: eBGP vs iBGP")

    # -------------------------------------------------------------
    # Step 8: Lowest IGP metric to next hop
    # -------------------------------------------------------------
    min_igp = min(r.attributes.igp_metric for r in pool)
    survivors = []
    for r in pool:
        if r.attributes.igp_metric > min_igp:
            reasons[r] = f"Lost at Step 8: Higher IGP metric to next hop ({r.attributes.igp_metric} > {min_igp})"
        else:
            survivors.append(r)
    pool = survivors
    if len(pool) == 1:
        winner = pool[0]
        reasons[winner] = f"Selected at Step 8: Lowest IGP metric to next hop ({min_igp})"
        return _finish_result(winner=winner, reasons=reasons, decision_step="Step 8: IGP Metric")

    # -------------------------------------------------------------
    # Step 9: Lowest BGP Router-ID / Peer IP
    # -------------------------------------------------------------
    def _peer_id_key(r: BGPRoute) -> Tuple[int, int]:
        rid_str = r.attributes.originator_id or r.peer_router_id or r.peer_ip
        return (_ip_to_int(rid_str), _ip_to_int(r.peer_ip))

    best_key = min(_peer_id_key(r) for r in pool)
    winner = next(r for r in pool if _peer_id_key(r) == best_key)

    for r in pool:
        if r != winner:
            rid_str = r.attributes.originator_id or r.peer_router_id or r.peer_ip
            win_rid = winner.attributes.originator_id or winner.peer_router_id or winner.peer_ip
            reasons[r] = f"Lost at Step 9: Higher Router-ID/Peer IP ({rid_str}/{r.peer_ip} > {win_rid}/{winner.peer_ip})"

    reasons[winner] = f"Selected at Step 9: Lowest Router-ID/Peer IP ({winner.peer_router_id or winner.peer_ip})"
    return _finish_result(winner=winner, reasons=reasons, decision_step="Step 9: Router-ID / Peer IP")


class ASPathVisualizer:
    """Topology graph generator and BGP security anomaly analyzer."""

    def __init__(self, engine: Optional[BGPLookingGlassEngine] = None) -> None:
        self.engine = engine
        self.systems: Dict[int, AutonomousSystem] = {}

    def set_engine(self, engine: BGPLookingGlassEngine) -> None:
        self.engine = engine

    def add_as(self, as_obj: AutonomousSystem) -> None:
        self.systems[as_obj.asn] = as_obj

    def get_as(self, asn: int) -> Optional[AutonomousSystem]:
        if asn in self.systems:
            return self.systems[asn]
        if self.engine and asn in self.engine.topology:
            return self.engine.topology[asn]
        return None

    def build_graph(self) -> Dict[str, Any]:
        """Builds graph representation of all AS nodes and peering/transit edges."""
        nodes: Dict[int, Dict[str, Any]] = {}
        edges: Set[Tuple[int, int]] = set()

        # Add explicit AS systems
        source_systems = dict(self.systems)
        if self.engine:
            for asn, a_obj in self.engine.topology.items():
                if asn not in source_systems:
                    source_systems[asn] = a_obj

        for asn, a in source_systems.items():
            nodes[asn] = {
                "id": f"AS{asn}",
                "asn": asn,
                "name": a.name,
                "tier": a.tier,
                "country": a.country,
                "prefixes": list(a.prefixes),
            }
            for n_asn in a.neighbors:
                edge = (min(asn, n_asn), max(asn, n_asn))
                edges.add(edge)

        # Infer additional nodes and edges from BGP routes
        if self.engine:
            for _pfx, routes in self.engine.rib.items():
                for r in routes:
                    path = r.attributes.as_path
                    if not path and self.engine.local_as:
                        path = [self.engine.local_as]
                    for i in range(len(path)):
                        asn = path[i]
                        if asn not in nodes:
                            nodes[asn] = {
                                "id": f"AS{asn}",
                                "asn": asn,
                                "name": f"AS{asn}",
                                "tier": "stub",
                                "country": "ZZ",
                                "prefixes": [],
                            }
                        if i > 0:
                            prev_asn = path[i - 1]
                            edges.add((min(prev_asn, asn), max(prev_asn, asn)))

        return {
            "nodes": list(nodes.values()),
            "edges": [{"source": f"AS{u}", "target": f"AS{v}"} for u, v in sorted(edges)],
        }

    def export_graph_json(self, highlight_prefix: Optional[str] = None) -> Dict[str, Any]:
        """Exports graph JSON with optional active AS-Path highlighting."""
        graph = self.build_graph()
        highlighted_nodes: Set[str] = set()
        highlighted_edges: Set[Tuple[str, str]] = set()
        active_path: List[int] = []

        if highlight_prefix and self.engine:
            routes = self.engine.rib.get(highlight_prefix, [])
            best_route = next((r for r in routes if r.is_best), None)
            if best_route:
                active_path = list(best_route.attributes.as_path)
                # If local_as is peering with the first AS, prepend local_as if applicable
                if self.engine.local_as and (not active_path or active_path[0] != self.engine.local_as):
                    full_path = [self.engine.local_as] + active_path
                else:
                    full_path = active_path

                for i, asn in enumerate(full_path):
                    highlighted_nodes.add(f"AS{asn}")
                    if i > 0:
                        u, v = f"AS{full_path[i-1]}", f"AS{asn}"
                        highlighted_edges.add((u, v))
                        highlighted_edges.add((v, u))

        for n in graph["nodes"]:
            n["active"] = n["id"] in highlighted_nodes

        for e in graph["edges"]:
            e["active"] = (e["source"], e["target"]) in highlighted_edges or (e["target"], e["source"]) in highlighted_edges

        graph["highlighted_prefix"] = highlight_prefix
        graph["active_path"] = active_path
        return graph

    def export_dot(self, highlight_prefix: Optional[str] = None) -> str:
        """Exports AS connectivity graph in Graphviz DOT format."""
        g = self.export_graph_json(highlight_prefix)
        tier_colors = {
            "tier1": "#e67e22",
            "tier2": "#3498db",
            "tier3": "#2ecc71",
            "stub": "#9b59b6",
            "ixp": "#e74c3c",
        }

        lines = ["digraph AS_Topology {", "  rankdir=LR;", "  node [shape=box, style=filled, fontname=Helvetica];"]
        for node in g["nodes"]:
            asn = node["asn"]
            tier = node.get("tier", "stub")
            color = "#ff4d4f" if node.get("active") else tier_colors.get(tier, "#bdc3c7")
            label = f"AS{asn}\\n{node['name']}\\n({tier.upper()})"
            penwidth = "3.0" if node.get("active") else "1.0"
            lines.append(f'  "{node["id"]}" [label="{label}", fillcolor="{color}", penwidth="{penwidth}"];')

        for edge in g["edges"]:
            u = edge["source"]
            v = edge["target"]
            if edge.get("active"):
                lines.append(f'  "{u}" -> "{v}" [color="#ff4d4f", penwidth=3.0, dir=forward];')
            else:
                lines.append(f'  "{u}" -> "{v}" [color="#7f8c8d", penwidth=1.0, dir=none];')

        lines.append("}")
        return "\n".join(lines)

    def export_mermaid(self, highlight_prefix: Optional[str] = None) -> str:
        """Exports AS connectivity graph in Mermaid format."""
        g = self.export_graph_json(highlight_prefix)
        lines = ["flowchart LR"]

        for node in g["nodes"]:
            asn = node["asn"]
            name = node["name"].replace('"', "")
            lines.append(f'    {node["id"]}["AS{asn}: {name}"]')

        for edge in g["edges"]:
            u = edge["source"]
            v = edge["target"]
            if edge.get("active"):
                lines.append(f"    {u} ==>|Active Path| {v}")
            else:
                lines.append(f"    {u} --- {v}")

        # Styles for highlighted nodes
        for node in g["nodes"]:
            if node.get("active"):
                lines.append(f"    style {node['id']} fill:#f87171,stroke:#b91c1c,stroke-width:3px")

        return "\n".join(lines)

    def detect_hijacks(self) -> List[Dict[str, Any]]:
        """Detects BGP Origin Hijacks and Multiple Origin AS (MOAS) conflicts."""
        if not self.engine:
            return []

        alerts: List[Dict[str, Any]] = []

        # Check each prefix in the RIB
        for prefix, routes in self.engine.rib.items():
            origins: Set[int] = set()
            origin_routes: Dict[int, List[BGPRoute]] = {}
            for r in routes:
                o = r.origin_as
                if o is not None:
                    origins.add(o)
                    origin_routes.setdefault(o, []).append(r)

            # 1. RPKI ROV Invalid Hijack check
            for r in routes:
                status = self.engine.validate_rpki(r)
                if status == RPKIStatus.INVALID:
                    alerts.append({
                        "type": "RPKI_INVALID_HIJACK",
                        "severity": "CRITICAL",
                        "prefix": prefix,
                        "origin_as": r.origin_as,
                        "peer_ip": r.peer_ip,
                        "as_path": r.attributes.as_path,
                        "description": f"RPKI Invalid Origin Hijack: Prefix {prefix} announced by unauthorized AS{r.origin_as}",
                    })

            # 2. MOAS (Multiple Origin Autonomous Systems) Conflict check
            if len(origins) > 1:
                alerts.append({
                    "type": "MOAS_CONFLICT",
                    "severity": "WARNING",
                    "prefix": prefix,
                    "competing_origins": sorted(origins),
                    "description": f"Multiple Origin AS (MOAS) conflict: Prefix {prefix} announced by multiple ASes {sorted(origins)}",
                })

            # 3. Known Authoritative Origin mismatch check
            authoritative_as: Optional[int] = None
            for roa in self.engine.rpki_validator.roas:
                try:
                    if ipaddress.ip_network(prefix).subnet_of(ipaddress.ip_network(roa.prefix)):
                        authoritative_as = roa.asn
                        break
                except ValueError:
                    continue

            if authoritative_as is not None:
                for o in origins:
                    if o != authoritative_as:
                        alerts.append({
                            "type": "ORIGIN_HIJACK",
                            "severity": "CRITICAL",
                            "prefix": prefix,
                            "expected_as": authoritative_as,
                            "rogue_as": o,
                            "description": f"BGP Hijack: {prefix} expected origin AS{authoritative_as}, but announced by rogue AS{o}",
                        })

        return alerts

    def detect_route_leaks(self) -> List[Dict[str, Any]]:
        """Detects RFC 7908 Route Leaks and Valley-Free routing violations.

        Valley-Free violation occurs when a customer / stub AS provides transit
        between upstream providers or non-customer peers.
        """
        if not self.engine:
            return []

        alerts: List[Dict[str, Any]] = []

        for prefix, routes in self.engine.rib.items():
            for r in routes:
                path = r.attributes.as_path
                if len(path) < 3:
                    continue

                # Check intermediate ASes for stub transit leaks
                for i in range(1, len(path) - 1):
                    mid_asn = path[i]
                    prev_asn = path[i - 1]
                    next_asn = path[i + 1]

                    mid_as = self.get_as(mid_asn)
                    prev_as = self.get_as(prev_asn)
                    next_as = self.get_as(next_asn)

                    # Valley-Free violation: Stub or Tier 3 providing transit between Tier 1/2 ASes
                    if mid_as and mid_as.tier in ("stub", "tier3"):
                        prev_is_upstream = prev_as and prev_as.tier in ("tier1", "tier2")
                        next_is_upstream = next_as and next_as.tier in ("tier1", "tier2")

                        if prev_is_upstream and next_is_upstream:
                            alerts.append({
                                "type": "VALLEY_FREE_LEAK",
                                "severity": "HIGH",
                                "prefix": prefix,
                                "leaking_as": mid_asn,
                                "as_path": path,
                                "description": (
                                    f"RFC 7908 Route Leak: Stub/Customer AS{mid_asn} is acting as transit "
                                    f"between upstream AS{prev_asn} and AS{next_asn} for prefix {prefix}"
                                ),
                            })

                # Check for excessive prepending / looping anomalies
                if len(path) >= 8:
                    counts = {asn: path.count(asn) for asn in set(path)}
                    for asn, count in counts.items():
                        if count >= 4:
                            alerts.append({
                                "type": "EXCESSIVE_PREPEND_LEAK",
                                "severity": "MEDIUM",
                                "prefix": prefix,
                                "offending_as": asn,
                                "as_path": path,
                                "description": f"Suspicious excessive AS prepending: AS{asn} repeated {count} times in path",
                            })

        return alerts


class BGPLookingGlassEngine:
    """NetLab BGP Looking Glass Query Engine and Routing RIB Controller."""

    def __init__(self, local_as: int = 65000, router_id: str = "10.0.0.1") -> None:
        self.local_as: int = local_as
        self.router_id: str = router_id
        self.neighbors: Dict[str, BGPNeighbor] = {}
        self.rib: Dict[str, List[BGPRoute]] = {}
        self.rpki_validator = RPKIValidator()
        self.visualizer = ASPathVisualizer(self)
        self.topology: Dict[int, AutonomousSystem] = {}
        self.igp_metrics: Dict[str, int] = {}
        self.ignore_prepends: bool = False
        self.always_compare_med: bool = False
        self._table_version: int = 1

    def reset(self) -> None:
        """Resets engine state for testing."""
        self.neighbors.clear()
        self.rib.clear()
        self.rpki_validator.clear()
        self.topology.clear()
        self.igp_metrics.clear()
        self._table_version = 1

    # -------------------------------------------------------------
    # Neighbor & RIB Management
    # -------------------------------------------------------------
    def add_neighbor(self, neighbor: BGPNeighbor) -> None:
        """Registers a BGP peering session."""
        self.neighbors[neighbor.peer_ip] = neighbor
        # Automatically update topology neighbor relations if local_as and peer_as exist
        if self.local_as in self.topology and neighbor.peer_as not in self.topology[self.local_as].neighbors:
            self.topology[self.local_as].neighbors.append(neighbor.peer_as)

    def add_as(
        self,
        asn: int,
        name: str,
        tier: str = "stub",
        country: str = "US",
        prefixes: Optional[List[str]] = None,
        neighbors: Optional[List[int]] = None,
    ) -> AutonomousSystem:
        """Registers an Autonomous System in the topology model."""
        as_obj = AutonomousSystem(
            asn=asn,
            name=name,
            tier=tier,
            country=country,
            prefixes=prefixes or [],
            neighbors=neighbors or [],
        )
        self.topology[asn] = as_obj
        self.visualizer.add_as(as_obj)
        return as_obj

    def add_roa(self, prefix: str, asn: int, max_len: Optional[int] = None) -> ROA:
        """Configures a Route Origin Authorization (ROA)."""
        return self.rpki_validator.add_roa(prefix=prefix, asn=asn, max_len=max_len)

    def add_route(self, route: BGPRoute, run_best_path_eval: bool = True) -> BGPRoute:
        """Adds a candidate route to the RIB and re-evaluates best path."""
        # Validate RPKI status
        self.validate_rpki(route)

        # Inherit peer router-id from neighbor if available and not set
        if not route.peer_router_id and route.peer_ip in self.neighbors:
            route.peer_router_id = self.neighbors[route.peer_ip].router_id

        # Inherit IGP metric if present in engine table
        if route.attributes.next_hop in self.igp_metrics:
            route.attributes.igp_metric = self.igp_metrics[route.attributes.next_hop]

        # Add to RIB
        routes = self.rib.setdefault(route.prefix, [])
        # If route already exists from same peer, replace it
        for idx, existing in enumerate(routes):
            if existing.peer_ip == route.peer_ip:
                routes[idx] = route
                break
        else:
            routes.append(route)

        # Update neighbor statistics
        if route.peer_ip in self.neighbors:
            self.neighbors[route.peer_ip].pfx_rcvd = len([
                r for pfx_routes in self.rib.values() for r in pfx_routes if r.peer_ip == route.peer_ip
            ])

        self._table_version += 1

        if run_best_path_eval:
            self.select_best_path(route.prefix)

        return route

    def remove_route(self, prefix: str, peer_ip: str) -> bool:
        """Removes a route learned from peer_ip for prefix."""
        if prefix not in self.rib:
            return False
        routes = self.rib[prefix]
        init_len = len(routes)
        self.rib[prefix] = [r for r in routes if r.peer_ip != peer_ip]
        if len(self.rib[prefix]) < init_len:
            self._table_version += 1
            if self.rib[prefix]:
                self.select_best_path(prefix)
            else:
                del self.rib[prefix]
            return True
        return False

    def validate_rpki(self, route: BGPRoute) -> RPKIStatus:
        """Performs RPKI Route Origin Validation on the route."""
        return self.rpki_validator.validate_route(route)

    def select_best_path(self, prefix: str) -> BestPathResult:
        """Runs RFC 4271 best path selection algorithm on candidate routes for prefix."""
        candidates = self.rib.get(prefix, [])
        result = select_best_path(
            candidates=candidates,
            local_as=self.local_as,
            ignore_prepends=self.ignore_prepends,
            always_compare_med=self.always_compare_med,
            neighbor_map=self.neighbors,
        )
        return result

    def recompute_all_best_paths(self) -> None:
        """Re-evaluates best paths for all prefixes in the RIB."""
        for prefix in self.rib:
            self.select_best_path(prefix)

    # -------------------------------------------------------------
    # Looking Glass Query Engine
    # -------------------------------------------------------------
    def query_summary(self, as_filter: Optional[Any] = None) -> str:
        """Standard 'show ip bgp summary' command output.

        Filters by neighbor AS if as_filter is provided.
        """
        lines = [
            f"BGP router identifier {self.router_id}, local AS number {self.local_as}",
            f"BGP table version is {self._table_version}, main routing table {len(self.rib)} entries",
            "",
            f"{'Neighbor':<15} {'V':<2} {'AS':<8} {'MsgRcvd':<8} {'MsgSent':<8} {'TblVer':<7} {'InQ':<4} {'OutQ':<5} {'Up/Down':<8} {'State/PfxRcd'}",
        ]

        # Filter neighbors
        target_neighbors = list(self.neighbors.values())
        if as_filter is not None:
            as_val = int(as_filter)
            target_neighbors = [n for n in target_neighbors if n.peer_as == as_val]

        for n in sorted(target_neighbors, key=lambda x: _ip_to_int(x.peer_ip)):
            uptime_str = f"{int(n.uptime_sec // 3600):02d}:{int((n.uptime_sec % 3600) // 60):02d}:{int(n.uptime_sec % 60):02d}"
            state_pfx = str(n.pfx_rcvd) if n.state.upper() == "ESTABLISHED" else n.state.upper()
            lines.append(
                f"{n.peer_ip:<15} {'4':<2} {n.peer_as:<8} {100:<8} {100:<8} {self._table_version:<7} {'0':<4} {'0':<5} {uptime_str:<8} {state_pfx}"
            )

        return "\n".join(lines)

    def query_table(self, filter_str: Optional[str] = None) -> str:
        """Full BGP routing table formatted like Cisco / FRR 'show ip bgp'."""
        lines = [
            f"BGP table version is {self._table_version}, local router ID is {self.router_id}",
            "Status codes: s suppressed, d damped, h history, * valid, > best, = multipath,",
            "              i - internal, r RIB-failure, S Stale, R Removed",
            "Origin codes: i - IGP, e - EGP, ? - INCOMPLETE",
            "",
            f"   {'Network':<16} {'Next Hop':<16} {'Metric':>7} {'LocPrf':>7} {'Weight':>7} {'Path'}",
        ]

        total_routes = 0
        for prefix in sorted(self.rib.keys()):
            routes = self.rib[prefix]
            first_entry = True
            for r in routes:
                total_routes += 1
                status = ""
                if r.is_valid:
                    status += "*"
                if r.is_best:
                    status += ">"
                if r.peer_as == self.local_as:
                    status += "i"

                status_field = f"{status:<3}"
                pfx_field = prefix if first_entry else ""
                first_entry = False

                as_path_str = r.attributes.as_path_str()
                origin_code = r.attributes.origin.code
                path_field = f"{as_path_str} {origin_code}".strip()

                line = (
                    f"{status_field}"
                    f"{pfx_field:<16} "
                    f"{r.attributes.next_hop:<16} "
                    f"{r.attributes.med:>7} "
                    f"{r.attributes.local_pref:>7} "
                    f"{r.attributes.weight:>7} "
                    f"{path_field}"
                )

                if filter_str:
                    if filter_str in prefix or filter_str in line:
                        lines.append(line)
                else:
                    lines.append(line)

        lines.append(f"\nTotal number of prefixes {len(self.rib)}, total paths {total_routes}")
        return "\n".join(lines)

    def query_route(self, prefix: str) -> str:
        """Detailed route query output for 'show ip bgp <prefix>'."""
        routes = self.rib.get(prefix, [])
        if not routes:
            return f"% Network not in table: {prefix}"

        # Evaluate best path to ensure decision reasons are fresh
        self.select_best_path(prefix)

        lines = [
            f"BGP routing table entry for {prefix}, version {self._table_version}",
            f"Paths: ({len(routes)} available, best #{1 if any(r.is_best for r in routes) else 'none'})",
        ]

        for idx, r in enumerate(routes, 1):
            marker = "*> (Best)" if r.is_best else "*"
            lines.append(f"\n  Path #{idx}: {marker}")
            as_path_str = r.attributes.as_path_str() or "Local"
            lines.append(f"    AS-Path: {as_path_str}")

            peering_type = "internal" if r.peer_as == self.local_as else "external"
            lines.append(
                f"    {r.attributes.next_hop} from {r.peer_ip} ({r.peer_router_id or r.peer_ip})"
            )
            lines.append(
                f"      Origin {r.attributes.origin.name}, metric {r.attributes.med}, "
                f"localpref {r.attributes.local_pref}, weight {r.attributes.weight}, "
                f"valid, {peering_type}{', best' if r.is_best else ''}"
            )

            if r.attributes.communities:
                lines.append(f"      Community: {', '.join(r.attributes.communities)}")

            # RPKI status
            lines.append(f"      RPKI Status: {r.rpki_status.value}")

            # Best-path selection reason
            if r.reason:
                lines.append(f"      Decision Reason: {r.reason}")

        return "\n".join(lines)

    def query_neighbor_routes(self, neighbor_ip: str, direction: str = "received") -> List[BGPRoute]:
        """Routes received from or advertised to a neighbor peer."""
        direction = direction.lower()
        if direction == "received":
            result = []
            for routes in self.rib.values():
                for r in routes:
                    if r.peer_ip == neighbor_ip:
                        result.append(r)
            return result

        elif direction == "advertised":
            neighbor = self.neighbors.get(neighbor_ip)
            peer_as = neighbor.peer_as if neighbor else None
            is_ebgp = neighbor.peering_type.lower() == "ebgp" if neighbor else True

            advertised: List[BGPRoute] = []
            for routes in self.rib.values():
                best_r = next((r for r in routes if r.is_best and r.is_valid), None)
                if not best_r:
                    continue

                # Community handling
                # 1. NO_ADVERTISE: never advertised to any neighbor
                if any(BGPCommunity.is_no_advertise(c) for c in best_r.attributes.communities):
                    continue

                # 2. NO_EXPORT: never advertised to eBGP neighbors
                if is_ebgp and any(BGPCommunity.is_no_export(c) for c in best_r.attributes.communities):
                    continue

                # 3. iBGP split horizon: iBGP learned routes not advertised to iBGP peers
                if not is_ebgp and best_r.peer_as == self.local_as and not best_r.attributes.locally_originated:
                    continue

                # 4. AS-Path loop prevention: Do not advertise route if neighbor AS is already in as_path
                if peer_as and peer_as in best_r.attributes.as_path:
                    continue

                advertised.append(best_r)
            return advertised

        raise ValueError(f"Invalid direction '{direction}', must be 'received' or 'advertised'")

    def traceroute_as(self, src_as: int, dst_ip: str) -> Dict[str, Any]:
        """Simulates an AS-Path traceroute from src_as towards dst_ip."""
        target_ip = ipaddress.ip_address(dst_ip)
        best_match_pfx: Optional[str] = None
        best_match_len = -1
        matching_route: Optional[BGPRoute] = None

        for pfx, routes in self.rib.items():
            try:
                net = ipaddress.ip_network(pfx, strict=False)
                if target_ip in net and net.prefixlen > best_match_len:
                    best_route = next((r for r in routes if r.is_best and r.is_valid), None)
                    if best_route:
                        best_match_pfx = pfx
                        best_match_len = net.prefixlen
                        matching_route = best_route
            except ValueError:
                continue

        if not matching_route or not best_match_pfx:
            return {
                "destination": dst_ip,
                "prefix": None,
                "reachable": False,
                "hops": [],
                "output": f"traceroute to {dst_ip}: Destination unreachable (no matching route in RIB)",
            }

        as_path = list(matching_route.attributes.as_path)
        if not as_path:
            full_path = [src_as]
        elif as_path[0] != src_as:
            full_path = [src_as] + as_path
        else:
            full_path = as_path

        hops: List[Dict[str, Any]] = []
        out_lines = [
            f"traceroute to {dst_ip} ({best_match_pfx}), 30 hops max",
        ]

        cumulative_rtt = 1.2
        for idx, asn in enumerate(full_path, 1):
            as_info = self.topology.get(asn)
            as_name = as_info.name if as_info else f"AS{asn}"
            tier = as_info.tier if as_info else "stub"
            country = as_info.country if as_info else "US"

            hop_ip = matching_route.attributes.next_hop if idx > 1 else "127.0.0.1"
            cumulative_rtt += 8.5 if tier in ("tier1", "tier2") else 3.5

            hop_record = {
                "hop": idx,
                "asn": asn,
                "as_name": as_name,
                "tier": tier,
                "country": country,
                "ip": hop_ip,
                "rtt_ms": round(cumulative_rtt, 2),
            }
            hops.append(hop_record)
            out_lines.append(
                f" {idx:2d}  {hop_ip:<15} [AS{asn} {as_name} ({country})]  {cumulative_rtt:.2f} ms"
            )

        return {
            "destination": dst_ip,
            "prefix": best_match_pfx,
            "reachable": True,
            "hops": hops,
            "output": "\n".join(out_lines),
        }

    # -------------------------------------------------------------
    # Sample Internet Topology Loader
    # -------------------------------------------------------------
    def load_sample_internet_topology(self) -> None:
        """Loads a realistic sample Internet tier topology for demos and tests."""
        # Tier 1 Global Transits
        self.add_as(7018, "AT&T Global Network", "tier1", "US", ["12.0.0.0/8"], [3356, 1299, 2914])
        self.add_as(3356, "Lumen / Level 3", "tier1", "US", ["8.0.0.0/8"], [7018, 1299, 2914, 15169, 13335])
        self.add_as(1299, "Arelion / Telia Carrier", "tier1", "SE", ["62.0.0.0/8"], [7018, 3356, 2914])
        self.add_as(2914, "NTT Global Communications", "tier1", "JP", ["129.250.0.0/16"], [7018, 3356, 1299])

        # Tier 2 / Hyperscalers / CDNs
        self.add_as(15169, "Google LLC", "tier2", "US", ["8.8.8.0/24", "142.250.0.0/15"], [3356, 2914, 65000])
        self.add_as(13335, "Cloudflare Inc.", "tier2", "US", ["1.1.1.0/24", "104.16.0.0/12"], [3356, 1299, 65000])

        # IXP
        self.add_as(65000, "NetLab Global IXP", "ixp", "US", ["206.108.0.0/22"], [15169, 13335, 65001, 65002])

        # Enterprise Stubs
        self.add_as(65001, "NetLab Enterprise", "stub", "US", ["192.0.2.0/24"], [65000, 3356])
        self.add_as(65002, "FinTech Global Stub", "stub", "UK", ["198.51.100.0/24"], [65000])


# Global singleton instance
looking_glass_engine = BGPLookingGlassEngine()
