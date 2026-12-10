"""Routing Information Base (RIB) / Forwarding Information Base (FIB) &
Longest Prefix Match (LPM) Engine for NetLab.

Implements:
1. get_device_routes(project, driver, dev_name) -> list[dict]
   - Unified routing table extractor from FRR (vtysh JSON / text) and DemoDriver
   - Protocol classification (Connected, Static, OSPF, BGP, ISIS, RIP, Kernel)
   - Standard Administrative Distance (AD) and metric mapping
   - ECMP multipath consolidation

2. solve_lpm(routes, target_ip) -> dict
   - Longest Prefix Match (LPM) evaluation algorithm
   - Bit-by-bit prefix matching and binary visualization
   - Hierarchical tie-breaking: Prefix Length -> Administrative Distance -> Metric
   - Multi-path (ECMP) detection and detailed forwarding action
"""

from __future__ import annotations

import ipaddress
import json
import re
import shlex
import shutil
import subprocess
from typing import Any, Dict, List, Optional, Tuple, Union


# Standard Administrative Distance (AD) values per RFC and Cisco/FRR conventions
PROTOCOL_AD: Dict[str, int] = {
    "connected": 0,
    "direct": 0,
    "kernel": 0,
    "static": 1,
    "ebgp": 20,
    "bgp": 20,
    "eigrp_internal": 90,
    "igrp": 100,
    "ospf": 110,
    "ospfv3": 110,
    "ospf6": 110,
    "isis": 115,
    "rip": 120,
    "ripng": 120,
    "eigrp_external": 170,
    "ibgp": 200,
    "unknown": 255,
}

# Standard short codes for routing table display
PROTOCOL_CODES: Dict[str, str] = {
    "connected": "C",
    "direct": "C",
    "kernel": "K",
    "static": "S",
    "ebgp": "B",
    "bgp": "B",
    "ibgp": "B",
    "ospf": "O",
    "ospfv3": "O",
    "ospf6": "O",
    "isis": "I",
    "rip": "R",
    "ripng": "R",
    "unknown": "U",
}


def _ip_to_bin_str(ip_obj: Union[ipaddress.IPv4Address, ipaddress.IPv6Address]) -> str:
    """Returns canonical binary string representation with octet/hextet separators."""
    if ip_obj.version == 4:
        raw_int = int(ip_obj)
        b32 = f"{raw_int:032b}"
        return f"{b32[0:8]}.{b32[8:16]}.{b32[16:24]}.{b32[24:32]}"
    else:
        raw_int = int(ip_obj)
        b128 = f"{raw_int:0128b}"
        chunks = [b128[i : i + 16] for i in range(0, 128, 16)]
        return ":".join(chunks)


def _ip_to_compact_bin(ip_obj: Union[ipaddress.IPv4Address, ipaddress.IPv6Address]) -> str:
    """Returns pure binary string without dots or colons."""
    if ip_obj.version == 4:
        return f"{int(ip_obj):032b}"
    return f"{int(ip_obj):0128b}"


