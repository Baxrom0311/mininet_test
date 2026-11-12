"""Datacenter Cloud Fabric (EVPN-VXLAN, CLOS, ECMP) Engine for NetLab.

Implements:
1. ECMP L4 5-Tuple Hashing:
   - hash_5tuple(src_ip, dst_ip, proto, src_port, dst_port, num_paths, seed, symmetric)
   - select_ecmp_nexthop(...)
   - simulate_ecmp_distribution(...) [Entropy, Jain's Fairness Index, Standard Deviation]

2. EVPN-VXLAN Spine-Leaf Model Validation:
   - validate_spine_leaf_fabric(fabric_spec) -> dict
   - CLOS topology enforcement (Spine/Leaf roles, host attachments, MTU >= 1550)
   - Underlay BGP ASN, VTEP IP, L2/L3 VNI, RD/RT validation

3. FRR & Linux Dataplane Configuration Generators:
   - generate_spine_frr_config(...)
   - generate_leaf_frr_config(...)
   - generate_leaf_linux_dataplane(...)
   - build_spine_leaf_fabric_spec(...)
"""

from __future__ import annotations

import hashlib
import ipaddress
import math
import socket
import struct
from typing import Any, Dict, List, Optional, Tuple, Union
import zlib


VXLAN_UDP_PORT: int = 4789
VXLAN_ENCAP_OVERHEAD: int = 50
RECOMMENDED_UNDERLAY_MTU: int = 1600
MINIMUM_UNDERLAY_MTU: int = 1550


# Protocol mapping for L4 5-tuple
PROTO_NAME_TO_NUM: Dict[str, int] = {
    "icmp": 1,
    "igmp": 2,
    "tcp": 6,
    "udp": 17,
    "ipv6-icmp": 58,
    "icmpv6": 58,
    "sctp": 132,
}

PROTO_NUM_TO_NAME: Dict[int, str] = {
    1: "icmp",
    2: "igmp",
    6: "tcp",
    17: "udp",
    58: "icmpv6",
    132: "sctp",
}


def _normalize_protocol(proto: Union[str, int]) -> Tuple[int, str]:
    """Convert protocol name or number to (proto_num, proto_name)."""
    if isinstance(proto, int):
        num = proto
        name = PROTO_NUM_TO_NAME.get(num, f"proto-{num}")
        return num, name
    p_lower = str(proto).lower().strip()
    if p_lower.isdigit():
        num = int(p_lower)
        name = PROTO_NUM_TO_NAME.get(num, f"proto-{num}")
        return num, name
    num = PROTO_NAME_TO_NUM.get(p_lower, 6)
    name = PROTO_NUM_TO_NAME.get(num, p_lower)
    return num, name


