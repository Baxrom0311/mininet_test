"""NetLab Subnet & VLSM Addressing Studio (IPAM) Engine.

Provides:
- Variable Length Subnet Masking (VLSM) optimal address allocation and hierarchy
- Subnet capacity, utilization and waste metrics calculation
- Project model IP assignment (binding subnets to devices, interfaces, and default gateways)
- Cisco IOS interface configuration export generator
- RFC 4180 compliant CSV plan export
- Automatic subnet requirement discovery from canvas topology
"""

from __future__ import annotations

import copy
import csv
import io
import ipaddress
import math
from typing import Any, Dict, List, Optional, Tuple, Union


def ip_to_int(ip_str: str) -> int:
    """IPv4 manzilini 32-bit butun songa aylantiradi."""
    return int(ipaddress.IPv4Address(ip_str.strip()))


def int_to_ip(val: int) -> str:
    """32-bit butun sonni IPv4 satriga aylantiradi."""
    return str(ipaddress.IPv4Address(val))


def calculate_host_bits(hosts: int) -> int:
    """Berilgan foydalanuvchi hostlari soni uchun kerakli host bitlari sonini aniqlaydi.
    
    Standart IPv4 tarmoqlari uchun: 2^h - 2 >= hosts (h >= 2).
    Masalan:
    - 2 host (WAN link /30): h = 2 (sig'im 4, 2 foydali)
    - 50 host (/26): h = 6 (sig'im 64, 62 foydali)
    - 120 host (/25): h = 7 (sig'im 128, 126 foydali)
    """
    if hosts < 1:
        hosts = 1
    needed_total = hosts + 2
    bits = max(2, (needed_total - 1).bit_length())
    return bits