def parse_frr_json_route(data: Any) -> List[Dict[str, Any]]:
    """Parse FRR 'show ip route json' output into standardized route dictionaries."""
    routes: List[Dict[str, Any]] = []
    if not isinstance(data, dict):
        return routes

    for prefix_key, route_list in data.items():
        if not isinstance(route_list, list):
            continue
        try:
            net = ipaddress.ip_network(prefix_key, strict=False)
        except ValueError:
            continue

        for r_entry in route_list:
            if not isinstance(r_entry, dict):
                continue
            proto_raw = str(r_entry.get("protocol", "unknown")).lower()
            ad = int(r_entry.get("distance", PROTOCOL_AD.get(proto_raw, 110)))
            metric = int(r_entry.get("metric", 0))
            selected = bool(r_entry.get("selected", True))
            installed = bool(r_entry.get("installed", True))

            nexthops_list: List[Dict[str, Any]] = []
            primary_nexthop = None
            primary_interface = None

            for nh in r_entry.get("nexthops", []):
                if not isinstance(nh, dict):
                    continue
                nh_ip = nh.get("ip")
                nh_if = nh.get("interfaceName") or nh.get("interface")
                nh_active = bool(nh.get("active", True))
                nexthops_list.append({
                    "ip": str(nh_ip) if nh_ip else None,
                    "interface": str(nh_if) if nh_if else None,
                    "active": nh_active,
                })
                if nh_active and primary_nexthop is None and nh_ip:
                    primary_nexthop = str(nh_ip)
                if nh_active and primary_interface is None and nh_if:
                    primary_interface = str(nh_if)

            if not primary_interface and nexthops_list:
                primary_interface = nexthops_list[0].get("interface")
            if not primary_nexthop and nexthops_list:
                primary_nexthop = nexthops_list[0].get("ip")

            proto_normalized = proto_raw.replace("d", "")
            code = PROTOCOL_CODES.get(proto_normalized, PROTOCOL_CODES.get(proto_raw, "U"))

            routes.append({
                "prefix": str(net),
                "prefix_len": net.prefixlen,
                "protocol": proto_raw,
                "code": code,
                "ad": ad,
                "metric": metric,
                "nexthop": primary_nexthop,
                "interface": primary_interface,
                "selected": selected,
                "installed": installed,
                "nexthops": nexthops_list if nexthops_list else [{"ip": primary_nexthop, "interface": primary_interface, "active": True}],
                "is_ecmp": len(nexthops_list) > 1,
            })
    return routes


def parse_frr_text_routes(text: str) -> List[Dict[str, Any]]:
    """Fallback text parser for FRR 'show ip route' output."""
    routes: List[Dict[str, Any]] = []
    lines = text.strip().splitlines()

    code_map = {
        "C": "connected",
        "S": "static",
        "O": "ospf",
        "B": "bgp",
        "I": "isis",
        "R": "rip",
        "K": "kernel",
    }

    # Matches lines like:
    # O>* 10.0.2.0/24 [110/20] via 10.0.0.2, r1-eth1, weight 1, 00:05:12
    # C>* 10.0.1.0/24 is directly connected, r1-eth0, 00:05:12
    # S>* 0.0.0.0/0 [1/0] via 192.168.1.1, r1-eth0, weight 1, 00:10:00
    route_regex = re.compile(
        r"^([A-Z])[\*\>\s]{1,4}([0-9a-fA-F\.\:\/]+)\s*(?:\[(\d+)\/(\d+)\])?\s*(?:is directly connected,\s*([\w\.\-]+)|via\s*([0-9a-fA-F\.\:]+)(?:,\s*([\w\.\-]+))?)"
    )

    current_route: Optional[Dict[str, Any]] = None

    for line in lines:
        line_clean = line.strip()
        if not line_clean or line_clean.startswith("Codes:") or line_clean.startswith("VRF"):
            continue

        m = route_regex.match(line_clean)
        if m:
            code_letter, prefix_str, ad_str, metric_str, direct_if, via_ip, via_if = m.groups()
            try:
                net = ipaddress.ip_network(prefix_str, strict=False)
            except ValueError:
                continue

            proto = code_map.get(code_letter, "unknown")
            ad = int(ad_str) if ad_str else PROTOCOL_AD.get(proto, 0 if proto == "connected" else 1)
            metric = int(metric_str) if metric_str else 0
            if direct_if:
                nh = None
                iface = direct_if
            else:
                nh = via_ip
                iface = via_if

            current_route = {
                "prefix": str(net),
                "prefix_len": net.prefixlen,
                "protocol": proto,
                "code": code_letter,
                "ad": ad,
                "metric": metric,
                "nexthop": nh,
                "interface": iface,
                "selected": True,
                "installed": True,
                "nexthops": [{"ip": nh, "interface": iface, "active": True}],
                "is_ecmp": False,
            }
            routes.append(current_route)
        elif current_route and line_clean.startswith("* via"):
            # Secondary ECMP nexthop line:
            #   * via 10.0.0.6, r1-eth2, weight 1
            ecmp_m = re.match(r"^\*\s*via\s*([0-9a-fA-F\.\:]+)(?:,\s*([\w\.\-]+))?", line_clean)
            if ecmp_m:
                nh_ip, nh_if = ecmp_m.groups()
                current_route["nexthops"].append({"ip": nh_ip, "interface": nh_if, "active": True})
                current_route["is_ecmp"] = True

    return routes