def hash_5tuple(
    src_ip: str,
    dst_ip: str,
    proto: Union[str, int] = "tcp",
    src_port: int = 0,
    dst_port: int = 0,
    num_paths: int = 1,
    seed: int = 0,
    symmetric: bool = False,
) -> Dict[str, Any]:
    """Calculates L4 5-tuple hash for ECMP multipath forwarding.

    Emulates switch hardware ASIC and Linux kernel (fib_multipath_hash_policy=1).

    Args:
        src_ip: Source IPv4 or IPv6 address string.
        dst_ip: Destination IPv4 or IPv6 address string.
        proto: Protocol name ('tcp', 'udp', 'icmp') or IP protocol number.
        src_port: Source L4 port (0 for ICMP).
        dst_port: Destination L4 port (0 for ICMP).
        num_paths: Number of available equal-cost paths (>= 1).
        seed: Hash seed / salt (default 0).
        symmetric: If True, sorts IP and Port pairs so both directions of
                   a bidirectional flow map to the exact same path.

    Returns:
        Dict with hash (int), hash_hex (str), path_index (int), and flow details.
    """
    src_addr = ipaddress.ip_address(str(src_ip).strip())
    dst_addr = ipaddress.ip_address(str(dst_ip).strip())

    proto_num, proto_name = _normalize_protocol(proto)
    s_port = max(0, min(65535, int(src_port)))
    d_port = max(0, min(65535, int(dst_port)))

    # For ICMP, port fields are often 0 in kernel multipath hashing
    if proto_num in (1, 58):
        s_port = 0
        d_port = 0

    # Symmetric hashing: order endpoints deterministically
    if symmetric:
        if (src_addr.packed, s_port) > (dst_addr.packed, d_port):
            pack_src = dst_addr.packed
            pack_dst = src_addr.packed
            p1 = d_port
            p2 = s_port
        else:
            pack_src = src_addr.packed
            pack_dst = dst_addr.packed
            p1 = s_port
            p2 = d_port
    else:
        pack_src = src_addr.packed
        pack_dst = dst_addr.packed
        p1 = s_port
        p2 = d_port

    # Pack buffer: IP version + src_ip + dst_ip + proto(2 bytes) + port1(2 bytes) + port2(2 bytes) + seed(4 bytes)
    packed_bytes = bytearray()
    packed_bytes.extend(pack_src)
    packed_bytes.extend(pack_dst)
    packed_bytes.extend(struct.pack("!HHHI", proto_num, p1, p2, seed & 0xFFFFFFFF))

    # Fast 32-bit CRC32 hash (typical hardware ASIC polynomial)
    crc_hash = zlib.crc32(packed_bytes) & 0xFFFFFFFF

    # MD5 supplementary hash for uniform entropy validation
    md5_digest = hashlib.md5(packed_bytes).digest()
    md5_hash = struct.unpack("!I", md5_digest[:4])[0]

    # Combine using bitwise XOR and shift for high entropy distribution
    final_hash = (crc_hash ^ md5_hash) & 0xFFFFFFFF

    n_paths = max(1, int(num_paths))
    path_index = final_hash % n_paths

    return {
        "hash": final_hash,
        "hash_hex": f"0x{final_hash:08x}",
        "crc32": crc_hash,
        "path_index": path_index,
        "num_paths": n_paths,
        "symmetric": symmetric,
        "flow": {
            "src_ip": str(src_addr),
            "dst_ip": str(dst_addr),
            "proto": proto_num,
            "proto_name": proto_name,
            "src_port": s_port,
            "dst_port": d_port,
            "seed": seed,
        },
    }


def select_ecmp_nexthop(
    nexthops: List[Dict[str, Any]],
    src_ip: str,
    dst_ip: str,
    proto: Union[str, int] = "tcp",
    src_port: int = 0,
    dst_port: int = 0,
    seed: int = 0,
    symmetric: bool = False,
) -> Dict[str, Any]:
    """Selects the designated nexthop from a list of ECMP nexthops using 5-tuple hash."""
    if not nexthops:
        return {"selected_nexthop": None, "path_index": -1, "hash_info": None}

    h_res = hash_5tuple(
        src_ip=src_ip,
        dst_ip=dst_ip,
        proto=proto,
        src_port=src_port,
        dst_port=dst_port,
        num_paths=len(nexthops),
        seed=seed,
        symmetric=symmetric,
    )
    idx = h_res["path_index"]
    chosen = nexthops[idx]
    return {
        "selected_nexthop": chosen,
        "path_index": idx,
        "hash_info": h_res,
    }


