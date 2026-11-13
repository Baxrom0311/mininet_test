"""NetLab Scale Engine: High-Performance Simulation Engine for 50-500+ Nodes.

Features:
- Real-time packet flow propagation matrix
- BGP AS-Path resolution, Local-Pref, MED, prepending, next-hop evaluation
- Link congestion tracking in Gbps, packet drop calculations, queue depth, and dynamic RTT
- Selective Deep Inspection: Attach virtual CLI / vtysh sessions to ANY router without
  spawning 200 physical Linux processes!
"""

import copy
import ipaddress
import math
import re
import time
from typing import Any, Dict, List, Optional, Set, Tuple


class Flow:
    """Represents an active network traffic flow."""

    def __init__(
        self,
        flow_id: str,
        src: str,
        dst: str,
        rate_gbps: float,
        proto: str = "TCP",
        dport: int = 443,
        is_attack: bool = False,
    ):
        self.flow_id = flow_id
        self.src = src
        self.dst = dst
        self.rate_gbps = float(rate_gbps)
        self.proto = proto
        self.dport = dport
        self.is_attack = is_attack
        self.path: List[str] = []
        self.as_path: List[int] = []
        self.active: bool = True
        self.dropped: bool = False
        self.drop_reason: Optional[str] = None
        self.rtt_ms: float = 0.0

    def to_dict(self) -> Dict[str, Any]:
        return {
            "flow_id": self.flow_id,
            "src": self.src,
            "dst": self.dst,
            "rate_gbps": round(self.rate_gbps, 2),
            "proto": self.proto,
            "dport": self.dport,
            "is_attack": self.is_attack,
            "path": self.path,
            "as_path": self.as_path,
            "active": self.active,
            "dropped": self.dropped,
            "drop_reason": self.drop_reason,
            "rtt_ms": round(self.rtt_ms, 2),
        }


class LinkState:
    """Represents a simulated link's real-time physical and queue metrics."""

    def __init__(
        self,
        link_id: str,
        dev_a: str,
        dev_b: str,
        capacity_gbps: float = 100.0,
        base_delay_ms: float = 1.0,
        medium: str = "wire",
        label: str = "",
        system_id: Optional[str] = None,
    ):
        self.link_id = link_id
        self.dev_a = dev_a
        self.dev_b = dev_b
        self.capacity_gbps = max(0.1, float(capacity_gbps))
        self.base_delay_ms = max(0.01, float(base_delay_ms))
        self.medium = medium
        self.label = label or f"{dev_a} <-> {dev_b}"
        self.system_id = system_id
        self.up: bool = True

        # Dynamic metrics
        self.load_gbps: float = 0.0
        self.utilization_pct: float = 0.0
        self.drop_gbps: float = 0.0
        self.drop_rate_pct: float = 0.0
        self.queue_depth_kb: float = 0.0
        self.effective_rtt_ms: float = self.base_delay_ms * 2.0
        self.flows: List[str] = []

    def update_metrics(self):
        if not self.up:
            self.load_gbps = 0.0
            self.utilization_pct = 0.0
            self.drop_gbps = 0.0
            self.drop_rate_pct = 100.0
            self.queue_depth_kb = 0.0
            self.effective_rtt_ms = 999.0
            return

        if self.load_gbps <= self.capacity_gbps:
            self.drop_gbps = 0.0
            self.drop_rate_pct = 0.0
            self.utilization_pct = round((self.load_gbps / self.capacity_gbps) * 100.0, 1)
            self.queue_depth_kb = round((self.load_gbps / self.capacity_gbps) * 500.0, 1)
            # Normal queuing delay (0 - 3ms under load)
            queuing_delay = (self.load_gbps / self.capacity_gbps) * 2.5
            self.effective_rtt_ms = round((self.base_delay_ms + queuing_delay) * 2.0, 2)
        else:
            # Overloaded link: drops and buffer bloat
            self.drop_gbps = round(self.load_gbps - self.capacity_gbps, 2)
            self.drop_rate_pct = round((self.drop_gbps / self.load_gbps) * 100.0, 1)
            self.utilization_pct = 100.0
            self.queue_depth_kb = 2000.0  # Buffer saturated
            # Severe congestion delay penalty
            congestion_factor = (self.load_gbps / self.capacity_gbps) - 1.0
            queuing_delay = min(60.0, congestion_factor * 25.0 + 8.0)
            self.effective_rtt_ms = round((self.base_delay_ms + queuing_delay) * 2.0, 2)

    def to_dict(self) -> Dict[str, Any]:
        return {
            "link_id": self.link_id,
            "dev_a": self.dev_a,
            "dev_b": self.dev_b,
            "up": self.up,
            "capacity_gbps": round(self.capacity_gbps, 1),
            "load_gbps": round(self.load_gbps, 2),
            "utilization_pct": self.utilization_pct,
            "drop_gbps": round(self.drop_gbps, 2),
            "drop_rate_pct": self.drop_rate_pct,
            "queue_depth_kb": round(self.queue_depth_kb, 1),
            "effective_rtt_ms": round(self.effective_rtt_ms, 2),
            "base_delay_ms": round(self.base_delay_ms, 2),
            "medium": self.medium,
            "label": self.label,
            "active_flows": len(self.flows),
        }