def get_device_routes(
    project: Optional[Dict[str, Any]],
    driver: Any,
    dev_name: str,
) -> List[Dict[str, Any]]:
    """Retrieve all routing entries for dev_name in a standardized JSON format.

    Supports:
    1. Real MininetDriver with FRR (vtysh -c 'show ip route json' or text)
    2. Real MininetDriver host namespace (ip -j route show)
    3. DemoDriver / Net instance (driver.routes(dev_name))
    4. Offline project model inspection (connected subnets, static routes, gateway)

    Returns:
        List of standardized route dicts, sorted by IP version, network address, and prefixlen.
    """
    raw_routes: List[Dict[str, Any]] = []

    # Case 1: Driver is running MininetDriver
    if driver is not None and hasattr(driver, "net") and driver.net is not None:
        try:
            node = driver.net.get(dev_name)
            if node:
                def _run_node(argv):
                    mnexec_path = shutil.which("mnexec")
                    pid = getattr(node, "pid", None)
                    if mnexec_path and pid and not isinstance(pid, bool):
                        r = subprocess.run([mnexec_path, "-a", str(pid), *argv],
                                           capture_output=True, text=True, timeout=5.0)
                        return r.stdout or ""
                    return node.cmd(shlex.join(argv) + " 2>/dev/null")

                # First attempt: FRR vtysh JSON
                vtysh_out = _run_node(["vtysh", "-N", dev_name, "-c", "show ip route json"])
                if vtysh_out and vtysh_out.strip().startswith("{"):
                    try:
                        parsed = json.loads(vtysh_out)
                        raw_routes.extend(parse_frr_json_route(parsed))
                    except Exception:
                        pass

                # If no FRR routes found, check if text FRR output exists
                if not raw_routes:
                    vtysh_txt = _run_node(["vtysh", "-N", dev_name, "-c", "show ip route"])
                    if vtysh_txt and ("via" in vtysh_txt or "connected" in vtysh_txt):
                        raw_routes.extend(parse_frr_text_routes(vtysh_txt))

                # If still no routes, node might be a plain Linux Host: parse 'ip -j route show'
                if not raw_routes:
                    ip_out = _run_node(["ip", "-j", "route", "show"])
                    if ip_out and ip_out.strip().startswith("["):
                        try:
                            ip_json = json.loads(ip_out)
                            for item in ip_json:
                                dst = item.get("dst")
                                prefix = "0.0.0.0/0" if dst == "default" else dst
                                if not prefix or "/" not in prefix:
                                    prefix = f"{prefix}/32" if prefix and "." in prefix else prefix
                                if not prefix:
                                    continue
                                net = ipaddress.ip_network(prefix, strict=False)
                                gw = item.get("gateway")
                                dev_if = item.get("dev")
                                proto = item.get("protocol") or ("connected" if not gw else "static")
                                raw_routes.append({
                                    "prefix": str(net),
                                    "prefix_len": net.prefixlen,
                                    "protocol": proto,
                                    "code": PROTOCOL_CODES.get(proto, "K"),
                                    "ad": PROTOCOL_AD.get(proto, 0 if not gw else 1),
                                    "metric": int(item.get("metric", 0)),
                                    "nexthop": gw,
                                    "interface": dev_if,
                                    "selected": True,
                                    "installed": True,
                                    "nexthops": [{"ip": gw, "interface": dev_if, "active": True}],
                                    "is_ecmp": False,
                                })
                        except Exception:
                            pass
        except Exception:
            pass

    # Case 2: Driver is DemoDriver / Net with driver.routes(dev_name)
    if not raw_routes and driver is not None and hasattr(driver, "routes"):
        try:
            demo_tuples = driver.routes(dev_name)
            # Tuple format: (network_obj, via_ip_obj_or_None, ifname_str, proto_str)
            for item in demo_tuples:
                if isinstance(item, (list, tuple)) and len(item) >= 4:
                    net, via, ifn, proto = item[0], item[1], item[2], item[3]
                    net_obj = ipaddress.ip_network(net, strict=False) if not hasattr(net, "prefixlen") else net
                    proto_norm = str(proto).lower()
                    ad = PROTOCOL_AD.get(proto_norm, 110)
                    code = PROTOCOL_CODES.get(proto_norm, "U")
                    nh = str(via) if via else None

                    raw_routes.append({
                        "prefix": str(net_obj),
                        "prefix_len": net_obj.prefixlen,
                        "protocol": proto_norm,
                        "code": code,
                        "ad": ad,
                        "metric": 0,
                        "nexthop": nh,
                        "interface": str(ifn) if ifn else None,
                        "selected": True,
                        "installed": True,
                        "nexthops": [{"ip": nh, "interface": str(ifn) if ifn else None, "active": True}],
                        "is_ecmp": False,
                    })
        except Exception:
            pass

    # Case 3: Offline fallback from project specification
    if not raw_routes and project is not None:
        try:
            from lab.drivers.demo_driver import Net
            net_sim = Net(project)
            demo_tuples = net_sim.routes(dev_name)
            for net, via, ifn, proto in demo_tuples:
                net_obj = ipaddress.ip_network(net, strict=False) if not hasattr(net, "prefixlen") else net
                proto_norm = str(proto).lower()
                ad = PROTOCOL_AD.get(proto_norm, 110)
                nh = str(via) if via else None
                raw_routes.append({
                    "prefix": str(net_obj),
                    "prefix_len": net_obj.prefixlen,
                    "protocol": proto_norm,
                    "code": PROTOCOL_CODES.get(proto_norm, "U"),
                    "ad": ad,
                    "metric": 0,
                    "nexthop": nh,
                    "interface": str(ifn) if ifn else None,
                    "selected": True,
                    "installed": True,
                    "nexthops": [{"ip": nh, "interface": str(ifn) if ifn else None, "active": True}],
                    "is_ecmp": False,
                })
        except Exception:
            # Direct manual parsing from project dictionary
            dev_dict = project.get("devices", {}).get(dev_name, {})
            cfg = dev_dict.get("config") or {}

            # Interface connected subnets
            for if_cfg in cfg.get("interfaces", []):
                ip_str = if_cfg.get("ip")
                if_name = if_cfg.get("name")
                if ip_str:
                    try:
                        iface_obj = ipaddress.ip_interface(ip_str)
                        raw_routes.append({
                            "prefix": str(iface_obj.network),
                            "prefix_len": iface_obj.network.prefixlen,
                            "protocol": "connected",
                            "code": "C",
                            "ad": 0,
                            "metric": 0,
                            "nexthop": None,
                            "interface": if_name,
                            "selected": True,
                            "installed": True,
                            "nexthops": [{"ip": None, "interface": if_name, "active": True}],
                            "is_ecmp": False,
                        })
                    except ValueError:
                        pass

            # Static routes
            for r in cfg.get("routes", []):
                try:
                    p = r.get("prefix")
                    via = r.get("via")
                    if p:
                        net_obj = ipaddress.ip_network(p, strict=False)
                        raw_routes.append({
                            "prefix": str(net_obj),
                            "prefix_len": net_obj.prefixlen,
                            "protocol": "static",
                            "code": "S",
                            "ad": 1,
                            "metric": int(r.get("metric", 0)),
                            "nexthop": via,
                            "interface": r.get("interface"),
                            "selected": True,
                            "installed": True,
                            "nexthops": [{"ip": via, "interface": r.get("interface"), "active": True}],
                            "is_ecmp": False,
                        })
                except ValueError:
                    pass

            # Default Gateway
            gw = cfg.get("gateway")
            if gw:
                try:
                    gw_ip = ipaddress.ip_address(gw)
                    def_net = "0.0.0.0/0" if gw_ip.version == 4 else "::/0"
                    raw_routes.append({
                        "prefix": def_net,
                        "prefix_len": 0,
                        "protocol": "static",
                        "code": "S",
                        "ad": 1,
                        "metric": 0,
                        "nexthop": gw,
                        "interface": None,
                        "selected": True,
                        "installed": True,
                        "nexthops": [{"ip": gw, "interface": None, "active": True}],
                        "is_ecmp": False,
                    })
                except ValueError:
                    pass

    # Consolidate multipath (ECMP) routes with identical prefix, protocol, and metric
    consolidated: Dict[Tuple[str, str, int], Dict[str, Any]] = {}
    for r in raw_routes:
        key = (r["prefix"], r["protocol"], r["ad"])
        if key not in consolidated:
            consolidated[key] = dict(r)
            consolidated[key]["nexthops"] = list(r.get("nexthops", []))
        else:
            # Merge nexthops
            existing_nhs = consolidated[key]["nexthops"]
            for nh in r.get("nexthops", []):
                if nh not in existing_nhs:
                    existing_nhs.append(nh)
            consolidated[key]["is_ecmp"] = len(existing_nhs) > 1

    final_routes = list(consolidated.values())

    # Sort routes: version (4 then 6), network IP, prefix length descending
    def _sort_key(rt: Dict[str, Any]) -> Tuple[int, int, int]:
        try:
            n = ipaddress.ip_network(rt["prefix"], strict=False)
            return (n.version, -n.prefixlen, int(n.network_address))
        except ValueError:
            return (0, 0, 0)

    final_routes.sort(key=_sort_key)
    return final_routes