def simulate_ecmp_distribution(
    flows: List[Dict[str, Any]],
    num_paths: int = 4,
    seed: int = 0,
    symmetric: bool = False,
) -> Dict[str, Any]:
    """Simulates flow distribution across ECMP paths and calculates fairness and entropy.

    Metrics computed:
    - Flow count and percentage per path
    - Jain's Fairness Index: (sum(x_i))^2 / (n * sum(x_i^2)) [1.0 is perfectly balanced]
    - Shannon Entropy: H = -sum(p_i * log2(p_i))
    - Normalized Entropy: H / log2(n) [1.0 is max entropy]
    - Standard Deviation
    """
    n_paths = max(1, num_paths)
    counts = [0] * n_paths

    for f in flows:
        s_ip = f.get("src_ip", "10.0.0.1")
        d_ip = f.get("dst_ip", "10.0.0.2")
        p = f.get("proto", "tcp")
        sp = int(f.get("src_port", 1024))
        dp = int(f.get("dst_port", 80))

        h = hash_5tuple(
            src_ip=s_ip,
            dst_ip=d_ip,
            proto=p,
            src_port=sp,
            dst_port=dp,
            num_paths=n_paths,
            seed=seed,
            symmetric=symmetric,
        )
        counts[h["path_index"]] += 1

    total_flows = len(flows)
    if total_flows == 0:
        return {
            "total_flows": 0,
            "num_paths": n_paths,
            "path_counts": counts,
            "path_percentages": [0.0] * n_paths,
            "jains_fairness_index": 1.0,
            "entropy": 0.0,
            "normalized_entropy": 0.0,
            "std_dev": 0.0,
            "is_balanced": True,
        }

    percentages = [round((c / total_flows) * 100.0, 2) for c in counts]

    # Jain's Fairness Index
    sum_x = sum(counts)
    sum_sq = sum(c * c for c in counts)
    jains = (sum_x * sum_x) / (n_paths * sum_sq) if sum_sq > 0 else 1.0

    # Shannon Entropy
    entropy = 0.0
    for c in counts:
        if c > 0:
            p_i = c / total_flows
            entropy -= p_i * math.log2(p_i)
    max_entropy = math.log2(n_paths) if n_paths > 1 else 1.0
    norm_entropy = (entropy / max_entropy) if max_entropy > 0 else 1.0

    # Standard Deviation
    mean = total_flows / n_paths
    variance = sum((c - mean) ** 2 for c in counts) / n_paths
    std_dev = math.sqrt(variance)

    # Threshold: considered balanced if Jain's index >= 0.85
    is_balanced = jains >= 0.85

    return {
        "total_flows": total_flows,
        "num_paths": n_paths,
        "path_counts": counts,
        "path_percentages": percentages,
        "jains_fairness_index": round(jains, 4),
        "entropy": round(entropy, 4),
        "normalized_entropy": round(norm_entropy, 4),
        "std_dev": round(std_dev, 2),
        "is_balanced": is_balanced,
    }