def calculate_vlsm(root_cidr: str, subnets_spec: List[Dict[str, Any]]) -> Dict[str, Any]:
    """Kiritilgan bosh CIDR va talablar ro'yxati bo'yicha VLSM hisobini amalga oshiradi.
    
    Subnetlar kamayish tartibida (eng katta host talabidan boshlab) joylashtiriladi,
    chunki bu binar chegaralar mosligini (natural boundary alignment) va manzil
    isrofi (fragmentation) minimal bo'lishini ta'minlaydi.
    
    Args:
        root_cidr: Bosh tarmoq (masalan: "10.0.0.0/16", "192.168.1.0/24")
        subnets_spec: Subnet talablari ro'yxati:
            [{ "name": "IT", "hosts": 120, "device": "r1", "interface": "r1-eth1", "vlan": 10 }, ...]
            
    Returns:
        Hisoblangan subnetlar, bandlik statistikasi va bo'sh qolgan CIDR bloklar lug'ati.
    """
    if not root_cidr or not isinstance(root_cidr, str):
        raise ValueError("root_cidr kiritilishi shart (masalan '10.0.0.0/16')")

    try:
        root_net = ipaddress.ip_network(root_cidr.strip(), strict=False)
    except Exception as exc:
        raise ValueError(f"Noto'g'ri root CIDR: '{root_cidr}'. To'g'ri format: '10.0.0.0/16' yoki '192.168.1.0/24'") from exc

    if root_net.version != 4:
        raise ValueError("VLSM Studio hozirda faqat IPv4 tarmoqlari uchun hisoblashni qo'llab-quvvatlaydi.")

    if not isinstance(subnets_spec, list) or len(subnets_spec) == 0:
        # Bo'sh talablar bo'lganda bo'sh reja va to'liq bo'sh blok qaytariladi
        return {
            "root_cidr": str(root_net),
            "root_network": str(root_net.network_address),
            "root_netmask": str(root_net.netmask),
            "root_prefix_len": root_net.prefixlen,
            "total_addresses": root_net.num_addresses,
            "allocated_addresses": 0,
            "free_addresses": root_net.num_addresses,
            "overall_utilization_pct": 0.0,
            "total_requested_hosts": 0,
            "total_usable_hosts": 0,
            "host_efficiency_pct": 0.0,
            "subnets": [],
            "free_blocks": [{
                "cidr": str(root_net),
                "network_address": str(root_net.network_address),
                "prefix_len": root_net.prefixlen,
                "netmask": str(root_net.netmask),
                "size": root_net.num_addresses,
            }],
        }

    # Har bir elementni normallashtiramiz va dastlabki indeksini saqlaymiz
    normalized_specs = []
    for idx, item in enumerate(subnets_spec):
        if not isinstance(item, dict):
            continue
        try:
            req_hosts = int(item.get("hosts", 1))
        except (ValueError, TypeError):
            req_hosts = 1
        if req_hosts < 1:
            req_hosts = 1

        name = str(item.get("name") or f"Subnet_{idx + 1}").strip()
        host_bits = calculate_host_bits(req_hosts)
        block_size = 1 << host_bits
        prefix_len = 32 - host_bits

        spec_copy = dict(item)
        spec_copy.update({
            "idx": idx,
            "name": name,
            "hosts": req_hosts,
            "host_bits": host_bits,
            "block_size": block_size,
            "prefix_len": prefix_len,
        })
        normalized_specs.append(spec_copy)

    # VLSM qoidasi: Hostlar soni bo'yicha kamayish (descending) tartibida tartiblaymiz
    sorted_specs = sorted(normalized_specs, key=lambda s: s["hosts"], reverse=True)

    root_start_int = int(root_net.network_address)
    root_end_int = int(root_net.broadcast_address)
    current_addr_int = root_start_int

    allocations: List[Dict[str, Any]] = []
    total_allocated_size = 0
    total_requested_hosts = 0
    total_usable_hosts = 0

    for spec in sorted_specs:
        size = spec["block_size"]
        prefix = spec["prefix_len"]
        req_hosts = spec["hosts"]

        # Chegara bo'yicha hizalash (natural subnet alignment)
        if current_addr_int % size != 0:
            current_addr_int += size - (current_addr_int % size)

        sub_end_int = current_addr_int + size - 1

        if sub_end_int > root_end_int:
            raise ValueError(
                f"Root tarmoq '{root_cidr}' sig'imi yetarli emas! "
                f"'{spec['name']}' ({req_hosts} host) uchun manzil qolmadi. "
                f"Kerakli manzil: {int_to_ip(current_addr_int)}, lekin root tarmoq chegarasi: {root_net.broadcast_address}"
            )

        sub_net = ipaddress.IPv4Network((current_addr_int, prefix))
        net_addr_str = str(sub_net.network_address)
        bcast_str = str(sub_net.broadcast_address)
        mask_str = str(sub_net.netmask)
        wildcard_str = str(sub_net.hostmask)

        usable_count = size - 2
        first_usable_int = current_addr_int + 1
        last_usable_int = current_addr_int + size - 2
        first_usable_str = int_to_ip(first_usable_int)
        last_usable_str = int_to_ip(last_usable_int)
        gateway_str = first_usable_str  # Standart default gateway odatda birinchi foydali IP

        waste_hosts = usable_count - req_hosts
        utilization_pct = round((req_hosts / usable_count) * 100, 2) if usable_count > 0 else 100.0
        efficiency_pct = round((req_hosts / size) * 100, 2)

        alloc_record = {
            "name": spec["name"],
            "requested_hosts": req_hosts,
            "allocated_size": size,
            "usable_hosts": usable_count,
            "waste_hosts": waste_hosts,
            "utilization_pct": utilization_pct,
            "efficiency_pct": efficiency_pct,
            "cidr": f"{net_addr_str}/{prefix}",
            "network_address": net_addr_str,
            "prefix_len": prefix,
            "netmask": mask_str,
            "wildcard": wildcard_str,
            "broadcast_address": bcast_str,
            "first_usable": first_usable_str,
            "last_usable": last_usable_str,
            "usable_range": {
                "first": first_usable_str,
                "last": last_usable_str,
            },
            "gateway": gateway_str,
            "device": spec.get("device") or "",
            "interface": spec.get("interface") or "",
            "vlan": spec.get("vlan"),
            "member_devices": spec.get("member_devices") or [],
            "assigned_ip": spec.get("assigned_ip"),
            "description": spec.get("description") or "",
            "color": spec.get("color") or _pick_subnet_color(len(allocations)),
            "orig_idx": spec["idx"],
        }
        allocations.append(alloc_record)

        current_addr_int += size
        total_allocated_size += size
        total_requested_hosts += req_hosts
        total_usable_hosts += usable_count

    # Bo'sh qolgan manzillar bloklarini hisoblaymiz (CIDR summary)
    free_blocks: List[Dict[str, Any]] = []
    if current_addr_int <= root_end_int:
        try:
            free_nets = ipaddress.summarize_address_range(
                ipaddress.IPv4Address(current_addr_int),
                ipaddress.IPv4Address(root_end_int)
            )
            for fn in free_nets:
                free_blocks.append({
                    "cidr": str(fn),
                    "network_address": str(fn.network_address),
                    "prefix_len": fn.prefixlen,
                    "netmask": str(fn.netmask),
                    "size": fn.num_addresses,
                })
        except Exception:
            pass

    overall_util_pct = round((total_allocated_size / root_net.num_addresses) * 100, 2)
    host_eff_pct = round((total_requested_hosts / total_usable_hosts) * 100, 2) if total_usable_hosts > 0 else 0.0

    return {
        "root_cidr": str(root_net),
        "root_network": str(root_net.network_address),
        "root_netmask": str(root_net.netmask),
        "root_prefix_len": root_net.prefixlen,
        "total_addresses": root_net.num_addresses,
        "allocated_addresses": total_allocated_size,
        "free_addresses": root_net.num_addresses - total_allocated_size,
        "overall_utilization_pct": overall_util_pct,
        "total_requested_hosts": total_requested_hosts,
        "total_usable_hosts": total_usable_hosts,
        "host_efficiency_pct": host_eff_pct,
        "subnets": allocations,
        "free_blocks": free_blocks,
    }


