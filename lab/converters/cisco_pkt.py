"""Cisco Packet Tracer (.pkt/.pka XML/JSON) topology converter for NetLab."""

from __future__ import annotations

import gzip
import io
import ipaddress
import json
import re
from typing import Any, Dict, List, Optional, Set, Tuple
import xml.etree.ElementTree as ET
import zipfile
import zlib

from lab.converters.utils import (
    classify_device_type,
    format_ip_cidr,
    generate_cisco_ios_config,
    get_or_allocate_port,
    mask_to_cidr,
    netlab_port_to_cisco_name,
    parse_cisco_ios_config,
    sanitize_device_name,
    wildcard_to_cidr,
)
from lab.model import empty_project


def _find_text(el: ET.Element, tags: List[str], default: Optional[str] = None) -> Optional[str]:
    """Find text in child elements or attributes matching any of the candidate tags (case-insensitive)."""
    norm_tags = {t.lower() for t in tags}
    for child in el:
        if child.tag.lower() in norm_tags:
            if child.text and child.text.strip():
                return child.text.strip()
    for attr, val in el.attrib.items():
        if attr.lower() in norm_tags:
            return val.strip()
    return default


def _find_children(el: ET.Element, tags: List[str]) -> List[ET.Element]:
    """Find all direct child elements matching any of the candidate tags (case-insensitive)."""
    norm_tags = {t.lower() for t in tags}
    return [child for child in el if child.tag.lower() in norm_tags]


def _decode_raw_content(content: str | bytes | dict) -> str | dict:
    """Decode raw packet tracer content (bytes, zip, gzip, zlib, or string)."""
    if isinstance(content, dict):
        return content

    if isinstance(content, bytes):
        # 1. Check GZIP
        if content.startswith(b"\x1f\x8b"):
            try:
                return gzip.decompress(content).decode("utf-8", errors="replace")
            except Exception:
                pass

        # 2. Check ZIP archive (typical for modern .pkt / .pka containers)
        if content.startswith(b"PK\x03\x04"):
            try:
                with zipfile.ZipFile(io.BytesIO(content)) as z:
                    for name in z.namelist():
                        if name.endswith((".xml", ".json", ".txt")) or "data" in name.lower():
                            return z.read(name).decode("utf-8", errors="replace")
                    # Fallback to first entry
                    first = z.namelist()[0]
                    return z.read(first).decode("utf-8", errors="replace")
            except Exception:
                pass

        # 3. Check ZLIB
        try:
            return zlib.decompress(content).decode("utf-8", errors="replace")
        except Exception:
            pass

        # 4. UTF-8 decode with fallback
        return content.decode("utf-8", errors="replace")

    return str(content)


def parse_cisco_pkt(content: str | bytes | dict) -> Dict[str, Any]:
    """Parse Cisco Packet Tracer topology (.pkt/.pka XML/JSON or bytes)
    and convert into standard NetLab JSON project schema.
    """
    decoded = _decode_raw_content(content)

    if isinstance(decoded, dict):
        return _parse_pkt_json(decoded)

    text = decoded.strip()
    # Check if JSON
    if text.startswith(("{", "[")):
        try:
            parsed_json = json.loads(text)
            return _parse_pkt_json(parsed_json)
        except Exception:
            pass

    # Extract XML substring if embedded in binary or wrapped text
    xml_start = text.find("<")
    xml_end = text.rfind(">")
    if xml_start != -1 and xml_end != -1 and xml_end > xml_start:
        xml_slice = text[xml_start : xml_end + 1]
        try:
            return _parse_pkt_xml(xml_slice)
        except Exception:
            # If substring failed, try parsing entire text
            return _parse_pkt_xml(text)

    raise ValueError("Invalid or unrecognized Cisco Packet Tracer file format")


