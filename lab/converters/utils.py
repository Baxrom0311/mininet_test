"""Utility functions for network topology converters (Packet Tracer, CML, GNS3)."""

from __future__ import annotations

import ipaddress
import re
from typing import Any, Dict, List, Optional, Set, Tuple

NETLAB_NAME_RE = re.compile(r"^[a-z][a-z0-9]{0,7}$")


def sanitize_device_name(raw_name: str, existing_names: Set[str], dev_type: str = "router") -> str:
    """Sanitize raw device name to comply with NetLab schema:
    lowercase, begins with a letter, 1-8 alphanumeric chars (^[a-z][a-z0-9]{0,7}$).
    """
    cleaned = re.sub(r"[^a-zA-Z0-9]", "", str(raw_name or "")).lower()
    type_prefix_map = {
        "router": "r",
        "switch": "s",
        "host": "pc",
        "server": "srv",
        "wifiap": "ap",
        "p4switch": "p",
        "sdnrouter": "sr",
        "laptop": "lap",
        "workstation": "ws",
        "ipphone": "phone",
        "smartphone": "sp",
    }
    default_prefix = type_prefix_map.get(dev_type, "d")

    if not cleaned:
        cleaned = f"{default_prefix}1"
    elif not cleaned[0].isalpha():
        cleaned = f"{default_prefix}{cleaned}"

    # Truncate to at most 8 chars
    candidate = cleaned[:8]
    if candidate not in existing_names and NETLAB_NAME_RE.fullmatch(candidate):
        existing_names.add(candidate)
        return candidate

    # Resolve collision
    base = cleaned[:6]
    counter = 1
    while True:
        candidate = f"{base}{counter}"[:8]
        if candidate not in existing_names and NETLAB_NAME_RE.fullmatch(candidate):
            existing_names.add(candidate)
            return candidate
        counter += 1


def classify_device_type(raw_type: str = "", raw_model: str = "", name: str = "") -> str:
    """Classify device into NetLab DEVICE_TYPES:
    host, server, switch, router, p4switch, sdnrouter, wifiap, laptop, workstation, ipphone, smartphone.
    """
    combined = f"{raw_type} {raw_model} {name}".lower()
    if any(k in combined for k in ["p4", "bmv2"]):
        return "p4switch"
    if any(k in combined for k in ["server", "srv", "http-server", "dns-server", "dhcp-server"]):
        return "server"
    if any(k in combined for k in ["smartphone", "smart phone", "mobile", "cellphone", "pda", "tablet"]):
        return "smartphone"
    if any(k in combined for k in ["ipphone", "ip phone", "voip", "7960", "8800", "phone"]):
        return "ipphone"
    if any(k in combined for k in ["laptop", "notebook"]):
        return "laptop"
    if any(k in combined for k in ["workstation"]):
        return "workstation"
    if any(k in combined for k in ["wifi", "ap", "wap", "wireless"]):
        return "wifiap"
    if any(k in combined for k in ["pc", "host", "desktop", "vpcs", "client"]):
        return "host"
    if any(k in combined for k in ["switch", "2960", "2950", "3560", "3650", "3750", "3850", "catalyst", "iosv-l2", "unmanaged_switch", "ethernet_switch"]):
        return "switch"
    if any(k in combined for k in ["router", "2911", "2811", "1941", "4321", "4331", "2901", "7200", "csr1000v", "iosv", "dynamips"]):
        return "router"
    return "router"


def mask_to_cidr(netmask: str) -> int:
    """Convert dotted-decimal subnet mask to CIDR prefix length (e.g. '255.255.255.0' -> 24)."""
    try:
        return ipaddress.IPv4Network(f"0.0.0.0/{netmask}").prefixlen
    except Exception:
        return 24