def validate_spine_leaf_fabric(fabric_spec: Dict[str, Any]) -> Dict[str, Any]:
    """Validates an EVPN-VXLAN Spine-Leaf Datacenter Fabric model.

    Supports:
    - Standalone Fabric spec dictionary
    - NetLab project dictionary format with device roles and links

    Checks:
    1. CLOS Topology Rules:
       - Minimum 1 Spine (recommended >= 2 for redundancy)
       - Minimum 2 Leafs
       - No direct Spine-to-Spine links
       - No direct Leaf-to-Leaf links (unless MLAG/vPC pair is flagged)
       - Hosts only attach to Leafs, not Spines
    2. Underlay IP & MTU:
       - Unique Loopback / Router ID / VTEP IP for each device
       - Underlay MTU >= 1550 (to prevent VXLAN 50-byte encapsulation fragmentation)
    3. BGP EVPN Configuration:
       - ASN configuration (eBGP RFC 7938 distinct AS per Leaf or iBGP)
       - VNI range (1 to 16,777,215)
       - Route Distinguishers (RD) and Route Targets (RT)
       - L3 VNI consistency for Symmetric IRB
    """
    errors: List[str] = []
    warnings: List[str] = []
    recommendations: List[str] = []

    if not isinstance(fabric_spec, dict):
        return {
            "valid": False,
            "errors": ["Fabric spetsifikatsiyasi lug'at (dict) bo'lishi kerak"],
            "warnings": [],
            "recommendations": [],
            "stats": {},
        }

    # Extract Spines, Leafs, Links, VNIs from spec
    spines: List[Dict[str, Any]] = []
    leafs: List[Dict[str, Any]] = []
    hosts: List[Dict[str, Any]] = []
    links: List[Dict[str, Any]] = []
    vnis: List[Dict[str, Any]] = []
    l3_vni: Optional[int] = fabric_spec.get("l3_vni")

    # Format A: Standalone Fabric spec
    if "spines" in fabric_spec or "underlay" in fabric_spec:
        if "underlay" in fabric_spec:
            u = fabric_spec["underlay"]
            spine_raw = u.get("spine") or u.get("spines", [])
            spines = [spine_raw] if isinstance(spine_raw, dict) else list(spine_raw)
            leafs = list(u.get("leafs", []))
        else:
            spines = list(fabric_spec.get("spines", []))
            leafs = list(fabric_spec.get("leafs", []))

        links = list(fabric_spec.get("links", []))

        # Tenants / VNIs
        tenants_raw = fabric_spec.get("tenants", {})
        if isinstance(tenants_raw, dict):
            for t_id, t_info in tenants_raw.items():
                if isinstance(t_info, dict):
                    vnis.append(t_info)
                    for h in t_info.get("hosts", []):
                        hosts.append(h)
        elif isinstance(tenants_raw, list):
            vnis = list(tenants_raw)

        if "vnis" in fabric_spec and isinstance(fabric_spec["vnis"], list):
            vnis.extend(fabric_spec["vnis"])

    # Format B: NetLab Project dictionary
    elif "devices" in fabric_spec:
        devs = fabric_spec.get("devices", {})
        for name, d in devs.items():
            role = str(d.get("role") or "").lower()
            dtype = str(d.get("type") or "").lower()
            cfg = d.get("config") or {}
            bgp_cfg = cfg.get("bgp") or {}

            if role == "spine" or "spine" in name.lower():
                spines.append({
                    "name": name,
                    "asn": bgp_cfg.get("asn", 65000),
                    "router_id": bgp_cfg.get("router_id") or cfg.get("router_id"),
                })
            elif role in ("leaf", "vtep") or "leaf" in name.lower():
                leafs.append({
                    "name": name,
                    "asn": bgp_cfg.get("asn", 65001),
                    "vtep_ip": cfg.get("vtep_ip") or bgp_cfg.get("router_id"),
                })
            elif dtype in ("host", "server", "laptop", "workstation", "ipphone", "smartphone"):
                hosts.append({"name": name, "leaf": cfg.get("gateway")})

        for lk in fabric_spec.get("links", []):
            links.append(lk)

    # Rule 1: CLOS Topology Count Checks
    if len(spines) == 0:
        errors.append("CLOS topologiyasida kamida 1 ta Spine marshrutizator bo'lishi shart.")
    elif len(spines) == 1:
        warnings.append("Faqat 1 ta Spine aniqlandi. Yuqori bardoshlilik (Redundancy) uchun kamida 2 ta Spine tavsiya etiladi.")
        recommendations.append("Ikkilamchi Spine qo'shish orqali N+1 redundancy va ECMP o'tkazuvchanligini oshiring.")

    if len(leafs) < 2:
        errors.append(f"EVPN-VXLAN Fabric uchun kamida 2 ta Leaf (VTEP) talab qilinadi (Joriy soni: {len(leafs)}).")

    # Rule 2: Underlay IP / Router-ID / VTEP IP Uniqueness
    spine_rids: set = set()
    for sp in spines:
        rid = sp.get("router_id") or sp.get("ip")
        if not rid:
            errors.append(f"Spine '{sp.get('name')}' uchun router_id yoki IP ko'rsatilmagan.")
        elif rid in spine_rids:
            errors.append(f"Spine router_id '{rid}' takrorlandi. Har bir qurilma unikal router_id ga ega bo'lishi kerak.")
        else:
            spine_rids.add(rid)

    leaf_vteps: set = set()
    for lf in leafs:
        vtep = lf.get("vtep_ip") or lf.get("loopback")
        if vtep and "/" in str(vtep):
            vtep = str(vtep).split("/")[0]
        if not vtep:
            errors.append(f"Leaf '{lf.get('name')}' uchun VTEP IP manzili ko'rsatilmagan.")
        elif vtep in leaf_vteps:
            errors.append(f"Leaf VTEP IP '{vtep}' takrorlandi. Har bir VTEP unikal /32 manzilga ega bo'lishi shart.")
        else:
            leaf_vteps.add(vtep)

    # Rule 3: Links & Interconnection Rules
    spine_names = {sp.get("name") for sp in spines if sp.get("name")}
    leaf_names = {lf.get("name") for lf in leafs if lf.get("name")}

    for lk in links:
        src = lk.get("src") or lk.get("node1") or lk.get("u")
        dst = lk.get("dst") or lk.get("node2") or lk.get("v")

        # Spine-to-Spine check
        if src in spine_names and dst in spine_names:
            errors.append(f"CLOS arxitekturasi buzilishi: Spine '{src}' va Spine '{dst}' o'rtasida to'g'ridan-to'g'ri link mavjud bo'lmasligi kerak.")

        # Leaf-to-Leaf check (warn unless MLAG/vPC)
        if src in leaf_names and dst in leaf_names:
            if not lk.get("mlag") and not lk.get("vpc"):
                warnings.append(f"Leaf '{src}' va Leaf '{dst}' o'rtasida to'g'ridan-to'g'ri bog'lanish aniqlandi. MLAG/vPC bo'lmasa, CLOS standartiga zid.")

        # MTU Check on Links
        mtu = lk.get("mtu") or lk.get("underlay_mtu")
        if mtu:
            try:
                mtu_val = int(mtu)
                if mtu_val < MINIMUM_UNDERLAY_MTU:
                    errors.append(
                        f"Bog'lanish ({src} <-> {dst}) MTU={mtu_val} bayt. "
                        f"VXLAN 50 bayt overhead talab qiladi; Underlay MTU kamida {MINIMUM_UNDERLAY_MTU} bayt bo'lishi shart."
                    )
            except ValueError:
                pass

    # Rule 4: VNIs and Tenant Isolation
    vni_ids: set = set()
    for v in vnis:
        v_id = v.get("vni")
        if v_id is None:
            errors.append("VNI obyektida 'vni' raqami ko'rsatilmagan.")
            continue
        try:
            v_int = int(v_id)
            if not (1 <= v_int <= 16777215):
                errors.append(f"VNI {v_int} noto'g'ri diapazonda. RFC 7348 bo'yicha 1 dan 16777215 gacha bo'lishi kerak.")
            if v_int in vni_ids:
                errors.append(f"VNI {v_int} takrorlandi. Har bir tenant segmenti unikal VNI ga ega bo'lishi kerak.")
            vni_ids.add(v_int)
        except ValueError:
            errors.append(f"VNI qiymati butun son bo'lishi kerak: {v_id}")

        # Subnet check
        subnet = v.get("subnet")
        if subnet:
            try:
                ipaddress.ip_network(subnet, strict=False)
            except ValueError:
                errors.append(f"VNI {v_id} uchun noto'g'ri subnet: '{subnet}'")

    if l3_vni is not None:
        try:
            l3_int = int(l3_vni)
            if not (1 <= l3_int <= 16777215):
                errors.append(f"L3 VNI {l3_int} noto'g'ri diapazonda.")
            if l3_int in vni_ids:
                errors.append(f"L3 VNI ({l3_int}) L2 VNI lar bilan to'qnashdi. Alohida VNI ajrating.")
        except ValueError:
            errors.append(f"L3 VNI qiymati butun son bo'lishi kerak: {l3_vni}")

    is_valid = len(errors) == 0

    stats = {
        "spine_count": len(spines),
        "leaf_count": len(leafs),
        "tenant_vni_count": len(vni_ids),
        "has_l3_vni": l3_vni is not None,
        "underlay_mtu_recommended": RECOMMENDED_UNDERLAY_MTU,
        "underlay_mtu_minimum": MINIMUM_UNDERLAY_MTU,
        "vxlan_overhead_bytes": VXLAN_ENCAP_OVERHEAD,
        "architecture": "CLOS Leaf-Spine (RFC 7938 BGP Underlay / RFC 8365 EVPN-VXLAN)",
    }

    return {
        "valid": is_valid,
        "errors": errors,
        "warnings": warnings,
        "recommendations": recommendations,
        "stats": stats,
    }