def _parse_pkt_xml(xml_text: str) -> Dict[str, Any]:
    """Parse Packet Tracer XML topology."""
    try:
        root = ET.fromstring(xml_text)
    except ET.ParseError as pe:
        raise ValueError(f"XML parse error in Packet Tracer data: {pe}") from pe

    project_name = _find_text(root, ["name", "title", "lab_name", "network_name"], "packet_tracer_lab")
    clean_proj_name = re.sub(r"[^a-zA-Z0-9_-]", "_", project_name or "cisco_lab").lower()[:32]
    project = empty_project(clean_proj_name)

    existing_names: Set[str] = set()
    name_map: Dict[str, str] = {}  # orig_name -> clean_name
    dev_port_map: Dict[str, Dict[str, int]] = {}  # clean_name -> {orig_intf_name: port_num}
    dev_types: Dict[str, str] = {}
    dev_id_counter = 1

    # Find devices
    device_elements: List[ET.Element] = []
    device_tags = {"device", "router", "switch", "pc", "server", "host", "node"}
    for elem in root.iter():
        if elem.tag.lower() in device_tags and elem.tag.lower() not in ("devices", "nodes"):
            device_elements.append(elem)

    # Process each device
    for dev_el in device_elements:
        raw_name = _find_text(dev_el, ["name", "label", "hostname", "id"], f"dev{dev_id_counter}")
        raw_model = _find_text(dev_el, ["model", "device_model", "hardware"], "")
        raw_type = _find_text(dev_el, ["type", "device_type"], dev_el.tag)

        dev_type = classify_device_type(raw_type, raw_model, raw_name)
        clean_name = sanitize_device_name(raw_name, existing_names, dev_type)
        name_map[raw_name] = clean_name
        dev_types[clean_name] = dev_type
        dev_port_map[clean_name] = {}

        x_val = _find_text(dev_el, ["x", "pos_x", "loc_x"], str(100 + (dev_id_counter * 80)))
        y_val = _find_text(dev_el, ["y", "pos_y", "loc_y"], "100")

        dev_dict: Dict[str, Any] = {
            "type": dev_type,
            "id": dev_id_counter,
            "x": int(float(x_val)),
            "y": int(float(y_val)),
            "config": {
                "interfaces": {},
            },
        }
        dev_id_counter += 1

        # Check for embedded IOS config
        ios_config_text = _find_text(dev_el, ["config", "startup_config", "running_config", "startup"])
        parsed_ios = parse_cisco_ios_config(ios_config_text or "")

        # 1. Interfaces from XML tags
        intf_elements: List[ET.Element] = []
        for child in dev_el.iter():
            if child.tag.lower() in ("interface", "port", "iface") and child.tag.lower() not in ("interfaces", "ports"):
                intf_elements.append(child)

        for intf_el in intf_elements:
            intf_name = _find_text(intf_el, ["name", "port_name", "id", "label"], "FastEthernet0/0")
            port_num = get_or_allocate_port(dev_port_map[clean_name], intf_name)
            netlab_ifn = f"{clean_name}-eth{port_num}"

            ip_val = _find_text(intf_el, ["ip", "ip_address", "address"])
            mask_val = _find_text(intf_el, ["subnet_mask", "netmask", "mask"])
            mac_val = _find_text(intf_el, ["mac", "mac_address", "hardware_address"])

            cidr_ip = format_ip_cidr(ip_val, mask_val)
            intf_entry: Dict[str, Any] = {}
            if cidr_ip:
                intf_entry["ip"] = cidr_ip
            if mac_val:
                intf_entry["mac"] = mac_val.lower()

            if intf_entry or dev_type in ("router", "host", "server", "laptop", "workstation", "ipphone", "smartphone"):
                dev_dict["config"]["interfaces"][netlab_ifn] = intf_entry

            # Switchport VLANs
            vlan_mode = _find_text(intf_el, ["mode", "vlan_mode", "port_mode"])
            vlan_id = _find_text(intf_el, ["vlan", "vlan_id", "access_vlan"])
            if dev_type == "switch" and (vlan_mode or vlan_id):
                ports_cfg = dev_dict["config"].setdefault("ports", {})
                if (vlan_mode or "").lower() == "trunk":
                    allowed_str = _find_text(intf_el, ["allowed", "allowed_vlans"], "")
                    allowed_list = [int(v.strip()) for v in allowed_str.split(",") if v.strip().isdigit()]
                    native_str = _find_text(intf_el, ["native", "native_vlan"])
                    native_val = int(native_str) if native_str and native_str.isdigit() else 1
                    ports_cfg[str(port_num)] = {"mode": "trunk", "allowed": allowed_list or None, "native": native_val}
                else:
                    v_int = int(vlan_id) if vlan_id and vlan_id.isdigit() else 1
                    ports_cfg[str(port_num)] = {"mode": "access", "vlan": v_int}

        # 2. Interfaces from embedded IOS config
        for cisco_ifn, cisco_conf in parsed_ios.get("interfaces", {}).items():
            port_num = get_or_allocate_port(dev_port_map[clean_name], cisco_ifn)
            netlab_ifn = f"{clean_name}-eth{port_num}"
            if netlab_ifn not in dev_dict["config"]["interfaces"]:
                dev_dict["config"]["interfaces"][netlab_ifn] = {}
            if cisco_conf.get("ip"):
                dev_dict["config"]["interfaces"][netlab_ifn]["ip"] = cisco_conf["ip"]

            if dev_type == "switch":
                ports_cfg = dev_dict["config"].setdefault("ports", {})
                if cisco_conf.get("mode") == "access":
                    ports_cfg[str(port_num)] = {"mode": "access", "vlan": cisco_conf.get("vlan") or 1}
                elif cisco_conf.get("mode") == "trunk":
                    ports_cfg[str(port_num)] = {
                        "mode": "trunk",
                        "allowed": cisco_conf.get("allowed"),
                        "native": cisco_conf.get("native") or 1,
                    }

        # 3. OSPF
        ospf_el = dev_el.find(".//OSPF")
        if ospf_el is None:
            ospf_el = dev_el.find(".//ospf")
        ospf_networks: List[Dict[str, Any]] = []
        router_id = None
        if ospf_el is not None:
            router_id = _find_text(ospf_el, ["router_id", "router-id", "id"])
            for net_el in ospf_el.iter():
                if net_el.tag.lower() in ("network", "net"):
                    pfx = _find_text(net_el, ["prefix", "network", "subnet", "ip"])
                    wc = _find_text(net_el, ["wildcard", "mask", "netmask"], "0.0.0.255")
                    area_str = _find_text(net_el, ["area", "area_id"], "0")
                    if pfx:
                        cidr = wildcard_to_cidr(wc) if "." in wc else mask_to_cidr(wc)
                        try:
                            area_val = int(area_str)
                        except ValueError:
                            area_val = 0
                        ospf_networks.append({
                            "network": f"{pfx}/{cidr}" if "/" not in pfx else pfx,
                            "area": area_val,
                        })

        if parsed_ios.get("ospf"):
            ios_ospf = parsed_ios["ospf"]
            router_id = router_id or ios_ospf.get("router_id")
            for net in ios_ospf.get("networks", []):
                ospf_networks.append({"network": net["network"], "area": net.get("area", 0)})

        if ospf_networks or dev_dict["config"].get("daemons") == ["ospfd"]:
            dev_dict["config"]["daemons"] = ["ospfd"]
            rid = router_id or f"1.1.1.{dev_dict['id']}"
            startup_lines = ["router ospf", f" ospf router-id {rid}"]
            for onet in ospf_networks:
                startup_lines.append(f" network {onet['network']} area {onet['area']}")
            dev_dict["config"]["startup"] = "\n".join(startup_lines) + "\n"
            dev_dict["config"]["ospf"] = {
                "router_id": rid,
                "networks": ospf_networks,
            }

        # 4. Default Gateway
        gw = _find_text(dev_el, ["gateway", "default_gateway", "ip_default_gateway"]) or parsed_ios.get("gateway")
        if gw and dev_type in ("host", "server", "laptop", "workstation", "ipphone", "smartphone"):
            dev_dict["config"]["gateway"] = gw

        # 5. Static routes
        if parsed_ios.get("routes"):
            dev_dict["config"]["routes"] = parsed_ios["routes"]

        project["devices"][clean_name] = dev_dict

    # Find links / cables
    link_elements: List[ET.Element] = []
    link_tags = {"link", "cable", "connection", "edge"}
    for elem in root.iter():
        if elem.tag.lower() in link_tags and elem.tag.lower() not in ("links", "cables", "connections"):
            link_elements.append(elem)

    link_counter = 1
    used_endpoints: Set[Tuple[str, int]] = set()

    for link_el in link_elements:
        dev_a_raw = _find_text(link_el, ["device_a", "dev_a", "dev1", "from_dev", "from_device", "source"])
        port_a_raw = _find_text(link_el, ["port_a", "intf_a", "port1", "from_port", "source_port"], "1")
        dev_b_raw = _find_text(link_el, ["device_b", "dev_b", "dev2", "to_dev", "to_device", "destination", "target"])
        port_b_raw = _find_text(link_el, ["port_b", "intf_b", "port2", "to_port", "target_port"], "1")

        if not dev_a_raw or not dev_b_raw:
            # Check nested endpoints
            ends = _find_children(link_el, ["device", "endpoint", "end"])
            if len(ends) >= 2:
                dev_a_raw = _find_text(ends[0], ["name", "dev", "device"])
                port_a_raw = _find_text(ends[0], ["port", "interface", "intf"], "1")
                dev_b_raw = _find_text(ends[1], ["name", "dev", "device"])
                port_b_raw = _find_text(ends[1], ["port", "interface", "intf"], "1")

        dev_a = name_map.get(dev_a_raw, sanitize_device_name(dev_a_raw or "", existing_names))
        dev_b = name_map.get(dev_b_raw, sanitize_device_name(dev_b_raw or "", existing_names))

        if dev_a in project["devices"] and dev_b in project["devices"] and dev_a != dev_b:
            port_a = get_or_allocate_port(dev_port_map.setdefault(dev_a, {}), str(port_a_raw))
            port_b = get_or_allocate_port(dev_port_map.setdefault(dev_b, {}), str(port_b_raw))

            # Ensure interfaces exist in device config
            if f"{dev_a}-eth{port_a}" not in project["devices"][dev_a]["config"]["interfaces"]:
                project["devices"][dev_a]["config"]["interfaces"][f"{dev_a}-eth{port_a}"] = {}
            if f"{dev_b}-eth{port_b}" not in project["devices"][dev_b]["config"]["interfaces"]:
                project["devices"][dev_b]["config"]["interfaces"][f"{dev_b}-eth{port_b}"] = {}

            ep_a = (dev_a, port_a)
            ep_b = (dev_b, port_b)
            if ep_a not in used_endpoints and ep_b not in used_endpoints:
                used_endpoints.add(ep_a)
                used_endpoints.add(ep_b)

                bw_val = int(float(_find_text(link_el, ["bw", "bandwidth", "speed"], "100")))
                delay_val = _find_text(link_el, ["delay", "latency"], "1ms")

                project["links"][f"link_{link_counter}"] = {
                    "a": {"dev": dev_a, "port": port_a},
                    "b": {"dev": dev_b, "port": port_b},
                    "params": {"bw": bw_val, "delay": delay_val, "loss": 0, "medium": "wire"},
                }
                link_counter += 1

    return project