def cidr_to_mask(prefixlen: int) -> str:
    """Convert CIDR prefix length to dotted-decimal subnet mask (e.g. 24 -> '255.255.255.0')."""
    try:
        return str(ipaddress.IPv4Network(f"0.0.0.0/{prefixlen}").netmask)
    except Exception:
        return "255.255.255.0"


def wildcard_to_netmask(wildcard: str) -> str:
    """Convert Cisco wildcard mask to standard subnet mask (e.g. '0.0.0.255' -> '255.255.255.0')."""
    parts = str(wildcard).strip().split(".")
    if len(parts) == 4:
        try:
            return ".".join(str(255 - int(p)) for p in parts)
        except ValueError:
            pass
    return "255.255.255.0"


def wildcard_to_cidr(wildcard: str) -> int:
    """Convert Cisco wildcard mask to CIDR prefix length."""
    return mask_to_cidr(wildcard_to_netmask(wildcard))


def cidr_to_wildcard(prefixlen: int) -> str:
    """Convert CIDR prefix length to Cisco wildcard mask (e.g. 24 -> '0.0.0.255')."""
    mask = cidr_to_mask(prefixlen)
    parts = mask.split(".")
    return ".".join(str(255 - int(p)) for p in parts)


def format_ip_cidr(ip_str: str, mask_str: Optional[str] = None) -> Optional[str]:
    """Format an IP string and optional mask into standard CIDR notation 'IP/prefix'."""
    if not ip_str or str(ip_str).strip().lower() in ("unassigned", "none", "", "0.0.0.0"):
        return None
    val = str(ip_str).strip()
    if val.lower() == "dhcp":
        return "dhcp"

    if "/" in val:
        try:
            iface = ipaddress.ip_interface(val)
            return str(iface)
        except ValueError:
            return None

    if mask_str:
        m = str(mask_str).strip()
        try:
            iface = ipaddress.ip_interface(f"{val}/{m}")
            return str(iface)
        except ValueError:
            pass

    try:
        addr = ipaddress.ip_address(val)
        prefix = 24 if addr.version == 4 else 64
        return f"{val}/{prefix}"
    except ValueError:
        return None


def get_or_allocate_port(dev_ports: Dict[str, int], intf_name: str) -> int:
    """Deterministically map interface name to an integer port (1..255)."""
    norm = intf_name.strip()
    if norm in dev_ports:
        return dev_ports[norm]

    # Try extracting numeric index from name
    digits = re.findall(r"\d+", norm)
    candidate = None
    if digits:
        last = int(digits[-1])
        if len(digits) >= 2:
            slot = int(digits[-2])
            candidate = slot * 10 + last + (1 if last == 0 else 0)
        elif last >= 1:
            candidate = last
        else:
            candidate = 1

    used = set(dev_ports.values())
    if candidate is not None and 1 <= candidate <= 255 and candidate not in used:
        dev_ports[norm] = candidate
        return candidate

    p = 1
    while p in used:
        p += 1
    dev_ports[norm] = p
    return p


def netlab_port_to_cisco_name(port: int, dev_type: str) -> str:
    """Format NetLab integer port to standard Cisco interface name."""
    if dev_type == "router":
        return f"GigabitEthernet0/{port - 1}"
    elif dev_type == "switch":
        if port <= 24:
            return f"FastEthernet0/{port}"
        return f"GigabitEthernet0/{port - 24}"
    elif dev_type in ("host", "server"):
        return "FastEthernet0" if port == 1 else f"FastEthernet{port - 1}"
    return f"eth{port}"


