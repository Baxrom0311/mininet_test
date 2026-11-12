"""Cisco Modeling Labs (CML 2.x) and GNS3 YAML topology converter for NetLab."""

from __future__ import annotations

import ipaddress
import re
from typing import Any, Dict, List, Optional, Set, Tuple
import yaml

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
from lab.model import PROJECT_VERSION, empty_project


def parse_cml_yaml(yaml_text: str) -> Dict[str, Any]:
    """Parse Cisco Modeling Labs (CML) / GNS3 topology YAML into NetLab project schema."""
    if not yaml_text or not str(yaml_text).strip():
        raise ValueError("Empty CML/GNS3 YAML content")

    try:
        data = yaml.safe_load(yaml_text)
    except yaml.YAMLError as ye:
        raise ValueError(f"YAML parse error: {ye}") from ye

    if not isinstance(data, dict):
        raise ValueError("Invalid CML/GNS3 YAML: top-level structure must be a mapping")

    # Project title
    lab_meta = data.get("lab") or data.get("topology") or {}
    proj_title = None
    if isinstance(lab_meta, dict):
        proj_title = lab_meta.get("title") or lab_meta.get("name") or lab_meta.get("description")
    if not proj_title:
        proj_title = data.get("name") or data.get("title") or "cml_imported_topology"

    clean_proj_name = re.sub(r"[^a-zA-Z0-9_-]", "_", str(proj_title)).lower()[:32]
    project = empty_project(clean_proj_name)

    existing_names: Set[str] = set()
    node_id_to_name: Dict[str, str] = {}  # CML node_id / label -> clean_name
    node_intf_map: Dict[str, Dict[str, int]] = {}  # clean_name -> {intf_id_or_label: port_num}
    dev_id_counter = 1

    # Extract nodes
    nodes_raw = data.get("nodes") or (data.get("topology", {}).get("nodes") if isinstance(data.get("topology"), dict) else None) or []
    if isinstance(nodes_raw, dict):
        nodes_raw = [{"id": k, **v} for k, v in nodes_raw.items()]

    for node in nodes_raw:
        raw_id = str(node.get("id") or f"n{dev_id_counter}")
        raw_label = str(node.get("label") or node.get("name") or raw_id)
        raw_def = str(node.get("node_definition") or node.get("type") or node.get("node_type") or "")

        dev_type = classify_device_type(raw_def, "", raw_label)
        clean_name = sanitize_device_name(raw_label, existing_names, dev_type)

        node_id_to_name[raw_id] = clean_name
        node_id_to_name[raw_label] = clean_name
        node_intf_map[clean_name] = {}

        x_val = int(node.get("x", 100 + (dev_id_counter * 80)))
        y_val = int(node.get("y", 100))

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

        # 1. Parse configuration text (Cisco IOS running-config)
        config_text = node.get("configuration") or node.get("startup_config") or node.get("config") or ""
        parsed_ios = parse_cisco_ios_config(config_text)

        # 2. Interfaces list in CML node
        interfaces_list = node.get("interfaces") or []
        if isinstance(interfaces_list, dict):
            interfaces_list = [{"id": k, **v} for k, v in interfaces_list.items()]

        for intf in interfaces_list:
            intf_id = str(intf.get("id") or "")
            intf_label = str(intf.get("label") or intf.get("name") or intf_id or "eth0")

            port_num = get_or_allocate_port(node_intf_map[clean_name], intf_label)
            if intf_id:
                node_intf_map[clean_name][intf_id] = port_num

            netlab_ifn = f"{clean_name}-eth{port_num}"
            ip_val = intf.get("ip") or intf.get("ip_address") or intf.get("address")
            mask_val = intf.get("mask") or intf.get("netmask") or intf.get("subnet_mask")
            mac_val = intf.get("mac") or intf.get("mac_address")

            cidr_ip = format_ip_cidr(ip_val, mask_val)
            intf_entry: Dict[str, Any] = {}
            if cidr_ip:
                intf_entry["ip"] = cidr_ip
            if mac_val:
                intf_entry["mac"] = str(mac_val).lower()

            dev_dict["config"]["interfaces"][netlab_ifn] = intf_entry

        # 3. Apply configurations from parsed Cisco IOS config
        for cisco_ifn, cisco_conf in parsed_ios.get("interfaces", {}).items():
            port_num = get_or_allocate_port(node_intf_map[clean_name], cisco_ifn)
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

        # 4. OSPF configuration
        if parsed_ios.get("ospf"):
            ios_ospf = parsed_ios["ospf"]
            rid = ios_ospf.get("router_id") or f"1.1.1.{dev_dict['id']}"
            dev_dict["config"]["daemons"] = ["ospfd"]
            startup_lines = ["router ospf", f" ospf router-id {rid}"]
            for net in ios_ospf.get("networks", []):
                startup_lines.append(f" network {net['network']} area {net.get('area', 0)}")
            dev_dict["config"]["startup"] = "\n".join(startup_lines) + "\n"
            dev_dict["config"]["ospf"] = {
                "router_id": rid,
                "networks": ios_ospf.get("networks", []),
            }

        # 5. Default Gateway
        gw = parsed_ios.get("gateway") or node.get("gateway")
        if gw and dev_type in ("host", "server", "laptop", "workstation", "ipphone", "smartphone"):
            dev_dict["config"]["gateway"] = gw

        # 6. Static routes
        if parsed_ios.get("routes"):
            dev_dict["config"]["routes"] = parsed_ios["routes"]

        project["devices"][clean_name] = dev_dict

    # Extract links
    links_raw = data.get("links") or (data.get("topology", {}).get("links") if isinstance(data.get("topology"), dict) else None) or []
    if isinstance(links_raw, dict):
        links_raw = [{"id": k, **v} for k, v in links_raw.items()]

    link_counter = 1
    used_endpoints: Set[Tuple[str, int]] = set()

    for l_raw in links_raw:
        dev_a, port_a = None, None
        dev_b, port_b = None, None

        if isinstance(l_raw, (list, tuple)) and len(l_raw) >= 2:
            # GNS3 style: [["node1", "port1"], ["node2", "port2"]]
            end1, end2 = l_raw[0], l_raw[1]
            if isinstance(end1, (list, tuple)) and isinstance(end2, (list, tuple)):
                d_a, p_a = str(end1[0]), str(end1[1])
                d_b, p_b = str(end2[0]), str(end2[1])
                dev_a = node_id_to_name.get(d_a, d_a)
                dev_b = node_id_to_name.get(d_b, d_b)
                port_a = get_or_allocate_port(node_intf_map.setdefault(dev_a, {}), p_a)
                port_b = get_or_allocate_port(node_intf_map.setdefault(dev_b, {}), p_b)
        elif isinstance(l_raw, dict):
            # CML 2.x style: n1, i1, n2, i2
            if "n1" in l_raw and "n2" in l_raw:
                d1_id = str(l_raw["n1"])
                d2_id = str(l_raw["n2"])
                i1_id = str(l_raw.get("i1") or "1")
                i2_id = str(l_raw.get("i2") or "1")

                dev_a = node_id_to_name.get(d1_id, d1_id)
                dev_b = node_id_to_name.get(d2_id, d2_id)
                port_a = get_or_allocate_port(node_intf_map.setdefault(dev_a, {}), i1_id)
                port_b = get_or_allocate_port(node_intf_map.setdefault(dev_b, {}), i2_id)
            elif "node_a" in l_raw and "node_b" in l_raw:
                d_a = str(l_raw["node_a"])
                d_b = str(l_raw["node_b"])
                i_a = str(l_raw.get("interface_a") or "1")
                i_b = str(l_raw.get("interface_b") or "1")
                dev_a = node_id_to_name.get(d_a, d_a)
                dev_b = node_id_to_name.get(d_b, d_b)
                port_a = get_or_allocate_port(node_intf_map.setdefault(dev_a, {}), i_a)
                port_b = get_or_allocate_port(node_intf_map.setdefault(dev_b, {}), i_b)
            elif "endpoints" in l_raw and isinstance(l_raw["endpoints"], list) and len(l_raw["endpoints"]) >= 2:
                ep1, ep2 = l_raw["endpoints"][0], l_raw["endpoints"][1]
                d1 = str(ep1.get("node_id") or ep1.get("node"))
                d2 = str(ep2.get("node_id") or ep2.get("node"))
                p1 = str(ep1.get("port_number") or ep1.get("interface") or "1")
                p2 = str(ep2.get("port_number") or ep2.get("interface") or "1")
                dev_a = node_id_to_name.get(d1, d1)
                dev_b = node_id_to_name.get(d2, d2)
                port_a = get_or_allocate_port(node_intf_map.setdefault(dev_a, {}), p1)
                port_b = get_or_allocate_port(node_intf_map.setdefault(dev_b, {}), p2)

        if dev_a and dev_b and dev_a in project["devices"] and dev_b in project["devices"] and dev_a != dev_b:
            if f"{dev_a}-eth{port_a}" not in project["devices"][dev_a]["config"]["interfaces"]:
                project["devices"][dev_a]["config"]["interfaces"][f"{dev_a}-eth{port_a}"] = {}
            if f"{dev_b}-eth{port_b}" not in project["devices"][dev_b]["config"]["interfaces"]:
                project["devices"][dev_b]["config"]["interfaces"][f"{dev_b}-eth{port_b}"] = {}

            ep_a = (dev_a, port_a)
            ep_b = (dev_b, port_b)
            if ep_a not in used_endpoints and ep_b not in used_endpoints:
                used_endpoints.add(ep_a)
                used_endpoints.add(ep_b)

                project["links"][f"link_{link_counter}"] = {
                    "a": {"dev": dev_a, "port": port_a},
                    "b": {"dev": dev_b, "port": port_b},
                    "params": {"bw": 100, "delay": "1ms", "loss": 0, "medium": "wire"},
                }
                link_counter += 1

    return project