def solve_lpm(routes: List[Dict[str, Any]], target_ip: str) -> Dict[str, Any]:
    """Longest Prefix Match (LPM) Engine.

    Given a routing table (list of route dicts) and a destination IP:
    1. Validates and parses target IP into binary format.
    2. Identifies all candidate prefixes matching the target IP.
    3. Evaluates candidates using the standard routing decision hierarchy:
       - 1. Longest Prefix Length (LPM)
       - 2. Lowest Administrative Distance (AD)
       - 3. Lowest Metric
    4. Detects ECMP multi-paths when multiple optimal routes/nexthops exist.
    5. Returns step-by-step bit-by-bit explanation and forwarding decision.

    Returns:
        Structured result dict containing:
        - ok: bool
        - target_ip: str
        - target_binary: str (bit-by-bit with separators)
        - action: 'FORWARD' or 'DROP'
        - winner: winning route dict (or None)
        - candidates: list of candidate dicts with bit matching details
        - is_ecmp: bool
        - ecmp_paths: list of candidate nexthops if multipath
        - explanation: human-readable technical summary
        - explanation_uz: Uzbek localized explanation for educational UI
    """
    clean_ip = str(target_ip).strip()
    try:
        target = ipaddress.ip_address(clean_ip)
    except ValueError as err:
        return {
            "ok": False,
            "target_ip": clean_ip,
            "error": f"Noto'g'ri IP manzil formati: '{clean_ip}' ({err})",
            "action": "DROP",
            "winner": None,
            "candidates": [],
        }

    target_bin_compact = _ip_to_compact_bin(target)
    target_bin_formatted = _ip_to_bin_str(target)
    total_bits = 32 if target.version == 4 else 128

    evaluated_candidates: List[Dict[str, Any]] = []

    for r in routes:
        prefix_str = r.get("prefix")
        if not prefix_str:
            continue
        try:
            net = ipaddress.ip_network(prefix_str, strict=False)
        except ValueError:
            continue

        # Version mismatch
        if net.version != target.version:
            continue

        # Check if target is inside network
        if target in net:
            matched_prefix_bits = target_bin_compact[: net.prefixlen]

            # Binary visualization with highlighted match
            if net.prefixlen == 0:
                visual_bits = f"[default] {'0' * total_bits}"
            else:
                matched_part = target_bin_compact[: net.prefixlen]
                host_part = "x" * (total_bits - net.prefixlen)
                visual_bits = f"[{matched_part}]{host_part}"

            ad_val = int(r.get("ad", PROTOCOL_AD.get(str(r.get("protocol", "unknown")).lower(), 110)))
            metric_val = int(r.get("metric", 0))

            cand = {
                "prefix": str(net),
                "prefix_len": net.prefixlen,
                "protocol": str(r.get("protocol", "unknown")),
                "code": r.get("code", PROTOCOL_CODES.get(str(r.get("protocol", "unknown")).lower(), "U")),
                "ad": ad_val,
                "metric": metric_val,
                "nexthop": r.get("nexthop"),
                "interface": r.get("interface"),
                "nexthops": r.get("nexthops", [{"ip": r.get("nexthop"), "interface": r.get("interface"), "active": True}]),
                "matched_bits": net.prefixlen,
                "matching_bits_str": matched_prefix_bits,
                "binary_visualization": visual_bits,
                "status": "candidate",
                "elimination_reason": None,
            }
            evaluated_candidates.append(cand)

    # If no candidate routes found (no default route either)
    if not evaluated_candidates:
        return {
            "ok": True,
            "target_ip": str(target),
            "target_binary": target_bin_formatted,
            "target_version": target.version,
            "action": "DROP",
            "reason": "NO_ROUTE_TO_HOST",
            "explanation": f"Destination {target} matches no route in the routing table (No 0.0.0.0/0 default route). Packet is dropped.",
            "explanation_uz": f"{target} manzili uchun marshrut jadvalida hech qanday mos prefiks topilmadi (Default route yo'q). Paket tashlanadi (DROP).",
            "winner": None,
            "candidates": [],
            "candidate_count": 0,
            "longest_prefix_len": None,
            "is_ecmp": False,
            "ecmp_paths": [],
            "decision_steps": [
                f"1. Kiritilgan IP: {target} (Binary: {target_bin_formatted})",
                "2. Yo'naltirish jadvalida ushbu manzilni qamrab oluvchi prefiks topilmadi.",
                "3. Qaror: DROP (Unreachable).",
            ],
        }

    # Step 1: Longest Prefix Match (LPM) - filter by maximum prefixlen
    max_prefixlen = max(c["prefix_len"] for c in evaluated_candidates)
    step1_candidates: List[Dict[str, Any]] = []

    for c in evaluated_candidates:
        if c["prefix_len"] < max_prefixlen:
            c["status"] = "eliminated"
            c["elimination_reason"] = f"Kaltaroq prefiks (/{c['prefix_len']} < /{max_prefixlen})"
        else:
            step1_candidates.append(c)

    # Step 2: Administrative Distance (AD) tie-breaker
    min_ad = min(c["ad"] for c in step1_candidates)
    step2_candidates: List[Dict[str, Any]] = []

    for c in step1_candidates:
        if c["ad"] > min_ad:
            c["status"] = "eliminated"
            c["elimination_reason"] = f"Yuqoriroq AD qiymati (AD {c['ad']} > {min_ad})"
        else:
            step2_candidates.append(c)

    # Step 3: Metric tie-breaker
    min_metric = min(c["metric"] for c in step2_candidates)
    step3_candidates: List[Dict[str, Any]] = []

    for c in step2_candidates:
        if c["metric"] > min_metric:
            c["status"] = "eliminated"
            c["elimination_reason"] = f"Kattaroq metrika (Metric {c['metric']} > {min_metric})"
        else:
            step3_candidates.append(c)

    # Mark winners
    for c in step3_candidates:
        c["status"] = "winner"

    # Step 4: ECMP / Next-hop aggregation
    all_ecmp_nexthops: List[Dict[str, Any]] = []
    for c in step3_candidates:
        for nh in c.get("nexthops", []):
            if nh not in all_ecmp_nexthops:
                all_ecmp_nexthops.append(nh)

    is_ecmp = len(all_ecmp_nexthops) > 1
    winner = step3_candidates[0]

    # Generate Forwarding Action
    if winner["protocol"] in ("connected", "direct", "kernel") and not winner["nexthop"]:
        forwarding_action = "FORWARD_DIRECT"
        action_desc = f"Lokal segmentga to'g'ridan-to'g'ri uzatish ({winner['interface']} orqali ARP/NDP)"
    elif is_ecmp:
        forwarding_action = "FORWARD_ECMP"
        action_desc = f"ECMP orqali {len(all_ecmp_nexthops)} ta teng yo'ldan biriga L4 5-tuple xesh bilan uzatish"
    else:
        forwarding_action = "FORWARD"
        action_desc = f"Next-hop {winner['nexthop']} ga {winner['interface']} orqali uzatish"

    # Step-by-step decision log
    decision_steps = [
        f"1. Kiritilgan manzil: {target} (Ikkilik ko'rinishi: {target_bin_formatted})",
        f"2. Mos kelgan nomzod marshrutlar: {len(evaluated_candidates)} ta: {', '.join(c['prefix'] for c in evaluated_candidates)}",
        f"3. LPM qoidasi: Eng uzun prefiks /{max_prefixlen} tanlandi ({winner['prefix']}).",
    ]
    if len(step1_candidates) > 1:
        decision_steps.append(
            f"4. Bir nechta /{max_prefixlen} marshrut orasida eng kichik AD ({min_ad}) bo'yicha saralandi."
        )
    if is_ecmp:
        decision_steps.append(
            f"5. ECMP aniqlandi: {len(all_ecmp_nexthops)} ta teng narxli next-hop mavjud."
        )
    decision_steps.append(f"6. Harakat: {forwarding_action} ({action_desc}).")

    explanation_en = (
        f"Target IP {target} matched {len(evaluated_candidates)} candidate routes. "
        f"The Longest Prefix Match winner is {winner['prefix']} with {max_prefixlen} matching bits "
        f"via protocol '{winner['protocol']}' (AD {winner['ad']}, Metric {winner['metric']}). "
        f"Action: {forwarding_action}."
    )

    explanation_uz = (
        f"{target} manzili {len(evaluated_candidates)} ta marshrutga mos keldi. "
        f"LPM (Longest Prefix Match) g'olibi: {winner['prefix']} ({max_prefixlen} bit mos tushdi). "
        f"Protokol: {winner['protocol']} (AD {winner['ad']}, Metrika {winner['metric']}). "
        f"Amal: {action_desc}."
    )

    return {
        "ok": True,
        "target_ip": str(target),
        "target_binary": target_bin_formatted,
        "target_version": target.version,
        "action": forwarding_action,
        "action_description": action_desc,
        "winner": winner,
        "candidates": evaluated_candidates,
        "candidate_count": len(evaluated_candidates),
        "longest_prefix_len": max_prefixlen,
        "is_ecmp": is_ecmp,
        "ecmp_paths": all_ecmp_nexthops,
        "decision_steps": decision_steps,
        "explanation": explanation_en,
        "explanation_uz": explanation_uz,
    }