def parse_cisco_ios_config(config_text: str) -> Dict[str, Any]:
    """Parse Cisco IOS configuration into structured dictionary."""
    result: Dict[str, Any] = {
        "hostname": None,
        "interfaces": {},
        "ospf": None,
        "routes": [],
        "gateway": None,
    }

    if not config_text:
        return result

    current_intf: Optional[str] = None
    current_ospf: Optional[Dict[str, Any]] = None

    for line in config_text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("!"):
            current_intf = None
            current_ospf = None
            continue

        parts = line.split()

        # Check section boundaries
        if parts[0].lower() == "router":
            current_intf = None
        elif parts[0].lower() == "interface":
            current_ospf = None
        elif parts[0].lower() == "hostname" or (parts[0].lower() == "ip" and len(parts) >= 2 and parts[1].lower() in ("route", "default-gateway")):
            current_intf = None
            current_ospf = None

        # Hostname
        if parts[0].lower() == "hostname" and len(parts) > 1:
            result["hostname"] = parts[1]
            continue

        # Default gateway
        if parts[0].lower() == "ip" and len(parts) >= 3 and parts[1].lower() == "default-gateway":
            result["gateway"] = parts[2]
            continue

        # Static route: ip route <prefix> <mask> <via>
        if parts[0].lower() == "ip" and len(parts) >= 5 and parts[1].lower() == "route":
            prefix = parts[2]
            mask = parts[3]
            via = parts[4]
            cidr = mask_to_cidr(mask)
            result["routes"].append({"prefix": f"{prefix}/{cidr}", "via": via})
            continue

        # Interface block: interface <name>
        if parts[0].lower() == "interface" and len(parts) > 1:
            current_intf = " ".join(parts[1:])
            if current_intf not in result["interfaces"]:
                result["interfaces"][current_intf] = {
                    "ip": None,
                    "mode": "none",
                    "vlan": None,
                    "allowed": None,
                    "native": None,
                    "shutdown": False,
                }
            current_ospf = None
            continue

        # Inside interface
        if current_intf:
            intf_dict = result["interfaces"][current_intf]
            if parts[0].lower() == "ip" and len(parts) >= 4 and parts[1].lower() == "address":
                ip_addr = parts[2]
                mask = parts[3]
                intf_dict["ip"] = format_ip_cidr(ip_addr, mask)
            elif parts[0].lower() == "switchport":
                if len(parts) >= 4 and parts[1].lower() == "mode":
                    intf_dict["mode"] = parts[2].lower()
                elif len(parts) >= 4 and parts[1].lower() == "access" and parts[2].lower() == "vlan":
                    try:
                        intf_dict["vlan"] = int(parts[3])
                        intf_dict["mode"] = "access"
                    except ValueError:
                        pass
                elif len(parts) >= 5 and parts[1].lower() == "trunk" and parts[2].lower() == "allowed" and parts[3].lower() == "vlan":
                    try:
                        vlans = [int(v.strip()) for v in parts[4].split(",") if v.strip().isdigit()]
                        intf_dict["allowed"] = vlans
                        intf_dict["mode"] = "trunk"
                    except Exception:
                        pass
                elif len(parts) >= 5 and parts[1].lower() == "trunk" and parts[2].lower() == "native" and parts[3].lower() == "vlan":
                    try:
                        intf_dict["native"] = int(parts[4])
                    except ValueError:
                        pass
            elif parts[0].lower() == "shutdown":
                intf_dict["shutdown"] = True
            elif parts[0].lower() == "no" and len(parts) > 1 and parts[1].lower() == "shutdown":
                intf_dict["shutdown"] = False
            elif parts[0].lower() in ("exit", "end"):
                current_intf = None
            continue

        # Router OSPF block: router ospf <pid>
        if parts[0].lower() == "router" and len(parts) >= 2 and parts[1].lower() == "ospf":
            pid = int(parts[2]) if len(parts) >= 3 and parts[2].isdigit() else 1
            current_ospf = {
                "process_id": pid,
                "router_id": None,
                "networks": [],
            }
            result["ospf"] = current_ospf
            current_intf = None
            continue

        # Inside router ospf
        if current_ospf:
            if parts[0].lower() in ("router-id", "ospf") and len(parts) >= 2:
                rid = parts[-1]
                current_ospf["router_id"] = rid
            elif parts[0].lower() == "network" and len(parts) >= 5 and parts[3].lower() == "area":
                net = parts[1]
                wildcard = parts[2]
                area = parts[4]
                cidr = wildcard_to_cidr(wildcard)
                try:
                    area_int = int(area)
                except ValueError:
                    area_int = 0
                current_ospf["networks"].append({
                    "network": f"{net}/{cidr}",
                    "wildcard": wildcard,
                    "area": area_int,
                })
            elif parts[0].lower() in ("exit", "end"):
                current_ospf = None
            continue

    return result