def _parse_pkt_json(data: Dict[str, Any] | List[Any]) -> Dict[str, Any]:
    """Parse Cisco Packet Tracer JSON topology."""
    if isinstance(data, list):
        data = {"devices": data, "links": []}

    name = data.get("name", "packet_tracer_lab")
    clean_proj_name = re.sub(r"[^a-zA-Z0-9_-]", "_", name).lower()[:32]
    project = empty_project(clean_proj_name)

    existing_names: Set[str] = set()
    name_map: Dict[str, str] = {}
    dev_port_map: Dict[str, Dict[str, int]] = {}
    dev_id_counter = 1

    raw_devices = data.get("devices") or data.get("nodes") or []
    if isinstance(raw_devices, dict):
        raw_devices = [{"name": k, **v} for k, v in raw_devices.items()]

    for dev_raw in raw_devices:
        raw_name = dev_raw.get("name") or dev_raw.get("label") or dev_raw.get("id") or f"dev{dev_id_counter}"
        raw_model = dev_raw.get("model", "")
        raw_type = dev_raw.get("type", "")

        dev_type = classify_device_type(raw_type, raw_model, raw_name)
        clean_name = sanitize_device_name(raw_name, existing_names, dev_type)
        name_map[raw_name] = clean_name
        dev_port_map[clean_name] = {}

        x_val = int(dev_raw.get("x", 100 + (dev_id_counter * 80)))
        y_val = int(dev_raw.get("y", 100))

        dev_dict: Dict[str, Any] = {
            "type": dev_type,
            "id": dev_id_counter,
            "x": x_val,
            "y": y_val,
            "config": {
                "interfaces": {},
            },
        }
        dev_id_counter += 1

        # Interfaces
        ios_config_text = dev_raw.get("config") or dev_raw.get("startup_config") or dev_raw.get("running_config") or ""
        parsed_ios = parse_cisco_ios_config(ios_config_text) if isinstance(ios_config_text, str) else {}

        interfaces = dev_raw.get("interfaces") or dev_raw.get("ports") or []
        if isinstance(interfaces, dict):
            interfaces = [{"name": k, **v} for k, v in interfaces.items()]

        for intf in interfaces:
            intf_name = intf.get("name") or intf.get("label") or "eth0"
            port_num = get_or_allocate_port(dev_port_map[clean_name], intf_name)
            netlab_ifn = f"{clean_name}-eth{port_num}"

            ip_val = intf.get("ip") or intf.get("ip_address") or intf.get("address")
            mask_val = intf.get("mask") or intf.get("subnet_mask") or intf.get("netmask")
            mac_val = intf.get("mac") or intf.get("mac_address")

            cidr_ip = format_ip_cidr(ip_val, mask_val)
            intf_entry: Dict[str, Any] = {}
            if cidr_ip:
                intf_entry["ip"] = cidr_ip
            if mac_val:
                intf_entry["mac"] = str(mac_val).lower()

            dev_dict["config"]["interfaces"][netlab_ifn] = intf_entry

            # Switch VLAN
            if dev_type == "switch":
                mode = intf.get("mode", "").lower()
                vlan = intf.get("vlan")
                if mode or vlan:
                    ports_cfg = dev_dict["config"].setdefault("ports", {})
                    if mode == "trunk":
                        ports_cfg[str(port_num)] = {
                            "mode": "trunk",
                            "allowed": intf.get("allowed"),
                            "native": intf.get("native", 1),
                        }
                    else:
                        ports_cfg[str(port_num)] = {
                            "mode": "access",
                            "vlan": int(vlan) if vlan else 1,
                        }

        # Embedded IOS interfaces
        for cisco_ifn, cisco_conf in parsed_ios.get("interfaces", {}).items():
            port_num = get_or_allocate_port(dev_port_map[clean_name], cisco_ifn)
            netlab_ifn = f"{clean_name}-eth{port_num}"
            dev_dict["config"]["interfaces"].setdefault(netlab_ifn, {})
            if cisco_conf.get("ip"):
                dev_dict["config"]["interfaces"][netlab_ifn]["ip"] = cisco_conf["ip"]
            if dev_type == "switch" and cisco_conf.get("mode") in ("access", "trunk"):
                ports_cfg = dev_dict["config"].setdefault("ports", {})
                if cisco_conf["mode"] == "access":
                    ports_cfg[str(port_num)] = {"mode": "access", "vlan": cisco_conf.get("vlan") or 1}
                else:
                    ports_cfg[str(port_num)] = {
                        "mode": "trunk",
                        "allowed": cisco_conf.get("allowed"),
                        "native": cisco_conf.get("native") or 1,
                    }

        # OSPF
        ospf_cfg = dev_raw.get("ospf")
        if ospf_cfg and isinstance(ospf_cfg, dict):
            dev_dict["config"]["daemons"] = ["ospfd"]
            rid = ospf_cfg.get("router_id") or f"1.1.1.{dev_dict['id']}"
            nets: List[Dict[str, Any]] = []
            startup_lines = ["router ospf", f" ospf router-id {rid}"]
            for n in ospf_cfg.get("networks", []):
                pfx = n.get("network") or n.get("prefix")
                wc = n.get("wildcard")
                mask = n.get("mask")
                area = n.get("area", 0)
                if pfx and "/" not in pfx:
                    cidr = wildcard_to_cidr(wc) if wc else (mask_to_cidr(mask) if mask else 24)
                    full_pfx = f"{pfx}/{cidr}"
                else:
                    full_pfx = pfx
                nets.append({"network": full_pfx, "area": area})
                startup_lines.append(f" network {full_pfx} area {area}")
            dev_dict["config"]["startup"] = "\n".join(startup_lines) + "\n"
            dev_dict["config"]["ospf"] = {"router_id": rid, "networks": nets}
        elif parsed_ios.get("ospf"):
            ios_ospf = parsed_ios["ospf"]
            rid = ios_ospf.get("router_id") or f"1.1.1.{dev_dict['id']}"
            dev_dict["config"]["daemons"] = ["ospfd"]
            startup_lines = ["router ospf", f" ospf router-id {rid}"]
            for net in ios_ospf.get("networks", []):
                startup_lines.append(f" network {net['network']} area {net.get('area', 0)}")
            dev_dict["config"]["startup"] = "\n".join(startup_lines) + "\n"
            dev_dict["config"]["ospf"] = {"router_id": rid, "networks": ios_ospf.get("networks", [])}

        # Gateway
        gw = dev_raw.get("gateway") or dev_raw.get("default_gateway") or parsed_ios.get("gateway")
        if gw and dev_type in ("host", "server", "laptop", "workstation", "tablet", "ipphone", "smartphone", "iot"):
            dev_dict["config"]["gateway"] = gw

        if parsed_ios.get("routes"):
            dev_dict["config"]["routes"] = parsed_ios["routes"]

        project["devices"][clean_name] = dev_dict

    # Links
    raw_links = data.get("links") or data.get("connections") or []
    if isinstance(raw_links, dict):
        raw_links = [{"id": k, **v} for k, v in raw_links.items()]

    link_counter = 1
    used_endpoints: Set[Tuple[str, int]] = set()

    for l_raw in raw_links:
        from_dev_raw = l_raw.get("from_device") or l_raw.get("dev_a") or l_raw.get("from")
        from_port_raw = l_raw.get("from_port") or l_raw.get("port_a") or "1"
        to_dev_raw = l_raw.get("to_device") or l_raw.get("dev_b") or l_raw.get("to")
        to_port_raw = l_raw.get("to_port") or l_raw.get("port_b") or "1"

        dev_a = name_map.get(from_dev_raw, sanitize_device_name(from_dev_raw or "", existing_names))
        dev_b = name_map.get(to_dev_raw, sanitize_device_name(to_dev_raw or "", existing_names))

        if dev_a in project["devices"] and dev_b in project["devices"] and dev_a != dev_b:
            port_a = get_or_allocate_port(dev_port_map.setdefault(dev_a, {}), str(from_port_raw))
            port_b = get_or_allocate_port(dev_port_map.setdefault(dev_b, {}), str(to_port_raw))

            while (dev_a, port_a) in used_endpoints:
                port_a += 1
                dev_port_map[dev_a][f"eth{port_a}"] = port_a
            while (dev_b, port_b) in used_endpoints:
                port_b += 1
                dev_port_map[dev_b][f"eth{port_b}"] = port_b

            project["devices"][dev_a]["config"]["interfaces"].setdefault(f"{dev_a}-eth{port_a}", {})
            project["devices"][dev_b]["config"]["interfaces"].setdefault(f"{dev_b}-eth{port_b}", {})

            ep_a = (dev_a, port_a)
            ep_b = (dev_b, port_b)
            used_endpoints.add(ep_a)
            used_endpoints.add(ep_b)

            project["links"][f"link_{link_counter}"] = {
                "a": {"dev": dev_a, "port": port_a},
                "b": {"dev": dev_b, "port": port_b},
                "params": {"bw": 100, "delay": "1ms", "loss": 0, "medium": "wire"},
            }
            link_counter += 1

    return project