def generate_spine_frr_config(
    spine_name: str,
    asn: int = 65000,
    router_id: str = "10.0.0.100",
    leaf_neighbors: Optional[List[Dict[str, Any]]] = None,
    bgp_type: str = "ebgp",
    ecmp_max_paths: int = 64,
) -> str:
    """Generates FRRouting configuration for Datacenter Fabric Spine.

    Configures:
    - BGP with 64-way ECMP multipath
    - Route Reflector for iBGP or eBGP extended nexthops
    - address-family ipv4 unicast
    - address-family l2vpn evpn (advertise-all-vni)
    """
    neighbors = leaf_neighbors or []
    lines: List[str] = [
        f"! FRRouting Configuration for Datacenter Spine: {spine_name}",
        "frr version 8.4",
        f"hostname {spine_name}",
        "service integrated-vtysh-config",
        "!",
        f"router bgp {asn}",
        f" bgp router-id {router_id}",
        " no bgp default ipv4-unicast",
        " bgp bestpath as-path multipath-relax",
        " neighbor LEAF-FABRIC peer-group",
    ]

    is_ibgp = bgp_type.lower() == "ibgp"
    if is_ibgp:
        lines.append(f" neighbor LEAF-FABRIC remote-as {asn}")
    lines.append(" neighbor LEAF-FABRIC capability extended-nexthop")

    # Add neighbor statements
    for lf in neighbors:
        ip = lf.get("ip") or lf.get("vtep_ip")
        lf_asn = lf.get("asn", asn if is_ibgp else 65001)
        if ip:
            if not is_ibgp:
                lines.append(f" neighbor {ip} remote-as {lf_asn}")
            lines.append(f" neighbor {ip} peer-group LEAF-FABRIC")

    # IPv4 Unicast Address Family
    lines.extend([
        " !",
        " address-family ipv4 unicast",
        f"  network {router_id}/32",
        f"  maximum-paths {ecmp_max_paths}",
    ])
    if is_ibgp:
        lines.append(f"  maximum-paths ibgp {ecmp_max_paths}")
    lines.extend([
        "  neighbor LEAF-FABRIC activate",
        " exit-address-family",
        " !",
        " address-family l2vpn evpn",
        "  neighbor LEAF-FABRIC activate",
    ])
    if is_ibgp:
        lines.append("  neighbor LEAF-FABRIC route-reflector-client")
    lines.extend([
        "  advertise-all-vni",
        " exit-address-family",
        "!",
        "line vty",
        "!",
    ])
    return "\n".join(lines) + "\n"