def _pick_subnet_color(index: int) -> str:
    """Subnetlar uchun estetik rang palitrasi."""
    colors = [
        "#3b82f6",  # blue
        "#10b981",  # emerald
        "#8b5cf6",  # purple
        "#f59e0b",  # amber
        "#06b6d4",  # cyan
        "#ec4899",  # pink
        "#6366f1",  # indigo
        "#14b8a6",  # teal
        "#f97316",  # orange
        "#84cc16",  # lime
    ]
    return colors[index % len(colors)]


def apply_ip_plan(project: Dict[str, Any], allocations: Union[Dict[str, Any], List[Dict[str, Any]]]) -> Dict[str, Any]:
    """Hisoblangan IP rejani loyiha (project) qurilmalari va interfeyslariga avtomatik biriktiradi.
    
    Qo'llab-quvvatlanadigan qoidalar:
    1. Subnetda `device` va `interface` ko'rsatilgan bo'lsa:
       - Interfeys IP manzili `f"{gateway}/{prefix_len}"` yoki berilgan manzilga o'rnatiladi.
       - Agar qurilma host/server bo'lsa, `config.gateway = gateway` qilib belgilanadi.
    2. Subnetda faqat `device` ko'rsatilgan bo'lsa:
       - Agar qurilmada mavjud interfeys bo'lsa, unga biriktiriladi, aks holda yangi interfeys (masalan eth1) tanlanadi.
    3. Agar subnetda `member_devices` ro'yxati berilgan bo'lsa (masalan `["pc1", "pc2"]`):
       - Har bir mijoz qurilmaga ketma-ket foydali IP manzil (gateway+1, gateway+2, ...) va `gateway` o'rnatiladi.
    4. Topologiya havolalari (links) bo'yicha avto-bog'lash:
       - Agar router interfeysi host yoki kalit (switch) orqali hostga ulangan bo'lsa,
         routerga gateway IP, unga bog'langan hostlarga esa mos subnetdan IP va gateway avtomatik tayinlanadi.

    Args:
        project: Loyiha ob'ekti (devices, links, va boshqalar)
        allocations: `calculate_vlsm` natijasi yoki subnetlar ro'yxati

    Returns:
        {
            "status": "ok",
            "project": yangilangan_loyiha,
            "applied_count": biriktirilgan_ip_lar_soni,
            "changes": biriktirishlar_tarixi_ro'yxati
        }
    """
    proj = copy.deepcopy(project or {})
    devices = proj.setdefault("devices", {})
    links = proj.get("links", {})

    subnets: List[Dict[str, Any]] = []
    if isinstance(allocations, dict) and "subnets" in allocations:
        subnets = allocations["subnets"]
    elif isinstance(allocations, list):
        subnets = allocations
    elif isinstance(allocations, dict):
        subnets = [allocations]

    changes: List[Dict[str, Any]] = []

    for subnet in subnets:
        if not isinstance(subnet, dict):
            continue

        cidr = subnet.get("cidr")
        prefix_len = subnet.get("prefix_len")
        gateway = subnet.get("gateway") or subnet.get("first_usable")
        first_usable = subnet.get("first_usable")
        dev_name = subnet.get("device")
        ifname = subnet.get("interface")
        vlan = subnet.get("vlan")
        sub_name = subnet.get("name", "Subnet")

        if not cidr or prefix_len is None:
            continue

        # 1. To'g'ridan-to'g'ri ko'rsatilgan qurilma va interfeys
        if dev_name and dev_name in devices:
            dev = devices[dev_name]
            cfg = dev.setdefault("config", {})
            interfaces = cfg.setdefault("interfaces", {})

            target_if = ifname
            if not target_if:
                # Agar interfeys ko'rsatilmagan bo'lsa, mos interfeysni aniqlaymiz
                if interfaces:
                    target_if = sorted(interfaces.keys())[0]
                else:
                    target_if = f"{dev_name}-eth1"

            # Routerlar odatda Gateway IP oladi; hostlar esa birinchi yoki keyingi IP oladi
            dev_type = dev.get("type", "router")
            if subnet.get("assigned_ip"):
                assigned_ip_str = str(subnet["assigned_ip"])
                if "/" not in assigned_ip_str:
                    assigned_ip_str = f"{assigned_ip_str}/{prefix_len}"
            elif dev_type in ("router", "sdnrouter"):
                assigned_ip_str = f"{gateway}/{prefix_len}"
            else:
                assigned_ip_str = f"{first_usable}/{prefix_len}"

            if target_if not in interfaces:
                interfaces[target_if] = {}

            interfaces[target_if]["ip"] = assigned_ip_str
            changes.append({
                "device": dev_name,
                "interface": target_if,
                "ip": assigned_ip_str,
                "subnet": cidr,
                "role": "gateway" if dev_type in ("router", "sdnrouter") else "host",
                "description": f"{sub_name} ({dev_name}/{target_if})",
            })

            # Agar host yoki server bo'lsa, uning default gateway sini ham o'rnatamiz
            if dev_type in ("host", "server", "laptop", "workstation", "ipphone", "smartphone") and gateway:
                cfg["gateway"] = gateway
                changes.append({
                    "device": dev_name,
                    "gateway": gateway,
                    "subnet": cidr,
                    "role": "default_gateway",
                })

            # Agar router bo'lsa va shu interfeys orqali bevosita ulangan hostlar bo'lsa:
            if dev_type in ("router", "sdnrouter") and first_usable:
                first_usable_int = ip_to_int(first_usable)
                host_ip_counter = 1  # 0 gateway uchun band qilingan

                for lid, link in links.items():
                    peer = None
                    if link.get("a", {}).get("dev") == dev_name and (link.get("a", {}).get("port") is not None):
                        port_num = link["a"]["port"]
                        if target_if == f"{dev_name}-eth{port_num}":
                            peer = link.get("b")
                    elif link.get("b", {}).get("dev") == dev_name and (link.get("b", {}).get("port") is not None):
                        port_num = link["b"]["port"]
                        if target_if == f"{dev_name}-eth{port_num}":
                            peer = link.get("a")

                    if peer:
                        pdev_name = peer.get("dev")
                        pport_num = peer.get("port")
                        if pdev_name in devices:
                            pdev = devices[pdev_name]
                            if pdev.get("type") in ("host", "server", "laptop", "workstation", "ipphone", "smartphone"):
                                pcfg = pdev.setdefault("config", {})
                                pifs = pcfg.setdefault("interfaces", {})
                                pif_name = f"{pdev_name}-eth{pport_num}"
                                client_ip = int_to_ip(first_usable_int + host_ip_counter)
                                client_ip_cidr = f"{client_ip}/{prefix_len}"
                                if pif_name not in pifs:
                                    pifs[pif_name] = {}
                                pifs[pif_name]["ip"] = client_ip_cidr
                                pcfg["gateway"] = gateway
                                changes.append({
                                    "device": pdev_name,
                                    "interface": pif_name,
                                    "ip": client_ip_cidr,
                                    "gateway": gateway,
                                    "subnet": cidr,
                                    "role": "connected_host",
                                    "description": f"Autobound client host {pdev_name} via {target_if}",
                                })
                                host_ip_counter += 1

        # 2. Subnetda ko'rsatilgan a'zo qurilmalar (member_devices)
        member_devices = subnet.get("member_devices") or []
        if member_devices and first_usable:
            base_ip_int = ip_to_int(first_usable) + 1  # gatewaydan keyingi IP
            for m_idx, m_name in enumerate(member_devices):
                if m_name in devices:
                    mdev = devices[m_name]
                    mcfg = mdev.setdefault("config", {})
                    mifs = mcfg.setdefault("interfaces", {})
                    m_target_if = sorted(mifs.keys())[0] if mifs else f"{m_name}-eth1"
                    if m_target_if not in mifs:
                        mifs[m_target_if] = {}
                    client_ip = int_to_ip(base_ip_int + m_idx)
                    client_ip_cidr = f"{client_ip}/{prefix_len}"
                    mifs[m_target_if]["ip"] = client_ip_cidr
                    if mdev.get("type") in ("host", "server", "laptop", "workstation", "ipphone", "smartphone") and gateway:
                        mcfg["gateway"] = gateway
                    changes.append({
                        "device": m_name,
                        "interface": m_target_if,
                        "ip": client_ip_cidr,
                        "gateway": gateway,
                        "subnet": cidr,
                        "role": "member_host",
                    })

    return {
        "status": "ok",
        "project": proj,
        "applied_count": len(changes),
        "changes": changes,
    }