def export_cisco_pkt(project: Dict[str, Any]) -> str:
    """Export NetLab topology into Cisco Packet Tracer compatible format (XML string)."""
    root = ET.Element("PACKETTRACER5_SAVED_NETWORK", version="1.0")
    network = ET.SubElement(root, "NETWORK")

    ET.SubElement(network, "NAME").text = project.get("name", "packet_tracer_lab")
    devices_el = ET.SubElement(network, "DEVICES")

    cisco_models = {
        "router": "2911",
        "switch": "2960-24TT",
        "host": "PC-PT",
        "laptop": "Laptop-PT",
        "workstation": "PC-PT",
        "tablet": "Tablet-PT",
        "ipphone": "IP Phone",
        "smartphone": "Smartphone",
        "iot": "IoT-Device",
        "server": "Server-PT",
        "wifiap": "AccessPoint-PT",
        "p4switch": "BMv2-P4",
        "sdnrouter": "SDN-Router",
    }

    devices = project.get("devices") or {}
    for dev_name, dev in devices.items():
        dev_el = ET.SubElement(devices_el, "DEVICE")
        ET.SubElement(dev_el, "NAME").text = dev_name
        dev_type = dev.get("type", "router")
        ET.SubElement(dev_el, "TYPE").text = dev_type
        ET.SubElement(dev_el, "MODEL").text = cisco_models.get(dev_type, "2911")
        ET.SubElement(dev_el, "X").text = str(dev.get("x", 100))
        ET.SubElement(dev_el, "Y").text = str(dev.get("y", 100))

        cfg = dev.get("config") or {}
        interfaces_el = ET.SubElement(dev_el, "INTERFACES")
        ports_cfg = cfg.get("ports") or {}

        for ifn, ic in sorted((cfg.get("interfaces") or {}).items()):
            intf_el = ET.SubElement(interfaces_el, "INTERFACE")
            m = re.search(r"-eth(\d+)", ifn)
            port_num = int(m.group(1)) if m else 1
            cisco_name = netlab_port_to_cisco_name(port_num, dev_type)
            ET.SubElement(intf_el, "NAME").text = cisco_name

            ip_str = (ic or {}).get("ip")
            if ip_str and ip_str.lower() != "dhcp":
                try:
                    iface = ipaddress.ip_interface(ip_str)
                    ET.SubElement(intf_el, "IP").text = str(iface.ip)
                    ET.SubElement(intf_el, "SUBNET_MASK").text = str(iface.netmask)
                except ValueError:
                    pass
            elif ip_str and ip_str.lower() == "dhcp":
                ET.SubElement(intf_el, "IP").text = "dhcp"

            if (ic or {}).get("mac"):
                ET.SubElement(intf_el, "MAC").text = ic["mac"]

            ET.SubElement(intf_el, "STATUS").text = "up"

            # Switchport VLAN
            if dev_type == "switch" and str(port_num) in ports_cfg:
                p_c = ports_cfg[str(port_num)]
                ET.SubElement(intf_el, "MODE").text = p_c.get("mode", "access")
                if p_c.get("vlan"):
                    ET.SubElement(intf_el, "VLAN").text = str(p_c["vlan"])
                if p_c.get("allowed"):
                    ET.SubElement(intf_el, "ALLOWED").text = ",".join(str(v) for v in p_c["allowed"])
                if p_c.get("native"):
                    ET.SubElement(intf_el, "NATIVE").text = str(p_c["native"])

        # OSPF
        ospf_cfg = cfg.get("ospf") or {}
        if ospf_cfg or "ospfd" in (cfg.get("daemons") or []):
            ospf_el = ET.SubElement(dev_el, "OSPF")
            ET.SubElement(ospf_el, "PROCESS_ID").text = "1"
            ET.SubElement(ospf_el, "ROUTER_ID").text = ospf_cfg.get("router_id", f"1.1.1.{dev.get('id', 1)}")
            nets_el = ET.SubElement(ospf_el, "NETWORKS")
            for net in ospf_cfg.get("networks") or []:
                net_str = net.get("network") if isinstance(net, dict) else str(net)
                area = net.get("area", 0) if isinstance(net, dict) else 0
                n_el = ET.SubElement(nets_el, "NETWORK")
                if "/" in net_str:
                    try:
                        n_obj = ipaddress.ip_network(net_str, strict=False)
                        ET.SubElement(n_el, "PREFIX").text = str(n_obj.network_address)
                        mask = str(n_obj.netmask)
                        parts = mask.split(".")
                        wildcard = ".".join(str(255 - int(p)) for p in parts)
                        ET.SubElement(n_el, "WILDCARD").text = wildcard
                    except ValueError:
                        ET.SubElement(n_el, "PREFIX").text = net_str
                        ET.SubElement(n_el, "WILDCARD").text = "0.0.0.255"
                else:
                    ET.SubElement(n_el, "PREFIX").text = net_str
                    ET.SubElement(n_el, "WILDCARD").text = "0.0.0.255"
                ET.SubElement(n_el, "AREA").text = str(area)

        # Gateway
        if cfg.get("gateway"):
            ET.SubElement(dev_el, "GATEWAY").text = cfg["gateway"]

        # Embedded IOS config
        ios_text = generate_cisco_ios_config(dev_name, dev)
        ET.SubElement(dev_el, "STARTUP_CONFIG").text = ios_text

    # Links
    links_el = ET.SubElement(network, "LINKS")
    for lid, l in (project.get("links") or {}).items():
        link_el = ET.SubElement(links_el, "LINK", id=lid)
        dev_a = l["a"]["dev"]
        port_a = l["a"]["port"]
        dev_b = l["b"]["dev"]
        port_b = l["b"]["port"]

        type_a = devices.get(dev_a, {}).get("type", "router")
        type_b = devices.get(dev_b, {}).get("type", "switch")

        ET.SubElement(link_el, "DEVICE_A").text = dev_a
        ET.SubElement(link_el, "PORT_A").text = netlab_port_to_cisco_name(port_a, type_a)
        ET.SubElement(link_el, "DEVICE_B").text = dev_b
        ET.SubElement(link_el, "PORT_B").text = netlab_port_to_cisco_name(port_b, type_b)

        params = l.get("params") or {}
        ET.SubElement(link_el, "BANDWIDTH").text = str(params.get("bw", 100))
        ET.SubElement(link_el, "DELAY").text = str(params.get("delay", "1ms"))

    xml_bytes = ET.tostring(root, encoding="utf-8", xml_declaration=True)
    return xml_bytes.decode("utf-8")