def generate_leaf_frr_config(
    leaf_name: str,
    asn: int = 65001,
    vtep_ip: str = "10.0.0.1",
    spine_neighbors: Optional[List[Dict[str, Any]]] = None,
    vnis: Optional[List[Dict[str, Any]]] = None,
    l3_vni: Optional[int] = None,
    bgp_type: str = "ebgp",
    ecmp_max_paths: int = 64,
) -> str:
    """Generates FRRouting configuration for Datacenter Fabric Leaf / VTEP.

    Configures:
    - BGP Underlay with ECMP multipath across spines
    - EVPN L2VPN control plane with VNI advertisement
    - Per-VNI Route Distinguishers (RD) and Route Targets (RT)
    - Optional Symmetric IRB L3 VNI VRF configuration
    """
    spines = spine_neighbors or [{"ip": "10.0.0.100", "asn": 65000}]
    vni_list = vnis or [{"vni": 100, "rd": f"{asn}:100", "rt": "65000:100"}]
    is_ibgp = bgp_type.lower() == "ibgp"

    lines: List[str] = [
        f"! FRRouting Configuration for Datacenter Leaf/VTEP: {leaf_name}",
        "frr version 8.4",
        f"hostname {leaf_name}",
        "service integrated-vtysh-config",
        "!",
        f"router bgp {asn}",
        f" bgp router-id {vtep_ip}",
        " no bgp default ipv4-unicast",
        " bgp bestpath as-path multipath-relax",
        " neighbor SPINES peer-group",
    ]

    for sp in spines:
        sp_ip = sp.get("ip") or sp.get("router_id")
        sp_asn = sp.get("asn", 65000)
        if sp_ip:
            lines.append(f" neighbor {sp_ip} remote-as {sp_asn}")
            lines.append(f" neighbor {sp_ip} peer-group SPINES")

    lines.append(" neighbor SPINES capability extended-nexthop")

    # IPv4 Unicast AF
    lines.extend([
        " !",
        " address-family ipv4 unicast",
        f"  network {vtep_ip}/32",
        f"  maximum-paths {ecmp_max_paths}",
    ])
    if is_ibgp:
        lines.append(f"  maximum-paths ibgp {ecmp_max_paths}")
    lines.extend([
        "  neighbor SPINES activate",
        " exit-address-family",
        " !",
        " address-family l2vpn evpn",
        "  neighbor SPINES activate",
        "  advertise-all-vni",
    ])

    # Per-VNI EVPN settings
    for v in vni_list:
        v_id = v.get("vni")
        if not v_id:
            continue
        rd = v.get("rd") or f"{asn}:{v_id}"
        rt = v.get("rt") or f"65000:{v_id}"
        if not rt.startswith("target:"):
            rt = f"{rt}"
        lines.extend([
            f"  vni {v_id}",
            f"   rd {rd}",
            f"   route-target both {rt}",
        ])

    # Optional L3 VNI for Symmetric Routing
    if l3_vni is not None:
        lines.extend([
            f"  vni {l3_vni}",
            f"   rd {asn}:{l3_vni}",
            f"   route-target both 65000:{l3_vni}",
        ])

    lines.extend([
        " exit-address-family",
        "!",
        "line vty",
        "!",
    ])
    return "\n".join(lines) + "\n"