def generate_cisco_ios_config(dev_name: str, dev_data: Dict[str, Any]) -> str:
    """Generate Cisco IOS running-config from NetLab device dict."""
    cfg = dev_data.get("config") or {}
    dev_type = dev_data.get("type", "router")
    lines: List[str] = [f"hostname {dev_name}", "!"]

    # Interfaces
    interfaces = cfg.get("interfaces") or {}
    ports_cfg = cfg.get("ports") or {}

    for ifn, ic in sorted(interfaces.items()):
        # parse port
        m = re.search(r"-eth(\d+)", ifn)
        port_num = int(m.group(1)) if m else 1
        cisco_name = netlab_port_to_cisco_name(port_num, dev_type)

        lines.append(f"interface {cisco_name}")
        ip_str = (ic or {}).get("ip")
        if ip_str and ip_str.lower() != "dhcp":
            try:
                iface = ipaddress.ip_interface(ip_str)
                lines.append(f" ip address {iface.ip} {iface.netmask}")
            except ValueError:
                pass
        elif ip_str and ip_str.lower() == "dhcp":
            lines.append(" ip address dhcp")

        # Switchport VLAN
        if dev_type == "switch" and str(port_num) in ports_cfg:
            p_conf = ports_cfg[str(port_num)]
            mode = p_conf.get("mode")
            if mode == "access":
                lines.append(" switchport mode access")
                if "vlan" in p_conf:
                    lines.append(f" switchport access vlan {p_conf['vlan']}")
            elif mode == "trunk":
                lines.append(" switchport mode trunk")
                if p_conf.get("allowed"):
                    lines.append(f" switchport trunk allowed vlan {','.join(str(v) for v in p_conf['allowed'])}")
                if p_conf.get("native"):
                    lines.append(f" switchport trunk native vlan {p_conf['native']}")

        lines.append(" no shutdown")
        lines.append("!")

    # OSPF
    ospf_cfg = cfg.get("ospf") or {}
    daemons = cfg.get("daemons") or []
    if "ospfd" in daemons or ospf_cfg:
        rid = ospf_cfg.get("router_id", f"1.1.1.{dev_data.get('id', 1)}")
        lines.append("router ospf 1")
        lines.append(f" router-id {rid}")
        for net in ospf_cfg.get("networks") or []:
            net_str = net.get("network") if isinstance(net, dict) else str(net)
            area = net.get("area", 0) if isinstance(net, dict) else 0
            if "/" in net_str:
                try:
                    network_obj = ipaddress.ip_network(net_str, strict=False)
                    wildcard = cidr_to_wildcard(network_obj.prefixlen)
                    lines.append(f" network {network_obj.network_address} {wildcard} area {area}")
                except ValueError:
                    lines.append(f" network {net_str} 0.0.0.255 area {area}")
            else:
                lines.append(f" network {net_str} 0.0.0.255 area {area}")
        lines.append("!")

    # Static routes
    for r in cfg.get("routes") or []:
        prefix = r.get("prefix")
        via = r.get("via")
        if prefix and via:
            try:
                net_obj = ipaddress.ip_network(prefix, strict=False)
                lines.append(f"ip route {net_obj.network_address} {net_obj.netmask} {via}")
            except ValueError:
                pass

    # Default Gateway
    if cfg.get("gateway"):
        lines.append(f"ip default-gateway {cfg['gateway']}")

    return "\n".join(lines) + "\n"