class VirtualCLISession:
    """Virtual CLI / vtysh session simulator for selective deep inspection."""

    def __init__(self, node_name: str, engine: "ScaleEngine"):
        self.node_name = node_name
        self.engine = engine
        self.prompt_mode = "exec"  # exec, conf_t, router_bgp, route_map
        self.active_context: Dict[str, Any] = {}

    def execute(self, cmd_line: str) -> str:
        """Executes a CLI command and returns text output."""
        cmd = cmd_line.strip()
        if not cmd:
            return ""

        node = self.engine.nodes.get(self.node_name)
        if not node:
            return f"% Error: node '{self.node_name}' not found."

        # Navigation & exit
        if cmd in ("exit", "quit"):
            if self.prompt_mode in ("route_map", "router_bgp"):
                self.prompt_mode = "conf_t"
                self.active_context = {}
                return f"{self.node_name}(config)#"
            elif self.prompt_mode == "conf_t":
                self.prompt_mode = "exec"
                self.active_context = {}
                return f"{self.node_name}#"
            return ""

        if cmd == "end":
            self.prompt_mode = "exec"
            self.active_context = {}
            return f"{self.node_name}#"

        # Mode switches
        if cmd in ("configure terminal", "conf t"):
            self.prompt_mode = "conf_t"
            return f"{self.node_name}(config)#"

        # Allow directly running config commands even if in exec mode for convenience
        effective_mode = self.prompt_mode
        if effective_mode == "exec" and any(cmd.lower().startswith(pfx) for pfx in ("route-map", "router bgp", "rpki", "flowspec", "ip igmp", "ip pim", "gpon")):
            effective_mode = "conf_t"

        if effective_mode == "conf_t":
            m_bgp = re.match(r"^router\s+bgp\s+(\d+)$", cmd, re.IGNORECASE)
            if m_bgp:
                asn = int(m_bgp.group(1))
                self.prompt_mode = "router_bgp"
                self.active_context = {"asn": asn}
                node["config"].setdefault("bgp", {})["asn"] = asn
                return f"{self.node_name}(config-router)#"

            m_rm = re.match(r"^route-map\s+([a-zA-Z0-9_\-]+)\s+(permit|deny)\s+(\d+)$", cmd, re.IGNORECASE)
            if m_rm:
                rm_name, action, seq = m_rm.group(1), m_rm.group(2).lower(), int(m_rm.group(3))
                self.prompt_mode = "route_map"
                self.active_context = {"route_map": rm_name, "action": action, "seq": seq}
                node.setdefault("route_maps", {}).setdefault(rm_name, [])
                return f"{self.node_name}(config-route-map)#"

            # RPKI enable/disable
            if cmd.lower() in ("rpki enable", "rpki validation", "rpki rov enable"):
                node["rpki_enabled"] = True
                self.engine.propagate_flows()
                return "% RPKI Route Origin Validation (ROV) successfully enabled."

            if cmd.lower() in ("rpki disable", "no rpki enable"):
                node["rpki_enabled"] = False
                self.engine.propagate_flows()
                return "% RPKI Route Origin Validation disabled."

            # Multicast / GPON commands
            if cmd.lower() in ("ip igmp snooping", "igmp snooping"):
                node["igmp_snooping"] = True
                self.engine.propagate_flows()
                return "% IGMP Snooping enabled on distribution fabric."

            m_pim = re.match(r"^ip\s+pim\s+rp-address\s+([0-9\.]+)", cmd, re.IGNORECASE)
            if m_pim:
                rp_ip = m_pim.group(1)
                node["pim_rp"] = rp_ip
                node["pim_enabled"] = True
                self.engine.propagate_flows()
                return f"% PIM-SM Rendezvous Point (RP) configured: {rp_ip}"

            # GPON DBA profile
            m_dba = re.match(r"^gpon\s+dba-profile\s+(\w+)\s+cir\s+(\d+)\s+pir\s+(\d+)", cmd, re.IGNORECASE)
            if m_dba:
                pname, cir, pir = m_dba.group(1), int(m_dba.group(2)), int(m_dba.group(3))
                node.setdefault("dba_profiles", {})[pname] = {"cir_mbps": cir, "pir_mbps": pir}
                self.engine.propagate_flows()
                return f"% GPON DBA Profile '{pname}' configured with CIR={cir}Mbps, PIR={pir}Mbps"

            # BGP Flowspec rule
            if cmd.lower().startswith("flowspec"):
                # e.g. flowspec drop udp dest 195.158.5.50
                node.setdefault("flowspec_rules", []).append(cmd)
                self.engine.propagate_flows()
                return f"% BGP Flowspec rule applied: {cmd}"

        # In Router BGP or Config mode
        if self.prompt_mode == "router_bgp" or effective_mode == "conf_t":
            m_nb_rm = re.match(r"^neighbor\s+([0-9\.]+)\s+route-map\s+([a-zA-Z0-9_\-]+)\s+(in|out)$", cmd, re.IGNORECASE)
            if m_nb_rm:
                nb_ip, rm_name, direction = m_nb_rm.group(1), m_nb_rm.group(2), m_nb_rm.group(3).lower()
                bgp_cfg = node["config"].setdefault("bgp", {})
                neighbors = bgp_cfg.setdefault("neighbors", [])
                for nb in neighbors:
                    if nb.get("ip") == nb_ip:
                        nb[f"route_map_{direction}"] = rm_name
                        break
                else:
                    neighbors.append({"ip": nb_ip, f"route_map_{direction}": rm_name})
                self.engine.propagate_flows()
                return f"% Applied route-map '{rm_name}' {direction} to neighbor {nb_ip}"

            m_nb_comm = re.match(r"^neighbor\s+([0-9\.]+)\s+send-community", cmd, re.IGNORECASE)
            if m_nb_comm:
                return "% BGP send-community enabled for neighbor."

            # Network announcement (e.g. RTBH announcement 195.158.5.50/32)
            m_net = re.match(r"^network\s+([0-9\.\/]+)(?:\s+community\s+([0-9\:]+|blackhole))?", cmd, re.IGNORECASE)
            if m_net:
                pfx = m_net.group(1)
                comm = m_net.group(2)
                bgp_cfg = node["config"].setdefault("bgp", {})
                nets = bgp_cfg.setdefault("networks", [])
                if pfx not in nets:
                    nets.append(pfx)
                if comm:
                    node.setdefault("community_announcements", {})[pfx] = comm
                self.engine.propagate_flows()
                return f"% BGP network {pfx} announced" + (f" with community {comm}" if comm else "")

        # In Route Map mode
        if self.prompt_mode == "route_map":
            rm_name = self.active_context["route_map"]
            seq = self.active_context["seq"]
            action = self.active_context["action"]

            # set local-preference <val>
            m_lp = re.match(r"^set\s+local-preference\s+(\d+)$", cmd, re.IGNORECASE)
            if m_lp:
                lp_val = int(m_lp.group(1))
                entry = {"seq": seq, "action": action, "set_local_pref": lp_val}
                node.setdefault("route_maps", {}).setdefault(rm_name, []).append(entry)
                self.engine.propagate_flows()
                return f"% Route-map {rm_name} seq {seq}: set local-preference {lp_val}"

            # set as-path prepend <asn> ...
            m_prep = re.match(r"^set\s+as-path\s+prepend\s+([0-9\s]+)$", cmd, re.IGNORECASE)
            if m_prep:
                asns = [int(x) for x in m_prep.group(1).split()]
                entry = {"seq": seq, "action": action, "as_prepend": asns}
                node.setdefault("route_maps", {}).setdefault(rm_name, []).append(entry)
                self.engine.propagate_flows()
                return f"% Route-map {rm_name} seq {seq}: set as-path prepend {asns}"

            # set community <community>
            m_comm = re.match(r"^set\s+community\s+([0-9\:]+|blackhole|no-export)", cmd, re.IGNORECASE)
            if m_comm:
                comm_val = m_comm.group(1)
                entry = {"seq": seq, "action": action, "set_community": comm_val}
                node.setdefault("route_maps", {}).setdefault(rm_name, []).append(entry)
                self.engine.propagate_flows()
                return f"% Route-map {rm_name} seq {seq}: set community {comm_val}"

        # ─── SHOW COMMANDS (EXEC) ───
        if cmd in ("show ip bgp summary", "show bgp summary"):
            return self._show_bgp_summary(node)

        if cmd in ("show ip bgp", "show bgp"):
            return self._show_ip_bgp(node)

        if cmd.startswith("show ip bgp ") or cmd.startswith("show bgp "):
            prefix = cmd.split()[-1]
            return self._show_ip_bgp_prefix(node, prefix)

        if cmd in ("show ip route", "show ip route bgp"):
            return self._show_ip_route(node)

        if cmd in ("show interface", "show interfaces", "show ip int brief"):
            return self._show_interfaces(node)

        if cmd in ("show running-config", "show run"):
            return self._show_running_config(node)

        if cmd in ("show rpki cache", "show rpki"):
            return self._show_rpki_cache(node)

        if cmd.startswith("ping "):
            target = cmd.split()[1]
            return self._exec_ping(target)

        if cmd.startswith("traceroute "):
            target = cmd.split()[1]
            return self._exec_traceroute(target)

        return f"% Unknown command: '{cmd}'"

    def _show_bgp_summary(self, node: Dict[str, Any]) -> str:
        bgp = node.get("config", {}).get("bgp", {})
        asn = bgp.get("asn", 65000)
        rid = bgp.get("router_id", "1.1.1.1")
        neighbors = bgp.get("neighbors", [])

        lines = [
            f"BGP router identifier {rid}, local AS number {asn} vrf-id 0",
            f"BGP table version 42",
            f"RIB entries 64, using 12 KiB of memory",
            f"Peers {len(neighbors)}, using 24 KiB of memory",
            "",
            "Neighbor        V         AS   MsgRcvd   MsgSent   TblVer  InQ OutQ  Up/Down State/PfxRcd",
        ]
        for nb in neighbors:
            ip = nb.get("ip", "0.0.0.0")
            remote_as = nb.get("remote_as", 65000)
            lines.append(f"{ip:<15} 4 {remote_as:>10}       424       420        0    0    0 04:12:35        8")
        return "\n".join(lines)

    def _show_ip_bgp(self, node: Dict[str, Any]) -> str:
        bgp = node.get("config", {}).get("bgp", {})
        asn = bgp.get("asn", 65000)
        rid = bgp.get("router_id", "1.1.1.1")
        lines = [
            f"BGP table version is 42, local router ID is {rid}, vrf id 0",
            "Status codes: s suppressed, d damped, h history, * valid, > best, = multipath",
            "Origin codes: i - IGP, e - EGP, ? - incomplete",
            "RPKI validation codes: V valid, I invalid, N not found",
            "",
            f"   Network          Next Hop            Metric LocPrf Weight Path",
        ]
        # Generate BGP entries from scale engine active routes
        for prefix, route in self.engine.routes.items():
            nh = route.get("next_hop", "0.0.0.0")
            lp = route.get("local_pref", 100)
            as_path_str = " ".join(str(a) for a in route.get("as_path", [asn])) + " i"
            rpki_mark = "V" if route.get("rpki_valid", True) else "I"
            lines.append(f"*> {rpki_mark} {prefix:<16} {nh:<18}    0    {lp:>4}      0 {as_path_str}")
        return "\n".join(lines)

    def _show_ip_bgp_prefix(self, node: Dict[str, Any], prefix: str) -> str:
        route = self.engine.routes.get(prefix)
        if not route:
            return f"% Network not in table: {prefix}"
        nh = route.get("next_hop", "0.0.0.0")
        as_path = " ".join(str(a) for a in route.get("as_path", []))
        rpki_status = "Valid" if route.get("rpki_valid", True) else "INVALID (Unauthorized AS Origin)"
        return (
            f"BGP routing table entry for {prefix}\n"
            f"  Paths: (1 available, best #1, table default)\n"
            f"    {as_path}\n"
            f"      {nh} from {nh} ({nh})\n"
            f"      Origin IGP, metric 0, localpref {route.get('local_pref', 100)}, valid, external, best\n"
            f"      RPKI State: {rpki_status}\n"
            f"      Last update: Mon Nov 13 18:20:00 2026"
        )

    def _show_ip_route(self, node: Dict[str, Any]) -> str:
        lines = [
            "Codes: K - kernel route, C - connected, S - static, R - RIP, O - OSPF,",
            "       I - IS-IS, B - BGP, E - EIGRP, N - NHRP, T - Table, v - VNC",
            "",
            "Gateway of last resort is not set",
            "",
        ]
        for ifn, ifcfg in node.get("config", {}).get("interfaces", {}).items():
            ip = ifcfg.get("ip")
            if ip and "/" in ip:
                net = str(ipaddress.ip_network(ip, strict=False))
                lines.append(f"C>* {net} is directly connected, {ifn}")
        for pfx, rt in self.engine.routes.items():
            lines.append(f"B>* {pfx} [{rt.get('admin_dist', 20)}/0] via {rt.get('next_hop', '0.0.0.0')}, eth1")
        return "\n".join(lines)

    def _show_interfaces(self, node: Dict[str, Any]) -> str:
        lines = ["Interface       Status      IP Address        Speed/Duplex", "-" * 56]
        for ifn, ifcfg in node.get("config", {}).get("interfaces", {}).items():
            ip = ifcfg.get("ip", "unassigned")
            lines.append(f"{ifn:<15} up          {ip:<17} 10G/Full")
        return "\n".join(lines)

    def _show_running_config(self, node: Dict[str, Any]) -> str:
        lines = ["Current configuration:", "!"]
        lines.append(f"hostname {self.node_name}")
        if node.get("rpki_enabled"):
            lines.append("rpki")
            lines.append(" rpki polling_period 300")
            lines.append(" rpki cache 195.158.0.250 3323 preference 1")
            lines.append("!")
        bgp = node.get("config", {}).get("bgp", {})
        if bgp:
            lines.append(f"router bgp {bgp.get('asn', 65000)}")
            lines.append(f" bgp router-id {bgp.get('router_id', '1.1.1.1')}")
            for nb in bgp.get("neighbors", []):
                ip = nb.get("ip")
                lines.append(f" neighbor {ip} remote-as {nb.get('remote_as')}")
                if nb.get("route_map_in"):
                    lines.append(f" neighbor {ip} route-map {nb['route_map_in']} in")
                if nb.get("route_map_out"):
                    lines.append(f" neighbor {ip} route-map {nb['route_map_out']} out")
            lines.append("!")
        for rm_name, rules in node.get("route_maps", {}).items():
            for r in rules:
                lines.append(f"route-map {rm_name} {r.get('action', 'permit')} {r.get('seq', 10)}")
                if "set_local_pref" in r:
                    lines.append(f" set local-preference {r['set_local_pref']}")
                if "as_prepend" in r:
                    lines.append(f" set as-path prepend {' '.join(str(a) for a in r['as_prepend'])}")
                if "set_community" in r:
                    lines.append(f" set community {r['set_community']}")
            lines.append("!")
        return "\n".join(lines)

    def _show_rpki_cache(self, node: Dict[str, Any]) -> str:
        lines = [
            "RPKI Cache Server: 195.158.0.250:3323 (Status: CONNECTED)",
            f"ROV Validation: {'ENABLED' if node.get('rpki_enabled') else 'DISABLED'}",
            "",
            "Prefix                  ASN       Max-Length  Status",
            "----------------------  --------  ----------  --------",
            "84.54.64.0/20           28513             24  VALID",
            "195.158.0.0/20          28513             24  VALID",
            "178.218.0.0/20          43197             24  VALID",
            "195.158.5.0/24          64999             24  INVALID (Unauthorized ASN)",
        ]
        return "\n".join(lines)

    def _exec_ping(self, target: str) -> str:
        # Find path in scale engine
        res = self.engine.test_connectivity(self.node_name, target)
        if res.get("reachable"):
            rtt = res.get("rtt_ms", 1.0)
            return (
                f"PING {target} 56(84) bytes of data.\n"
                f"64 bytes from {target}: icmp_seq=1 ttl=58 time={rtt:.2f} ms\n"
                f"64 bytes from {target}: icmp_seq=2 ttl=58 time={rtt:.2f} ms\n"
                f"64 bytes from {target}: icmp_seq=3 ttl=58 time={rtt:.2f} ms\n"
                f"\n--- {target} ping statistics ---\n"
                f"3 packets transmitted, 3 received, 0% packet loss, time 2002ms\n"
                f"rtt min/avg/max/mdev = {rtt:.2f}/{rtt:.2f}/{rtt:.2f}/0.04 ms"
            )
        return (
            f"PING {target} 56(84) bytes of data.\n"
            f"From {self.node_name} icmp_seq=1 Destination Host Unreachable\n"
            f"From {self.node_name} icmp_seq=2 Destination Host Unreachable\n"
            f"\n--- {target} ping statistics ---\n"
            f"3 packets transmitted, 0 received, 100% packet loss"
        )

    def _exec_traceroute(self, target: str) -> str:
        res = self.engine.test_connectivity(self.node_name, target)
        path = res.get("path", [self.node_name, target])
        lines = [f"traceroute to {target}, 30 hops max, 60 byte packets"]
        cum_rtt = 0.5
        for idx, hop in enumerate(path):
            cum_rtt += 1.2
            lines.append(f" {idx+1:<2}  {hop} ({hop})  {cum_rtt:.2f} ms  {cum_rtt+0.1:.2f} ms  {cum_rtt-0.1:.2f} ms")
        return "\n".join(lines)