def export_cisco_ios(allocations: Union[Dict[str, Any], List[Dict[str, Any]]]) -> str:
    """Hisoblangan VLSM subnetlari uchun Cisco IOS interfeys konfiguratsiya skriptini yaratadi.
    
    Chiqish Cisco IOS CLI formatida:
    interface GigabitEthernet0/1
     description LAN - IT (120 hosts)
     ip address 10.0.0.1 255.255.255.128
     no shutdown
    """
    subnets: List[Dict[str, Any]] = []
    if isinstance(allocations, dict) and "subnets" in allocations:
        subnets = allocations["subnets"]
    elif isinstance(allocations, list):
        subnets = allocations
    elif isinstance(allocations, dict):
        subnets = [allocations]

    lines = [
        "!",
        "! =====================================================================",
        "! NetLab VLSM IPAM Studio: Cisco IOS Interface Configuration",
        "! Automated IP Plan Generation",
        "! =====================================================================",
        "configure terminal",
        "!",
    ]

    for idx, sub in enumerate(subnets):
        if not isinstance(sub, dict):
            continue

        name = sub.get("name", f"Subnet_{idx + 1}")
        gateway = sub.get("gateway") or sub.get("first_usable") or sub.get("network_address")
        netmask = sub.get("netmask", "255.255.255.0")
        cidr = sub.get("cidr", "")
        req_hosts = sub.get("requested_hosts", 0)
        usable_hosts = sub.get("usable_hosts", 0)
        vlan = sub.get("vlan")
        dev = sub.get("device", "")
        raw_ifname = sub.get("interface", "")

        # Interfeys nomini Cisco standartiga moslashtirish
        if raw_ifname:
            if "eth" in raw_ifname:
                # Masalan: r1-eth1 -> GigabitEthernet0/1
                port_part = raw_ifname.split("eth")[-1]
                cisco_if = f"GigabitEthernet0/{port_part}"
            else:
                cisco_if = raw_ifname
        else:
            cisco_if = f"GigabitEthernet0/{idx + 1}"

        lines.append(f"! --- Subnet: {name} [{cidr}] ({req_hosts} hosts req, {usable_hosts} usable) ---")
        if vlan:
            sub_if = f"{cisco_if}.{vlan}"
            lines.append(f"interface {sub_if}")
            lines.append(f" encapsulation dot1Q {vlan}")
            lines.append(f" description [VLAN {vlan}] {name} Subnet")
            lines.append(f" ip address {gateway} {netmask}")
            lines.append(" no shutdown")
        else:
            lines.append(f"interface {cisco_if}")
            lines.append(f" description LAN: {name} ({req_hosts} hosts)")
            lines.append(f" ip address {gateway} {netmask}")
            lines.append(" no shutdown")
        lines.append("!")

    lines.append("end")
    lines.append("write memory")
    lines.append("")
    return "\n".join(lines)