def export_cml_yaml(project: Dict[str, Any]) -> str:
    """Export NetLab project into Cisco Modeling Labs (CML) / GNS3 compatible YAML."""
    cml_doc: Dict[str, Any] = {
        "lab": {
            "title": project.get("name", "netlab_topology"),
            "description": project.get("notes", "Converted from NetLab"),
            "version": "0.0.1",
        },
        "nodes": [],
        "links": [],
    }

    cml_node_defs = {
        "router": "csr1000v",
        "switch": "iosv-l2",
        "host": "desktop",
        "laptop": "desktop",
        "workstation": "desktop",
        "ipphone": "desktop",
        "smartphone": "desktop",
        "server": "server",
        "wifiap": "external",
        "p4switch": "external",
        "sdnrouter": "csr1000v",
    }

    dev_to_node_id: Dict[str, str] = {}
    port_to_intf_id: Dict[Tuple[str, int], str] = {}

    devices = project.get("devices") or {}
    for idx, (dev_name, dev) in enumerate(devices.items()):
        node_id = f"n{idx}"
        dev_to_node_id[dev_name] = node_id
        dev_type = dev.get("type", "router")

        node_dict: Dict[str, Any] = {
            "id": node_id,
            "label": dev_name,
            "node_definition": cml_node_defs.get(dev_type, "csr1000v"),
            "x": dev.get("x", 100 + (idx * 100)),
            "y": dev.get("y", 100),
            "configuration": generate_cisco_ios_config(dev_name, dev),
            "interfaces": [],
        }

        cfg = dev.get("config") or {}
        interfaces = cfg.get("interfaces") or {}
        for if_idx, ifn in enumerate(sorted(interfaces.keys())):
            m = re.search(r"-eth(\d+)", ifn)
            port_num = int(m.group(1)) if m else (if_idx + 1)
            intf_id = f"i{if_idx}"
            port_to_intf_id[(dev_name, port_num)] = intf_id

            cisco_name = netlab_port_to_cisco_name(port_num, dev_type)
            node_dict["interfaces"].append({
                "id": intf_id,
                "label": cisco_name,
                "slot": if_idx,
            })

        cml_doc["nodes"].append(node_dict)

    # Links
    links = project.get("links") or {}
    for idx, (lid, l) in enumerate(links.items()):
        dev_a = l["a"]["dev"]
        port_a = l["a"]["port"]
        dev_b = l["b"]["dev"]
        port_b = l["b"]["port"]

        n1 = dev_to_node_id.get(dev_a)
        n2 = dev_to_node_id.get(dev_b)
        i1 = port_to_intf_id.get((dev_a, port_a))
        i2 = port_to_intf_id.get((dev_b, port_b))

        # If interface wasn't mapped in node interfaces list, allocate on the fly
        if not i1 and n1:
            i1 = f"i_{port_a}"
        if not i2 and n2:
            i2 = f"i_{port_b}"

        if n1 and n2 and i1 and i2:
            cml_doc["links"].append({
                "id": f"l{idx}",
                "n1": n1,
                "i1": i1,
                "n2": n2,
                "i2": i2,
            })

    return yaml.dump(cml_doc, sort_keys=False, default_flow_style=False)