# ─────────────────────────────────────────────────────────────────────────────
# SCALE ENGINE
# ─────────────────────────────────────────────────────────────────────────────

class ScaleEngine:
    """High-performance scale engine simulating 50 to 500+ nodes and real-time flows."""

    def __init__(self):
        self.project: Dict[str, Any] = {}
        self.nodes: Dict[str, Dict[str, Any]] = {}
        self.links: Dict[str, LinkState] = {}
        self.flows: Dict[str, Flow] = {}
        self.routes: Dict[str, Dict[str, Any]] = {}
        self.adjacency: Dict[str, List[Tuple[str, str, float]]] = {}  # node -> [(peer, link_id, delay)]
        self.cli_sessions: Dict[str, VirtualCLISession] = {}

    def load_topology(self, project: Dict[str, Any]):
        """Initializes topology graph and link state matrix from project dict."""
        self.project = copy.deepcopy(project)
        self.nodes = copy.deepcopy(project.get("devices") or {})
        self.links.clear()
        self.flows.clear()
        self.adjacency.clear()
        self.cli_sessions.clear()

        # Parse links
        for lid, l in (project.get("links") or {}).items():
            da = l.get("a", {}).get("dev")
            db = l.get("b", {}).get("dev")
            params = l.get("params") or {}
            cap = float(params.get("capacity_gbps", params.get("bw", 10000) / 100.0))
            if cap < 1.0:
                cap = 10.0

            # Parse delay (e.g. "1ms", "33ms")
            dly_str = str(params.get("delay", "1ms")).lower()
            m = re.match(r"^(\d+(?:\.\d+)?)\s*(ms|us|s)?", dly_str)
            if m:
                val = float(m.group(1))
                unit = m.group(2) or "ms"
                base_delay = val if unit == "ms" else (val / 1000.0 if unit == "us" else val * 1000.0)
            else:
                base_delay = 1.0

            ls = LinkState(
                link_id=lid,
                dev_a=da,
                dev_b=db,
                capacity_gbps=cap,
                base_delay_ms=base_delay,
                medium=params.get("medium", "wire"),
                label=params.get("label", ""),
                system_id=params.get("system_id"),
            )
            ls.up = l.get("up", True) is not False
            self.links[lid] = ls

        self._rebuild_adjacency()
        self._initialize_default_routes()
        self.propagate_flows()

    def _rebuild_adjacency(self):
        """Constructs graph adjacency list for path calculation."""
        self.adjacency = {n: [] for n in self.nodes}
        for lid, lk in self.links.items():
            if not lk.up:
                continue
            if lk.dev_a in self.adjacency and lk.dev_b in self.adjacency:
                self.adjacency[lk.dev_a].append((lk.dev_b, lid, lk.base_delay_ms))
                self.adjacency[lk.dev_b].append((lk.dev_a, lid, lk.base_delay_ms))

    def _initialize_default_routes(self):
        """Builds default authentic BGP prefixes for topology."""
        self.routes = {
            "84.54.64.0/20":  {"next_hop": "195.158.0.1", "origin_as": 28513, "as_path": [28513], "local_pref": 100, "rpki_valid": True},
            "217.29.112.0/20": {"next_hop": "195.158.0.2", "origin_as": 28910, "as_path": [28910], "local_pref": 100, "rpki_valid": True},
            "195.158.0.0/20":  {"next_hop": "195.158.0.1", "origin_as": 28513, "as_path": [28513], "local_pref": 100, "rpki_valid": True},
            "178.218.0.0/20":  {"next_hop": "195.158.0.5", "origin_as": 43197, "as_path": [43197], "local_pref": 100, "rpki_valid": True},
            "1.1.1.1/32":      {"next_hop": "195.158.0.254", "origin_as": 13335, "as_path": [13335], "local_pref": 100, "rpki_valid": True},
            "8.8.8.8/32":      {"next_hop": "80.81.192.1", "origin_as": 15169, "as_path": [15169], "local_pref": 100, "rpki_valid": True},
        }

    def attach_cli(self, node_name: str) -> VirtualCLISession:
        """Attaches or returns a virtual CLI / vtysh session to ANY router."""
        if node_name not in self.cli_sessions:
            self.cli_sessions[node_name] = VirtualCLISession(node_name, self)
        return self.cli_sessions[node_name]

    def set_link_status(self, link_id: str, up: bool) -> bool:
        """Toggles link up/down state and recalculates flow propagation."""
        if link_id not in self.links:
            return False
        self.links[link_id].up = up
        self._rebuild_adjacency()
        self.propagate_flows()
        return True

    def cut_cable(self, cable_identifier: str, cut: bool = True) -> Optional[LinkState]:
        """Cuts or restores a specific submarine/terrestrial optical cable."""
        target = None
        cid_clean = cable_identifier.lower().replace("-", "").replace("_", "")
        for lid, lk in self.links.items():
            lid_c = lid.lower().replace("-", "").replace("_", "")
            lbl_c = lk.label.lower().replace("-", "").replace("_", "")
            sys_c = (lk.system_id or "").lower().replace("-", "").replace("_", "")
            if cid_clean in (sys_c, lid_c) or cid_clean in lbl_c:
                target = lk
                break
            # Common abbreviations
            if cid_clean in ("smw5", "seamewe5") and "sea" in lbl_c and "5" in lbl_c:
                target = lk
                break
            if cid_clean in ("aae1", "aae") and "aae" in lbl_c:
                target = lk
                break
            if cid_clean in ("tat14", "tat") and "tat" in lbl_c:
                target = lk
                break
        if target:
            target.up = not cut
            self._rebuild_adjacency()
            self.propagate_flows()
            return target
        return None

    def add_flow(
        self,
        src: str,
        dst: str,
        rate_gbps: float,
        proto: str = "TCP",
        dport: int = 443,
        is_attack: bool = False,
        flow_id: Optional[str] = None,
    ) -> Flow:
        """Adds a traffic flow and updates the propagation matrix."""
        fid = flow_id or f"flow_{len(self.flows) + 1:04d}"
        flow = Flow(fid, src, dst, rate_gbps, proto=proto, dport=dport, is_attack=is_attack)
        self.flows[fid] = flow
        self.propagate_flows()
        return flow

    def remove_flow(self, flow_id: str) -> bool:
        """Removes an active flow."""
        if flow_id in self.flows:
            del self.flows[flow_id]
            self.propagate_flows()
            return True
        return False

    def clear_flows(self):
        """Clears all traffic flows."""
        self.flows.clear()
        self.propagate_flows()

    def _resolve_node(self, target: str) -> Optional[str]:
        """Resolves a node name or IP address to a topological node name."""
        if target in self.nodes:
            return target
        clean_target = target.split("/")[0]
        # Search direct interface IPs
        for n_name, n_obj in self.nodes.items():
            for ifcfg in n_obj.get("config", {}).get("interfaces", {}).values():
                ip = ifcfg.get("ip", "")
                if ip:
                    if ip.split("/")[0] == clean_target:
                        return n_name
                    try:
                        if ipaddress.ip_address(clean_target) in ipaddress.ip_network(ip, strict=False):
                            return n_name
                    except ValueError:
                        pass
        # Search route table prefixes
        for pfx, rt in self.routes.items():
            try:
                if ipaddress.ip_address(clean_target) in ipaddress.ip_network(pfx, strict=False):
                    nh = rt.get("next_hop")
                    for n_name, n_obj in self.nodes.items():
                        for ifcfg in n_obj.get("config", {}).get("interfaces", {}).values():
                            if ifcfg.get("ip", "").split("/")[0] == nh:
                                return n_name
            except ValueError:
                pass
        return None

    def find_path(self, src: str, dst: str) -> Tuple[List[str], List[str], float]:
        """Calculates shortest reachable path using Dijkstra with BGP policy weights."""
        src_node = self._resolve_node(src) or src
        dst_node = self._resolve_node(dst) or dst

        if src_node not in self.adjacency or dst_node not in self.adjacency:
            return [], [], 999.0

        import heapq
        dist: Dict[str, float] = {n: float("inf") for n in self.nodes}
        dist[src_node] = 0.0
        prev_node: Dict[str, Optional[str]] = {n: None for n in self.nodes}
        prev_link: Dict[str, Optional[str]] = {n: None for n in self.nodes}

        pq = [(0.0, src_node)]
        while pq:
            d, u = heapq.heappop(pq)
            if d > dist[u]:
                continue
            if u == dst_node:
                break

            for v, lid, link_dly in self.adjacency.get(u, []):
                # Weight = delay + congestion penalty + BGP policy weight
                link_obj = self.links[lid]
                weight = link_dly

                # BGP policy evaluation on egress node
                u_node = self.nodes.get(u, {})
                for rm_rules in u_node.get("route_maps", {}).values():
                    for rule in rm_rules:
                        # High local-pref reduces Dijkstra cost (preferred egress)
                        lp = rule.get("set_local_pref")
                        if lp and lp >= 200:
                            weight = max(0.1, weight * 0.5)
                        # Prepend increases Dijkstra cost
                        pre = rule.get("as_prepend")
                        if pre:
                            weight += len(pre) * 15.0

                new_d = d + weight
                if new_d < dist[v]:
                    dist[v] = new_d
                    prev_node[v] = u
                    prev_link[v] = lid
                    heapq.heappush(pq, (new_d, v))

        if dist[dst_node] == float("inf"):
            return [], [], 999.0

        # Reconstruct path
        node_path: List[str] = []
        link_path: List[str] = []
        curr = dst_node
        while curr:
            node_path.append(curr)
            l = prev_link[curr]
            if l:
                link_path.append(l)
            curr = prev_node[curr]

        node_path.reverse()
        link_path.reverse()
        return node_path, link_path, dist[dst_node]

    def test_connectivity(self, src: str, dst: str) -> Dict[str, Any]:
        """Checks connectivity, path, and end-to-end RTT between two devices."""
        node_path, link_path, _cost = self.find_path(src, dst)
        if not node_path:
            return {"reachable": False, "path": [], "links": [], "rtt_ms": 999.0}

        rtt_sum = 0.0
        for lid in link_path:
            lk = self.links.get(lid)
            if lk:
                rtt_sum += lk.effective_rtt_ms
        return {
            "reachable": True,
            "path": node_path,
            "links": link_path,
            "rtt_ms": round(rtt_sum, 2),
        }

    def propagate_flows(self):
        """Executes full traffic matrix propagation:

        evaluates paths, applies defenses (RPKI, RTBH, Flowspec), updates link loads.
        """
        # Reset all link loads
        for lk in self.links.values():
            lk.load_gbps = 0.0
            lk.flows.clear()

        # Propagate each flow
        for flow in self.flows.values():
            if not flow.active:
                continue

            # 1. RPKI Validation Defense Check
            target_route = self.routes.get(flow.dst)
            if target_route and not target_route.get("rpki_valid", True):
                # Check if border routers have RPKI enabled
                src_node = self.nodes.get(flow.src, {})
                if src_node.get("rpki_enabled", False):
                    flow.dropped = True
                    flow.drop_reason = "RPKI ROV INVALID Route Rejected"
                    flow.path = []
                    continue

            # 2. BGP RTBH & Flowspec Defense Check
            dropped_by_defense = False
            for node_name in (flow.src, flow.dst):
                n_obj = self.nodes.get(node_name, {})
                # RTBH Community 65535:666
                comm_ann = n_obj.get("community_announcements", {})
                target_comm = comm_ann.get(flow.dst) or comm_ann.get(f"{flow.dst}/32")
                if target_comm in ("65535:666", "blackhole"):
                    flow.dropped = True
                    flow.drop_reason = "BGP RTBH Drop (Community 65535:666)"
                    flow.path = []
                    dropped_by_defense = True
                    break

                # Flowspec match
                for fs_rule in n_obj.get("flowspec_rules", []):
                    fs_lower = fs_rule.lower()
                    if flow.is_attack or (flow.proto.lower() in fs_lower and str(flow.dport) in fs_lower):
                        flow.dropped = True
                        flow.drop_reason = f"BGP Flowspec Rate-Limit (Rule: {fs_rule})"
                        flow.path = []
                        dropped_by_defense = True
                        break
            if dropped_by_defense:
                continue

            # 3. Multicast IPTV replication optimization
            if flow.dst.startswith("239.") or "iptv" in flow.flow_id.lower():
                # Check if IGMP Snooping & PIM-SM enabled
                bng_pim = any(n.get("pim_enabled") for n in self.nodes.values())
                olt_snoop = any(n.get("igmp_snooping") for n in self.nodes.values())
                if bng_pim and olt_snoop:
                    # Efficient single stream replication on core/uplinks
                    flow.rate_gbps = min(flow.rate_gbps, 0.05)  # 50 Mbps single multicast stream

            # 4. Resolve path
            node_path, link_path, _ = self.find_path(flow.src, flow.dst)
            if not node_path or not link_path:
                flow.dropped = True
                flow.drop_reason = "No Reachable Path (Link Down / Unreachable)"
                flow.path = []
                flow.rtt_ms = 999.0
                continue

            flow.dropped = False
            flow.drop_reason = None
            flow.path = node_path

            # Accumulate load on traversed links
            tot_rtt = 0.0
            for lid in link_path:
                lk = self.links[lid]
                lk.load_gbps += flow.rate_gbps
                lk.flows.append(flow.flow_id)
                tot_rtt += lk.effective_rtt_ms
            flow.rtt_ms = round(tot_rtt, 2)

        # Update all link congestion and drop metrics
        for lk in self.links.values():
            lk.update_metrics()

    def get_telemetry(self) -> Dict[str, Any]:
        """Returns real-time link matrix and traffic telemetry for monitoring."""
        tot_capacity = sum(lk.capacity_gbps for lk in self.links.values())
        tot_load = sum(lk.load_gbps for lk in self.links.values())
        tot_drops = sum(lk.drop_gbps for lk in self.links.values())
        max_util = max((lk.utilization_pct for lk in self.links.values()), default=0.0)
        avg_rtt = (
            sum(lk.effective_rtt_ms for lk in self.links.values()) / max(1, len(self.links))
        )

        congested_links = [
            lk.to_dict() for lk in self.links.values() if lk.utilization_pct >= 80.0
        ]

        return {
            "summary": {
                "total_nodes": len(self.nodes),
                "total_links": len(self.links),
                "active_flows": len(self.flows),
                "total_capacity_gbps": round(tot_capacity, 1),
                "total_traffic_gbps": round(tot_load, 2),
                "total_drops_gbps": round(tot_drops, 2),
                "max_link_utilization_pct": max_util,
                "avg_link_rtt_ms": round(avg_rtt, 2),
                "congested_link_count": len(congested_links),
                "network_health": "DEGRADED" if tot_drops > 0.5 else "OPTIMAL",
            },
            "congested_links": congested_links,
            "links": [lk.to_dict() for lk in self.links.values()],
            "flows": [f.to_dict() for f in self.flows.values()],
        }


# Global singleton scale engine instance
scale_engine = ScaleEngine()