def export_csv(allocations: Union[Dict[str, Any], List[Dict[str, Any]]]) -> str:
    """VLSM rejasini RFC 4180 talablariga mos CSV formatida eksport qiladi."""
    subnets: List[Dict[str, Any]] = []
    if isinstance(allocations, dict) and "subnets" in allocations:
        subnets = allocations["subnets"]
    elif isinstance(allocations, list):
        subnets = allocations
    elif isinstance(allocations, dict):
        subnets = [allocations]

    output = io.StringIO()
    writer = csv.writer(output, quoting=csv.QUOTE_MINIMAL)

    headers = [
        "Subnet Name",
        "Requested Hosts",
        "Allocated Size",
        "Usable Hosts",
        "Prefix",
        "CIDR",
        "Network Address",
        "Subnet Mask",
        "Wildcard Mask",
        "First Usable IP",
        "Last Usable IP",
        "Broadcast Address",
        "Default Gateway",
        "Waste Hosts",
        "Utilization %",
        "Target Device",
        "Target Interface",
        "VLAN",
    ]
    writer.writerow(headers)

    for sub in subnets:
        if not isinstance(sub, dict):
            continue
        writer.writerow([
            sub.get("name", ""),
            sub.get("requested_hosts", ""),
            sub.get("allocated_size", ""),
            sub.get("usable_hosts", ""),
            f"/{sub.get('prefix_len', '')}",
            sub.get("cidr", ""),
            sub.get("network_address", ""),
            sub.get("netmask", ""),
            sub.get("wildcard", ""),
            sub.get("first_usable", ""),
            sub.get("last_usable", ""),
            sub.get("broadcast_address", ""),
            sub.get("gateway", ""),
            sub.get("waste_hosts", ""),
            f"{sub.get('utilization_pct', '')}%",
            sub.get("device", ""),
            sub.get("interface", ""),
            sub.get("vlan") if sub.get("vlan") is not None else "",
        ])

    return output.getvalue()