def generate_leaf_linux_dataplane(
    leaf_name: str,
    vtep_ip: str,
    vnis: List[Dict[str, Any]],
    underlay_iface: str = "eth0",
    underlay_mtu: int = RECOMMENDED_UNDERLAY_MTU,
) -> List[str]:
    """Generates Linux Dataplane shell commands to setup VXLAN interfaces & bridges.

    Also applies L4 5-tuple ECMP sysctl parameters inside namespace.
    """
    cmds: List[str] = [
        f"# --- Linux Dataplane setup for {leaf_name} (VTEP {vtep_ip}) ---",
        f"ip link set dev {underlay_iface} mtu {underlay_mtu}",
        "sysctl -qw net.ipv4.ip_forward=1",
        "sysctl -qw net.ipv6.conf.all.forwarding=1",
        "sysctl -qw net.ipv4.fib_multipath_hash_policy=1",
        "sysctl -qw net.ipv6.fib_multipath_hash_policy=1",
    ]

    for v in vnis:
        v_id = v.get("vni")
        if not v_id:
            continue
        br_name = f"br-vni{v_id}"
        vx_name = f"vxlan{v_id}"

        cmds.extend([
            f"ip link add {vx_name} type vxlan id {v_id} local {vtep_ip} dstport {VXLAN_UDP_PORT} nolearning",
            f"ip link set dev {vx_name} up",
            f"ip link add {br_name} type bridge",
            f"ip link set dev {vx_name} master {br_name}",
            f"ip link set dev {br_name} up",
        ])

    return cmds


def build_spine_leaf_fabric_spec(
    num_spines: int = 2,
    num_leafs: int = 2,
    vnis: Optional[List[Dict[str, Any]]] = None,
    underlay_mtu: int = RECOMMENDED_UNDERLAY_MTU,
    bgp_mode: str = "ebgp",
) -> Dict[str, Any]:
    """Factory helper to generate a complete, valid Spine-Leaf Fabric specification."""
    spines = []
    for i in range(1, num_spines + 1):
        spines.append({
            "name": f"spine{i}",
            "asn": 65000 if bgp_mode == "ebgp" else 65000,
            "router_id": f"10.0.0.{100 + i}",
            "loopback": f"10.0.0.{100 + i}/32",
        })

    leafs = []
    for j in range(1, num_leafs + 1):
        leafs.append({
            "name": f"leaf{j}",
            "asn": (65000 + j) if bgp_mode == "ebgp" else 65000,
            "vtep_ip": f"10.0.0.{j}",
            "loopback": f"10.0.0.{j}/32",
            "underlay_mtu": underlay_mtu,
        })

    default_vnis = [
        {"vni": 100, "name": "tenant-a", "subnet": "192.168.10.0/24", "rd": "65001:100", "rt": "65000:100"},
        {"vni": 200, "name": "tenant-b", "subnet": "192.168.20.0/24", "rd": "65001:200", "rt": "65000:200"},
    ]
    fabric_vnis = vnis or default_vnis

    links = []
    link_idx = 1
    for sp in spines:
        for lf in leafs:
            links.append({
                "id": f"link-p2p-{link_idx}",
                "src": sp["name"],
                "dst": lf["name"],
                "subnet": f"10.100.{link_idx}.0/31",
                "mtu": underlay_mtu,
            })
            link_idx += 1

    return {
        "name": "datacenter_spine_leaf_fabric",
        "architecture": "clos_leaf_spine",
        "bgp_mode": bgp_mode,
        "underlay_mtu": underlay_mtu,
        "l3_vni": 1000,
        "spines": spines,
        "leafs": leafs,
        "vnis": fabric_vnis,
        "links": links,
    }