def suggest_subnets_for_project(project: Dict[str, Any]) -> List[Dict[str, Any]]:
    """Kanvasdagi mavjud qurilmalar va kabellardan avtomatik ravishda subnet talablarini aniqlaydi.
    
    Router-to-Router kabellari -> WAN havolasi (2 host)
    Router-to-Switch / Router-to-Host kabellari -> LAN tarmoqlari (ulangan hostlar soniga qarab)
    """
    devices = (project or {}).get("devices", {})
    links = (project or {}).get("links", {})

    suggestions: List[Dict[str, Any]] = []
    processed_links = set()

    for lid, link in links.items():
        dev_a = link.get("a", {}).get("dev")
        port_a = link.get("a", {}).get("port")
        dev_b = link.get("b", {}).get("dev")
        port_b = link.get("b", {}).get("port")

        if not dev_a or not dev_b or dev_a not in devices or dev_b not in devices:
            continue

        type_a = devices[dev_a].get("type")
        type_b = devices[dev_b].get("type")

        # Router-to-Router (P2P WAN Link)
        if type_a in ("router", "sdnrouter") and type_b in ("router", "sdnrouter"):
            link_key = tuple(sorted([dev_a, dev_b]))
            if link_key not in processed_links:
                processed_links.add(link_key)
                suggestions.append({
                    "name": f"WAN_{dev_a}_{dev_b}",
                    "hosts": 2,
                    "device": dev_a,
                    "interface": f"{dev_a}-eth{port_a}",
                    "description": f"Point-to-Point WAN link between {dev_a} and {dev_b}",
                    "color": "#f59e0b",
                })
        # Router-to-Switch yoki Router-to-Host (LAN)
        elif type_a in ("router", "sdnrouter") and type_b in ("host", "server", "switch", "laptop", "workstation", "ipphone", "smartphone"):
            suggestions.append({
                "name": f"LAN_{dev_a}_eth{port_a}",
                "hosts": 50 if type_b == "switch" else 14,
                "device": dev_a,
                "interface": f"{dev_a}-eth{port_a}",
                "description": f"LAN network on {dev_a}-eth{port_a} ({type_b} {dev_b})",
                "color": "#3b82f6",
            })
        elif type_b in ("router", "sdnrouter") and type_a in ("host", "server", "switch", "laptop", "workstation", "ipphone", "smartphone"):
            suggestions.append({
                "name": f"LAN_{dev_b}_eth{port_b}",
                "hosts": 50 if type_a == "switch" else 14,
                "device": dev_b,
                "interface": f"{dev_b}-eth{port_b}",
                "description": f"LAN network on {dev_b}-eth{port_b} ({type_a} {dev_a})",
                "color": "#10b981",
            })

    # Agar hech qanday kabel topilmasa, standart shablon beramiz
    if not suggestions:
        suggestions = [
            {"name": "IT_Dept", "hosts": 120, "color": "#3b82f6"},
            {"name": "HR_Staff", "hosts": 50, "color": "#10b981"},
            {"name": "VoIP_Phones", "hosts": 25, "color": "#8b5cf6"},
            {"name": "WAN_Primary", "hosts": 2, "color": "#f59e0b"},
        ]

    return suggestions
