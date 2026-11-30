"""Containerlab (.clab.yml) topology converter for NetLab.

Supports exporting NetLab topologies to modern Containerlab YAML files (FRR routers,
Open vSwitch bridges, Linux hosts/servers, links) and importing Containerlab YAML files
into NetLab project schema.
"""

from __future__ import annotations

import re
from typing import Any, Dict, List, Set, Tuple
import yaml

from lab.converters.utils import (
    classify_device_type,
    get_or_allocate_port,
    sanitize_device_name,
)
from lab.model import empty_project, validate_project


def export_containerlab(project: Dict[str, Any]) -> str:
    """Export a NetLab project dictionary into Containerlab YAML (.clab.yml) string."""
    if not isinstance(project, dict):
        raise ValueError("Invalid project: expected a dictionary")

    proj_name = project.get("name") or "netlab_topology"
    clean_name = re.sub(r"[^a-zA-Z0-9_-]", "_", str(proj_name)).lower()[:32] or "netlab_lab"

    nodes_dict: Dict[str, Any] = {}
    links_list: List[Dict[str, Any]] = []

    devices = project.get("devices") or {}
    for dev_name, dev in sorted(devices.items()):
        dev_type = dev.get("type", "router")
        dev_id = dev.get("id", 1)
        x_val = dev.get("x", 100)
        y_val = dev.get("y", 100)
        cfg = dev.get("config") or {}

        node_entry: Dict[str, Any] = {
            "labels": {
                "netlab.type": dev_type,
                "netlab.id": str(dev_id),
                "netlab.x": str(x_val),
                "netlab.y": str(y_val),
            }
        }

        if dev_type == "router":
            node_entry["kind"] = "linux"
            node_entry["image"] = "frrouting/frr:latest"
        elif dev_type == "switch":
            node_entry["kind"] = "ovs-bridge"
        elif dev_type == "server":
            node_entry["kind"] = "linux"
            node_entry["image"] = "alpine:latest"
        elif dev_type == "p4switch":
            node_entry["kind"] = "linux"
            node_entry["image"] = "p4lang/behavioral-model:no-pi"
        elif dev_type == "wifiap":
            node_entry["kind"] = "linux"
            node_entry["image"] = "alpine:latest"
        elif dev_type == "sdnrouter":
            node_entry["kind"] = "linux"
            node_entry["image"] = "frrouting/frr:latest"
        else:
            # host
            node_entry["kind"] = "linux"
            node_entry["image"] = "alpine:latest"

        # Record gateway in labels if present
        if cfg.get("gateway"):
            node_entry["labels"]["netlab.gateway"] = str(cfg["gateway"])

        nodes_dict[dev_name] = node_entry

    links = project.get("links") or {}
    for lid, link in sorted(links.items()):
        dev_a = link.get("a", {}).get("dev")
        port_a = link.get("a", {}).get("port", 1)
        dev_b = link.get("b", {}).get("dev")
        port_b = link.get("b", {}).get("port", 1)

        if not dev_a or not dev_b:
            continue

        ep_a = f"{dev_a}:eth{port_a}"
        ep_b = f"{dev_b}:eth{port_b}"
        link_entry: Dict[str, Any] = {
            "endpoints": [ep_a, ep_b]
        }

        params = link.get("params")
        if isinstance(params, dict):
            vars_dict: Dict[str, Any] = {}
            if "bw" in params:
                vars_dict["bw"] = params["bw"]
            if "delay" in params:
                vars_dict["delay"] = str(params["delay"])
            if "loss" in params and params["loss"]:
                vars_dict["loss"] = params["loss"]
            if vars_dict:
                link_entry["vars"] = vars_dict

        links_list.append(link_entry)

    doc: Dict[str, Any] = {
        "name": clean_name,
        "topology": {
            "nodes": nodes_dict,
            "links": links_list,
        },
    }

    return yaml.dump(doc, sort_keys=False, default_flow_style=False)


def import_containerlab(yaml_str: str) -> Dict[str, Any]:
    """Import a Containerlab YAML string (.clab.yml) and convert it into a NetLab project."""
    if not yaml_str or not str(yaml_str).strip():
        raise ValueError("Empty Containerlab YAML content")

    try:
        data = yaml.safe_load(yaml_str)
    except yaml.YAMLError as exc:
        raise ValueError(f"Containerlab YAML parse error: {exc}") from exc

    if not isinstance(data, dict):
        raise ValueError("Invalid Containerlab YAML: top-level structure must be a mapping")

    raw_name = data.get("name") or "clab_topology"
    clean_proj_name = re.sub(r"[^a-zA-Z0-9_-]", "_", str(raw_name)).lower()[:32] or "clab_topo"
    project = empty_project(clean_proj_name)

    topo = data.get("topology")
    if not isinstance(topo, dict):
        # Fallback if nodes are declared directly at top level
        topo = data

    nodes_raw = topo.get("nodes") or {}
    existing_names: Set[str] = set()
    name_map: Dict[str, str] = {}  # raw_node_name -> sanitized netlab name
    node_port_map: Dict[str, Dict[str, int]] = {}  # clean_name -> {intf_name: port_num}

    dev_counter = 1
    if isinstance(nodes_raw, dict):
        node_items = list(nodes_raw.items())
    elif isinstance(nodes_raw, list):
        node_items = [(n.get("name", f"n{i+1}"), n) for i, n in enumerate(nodes_raw)]
    else:
        node_items = []

    for raw_name_key, node_def in node_items:
        if not isinstance(node_def, dict):
            node_def = {}
        raw_str = str(raw_name_key).strip()
        kind = str(node_def.get("kind") or "").lower()
        image = str(node_def.get("image") or "").lower()
        labels = node_def.get("labels") or {}
        if not isinstance(labels, dict):
            labels = {}

        # 1. Device Type Classification
        if labels.get("netlab.type") in ("router", "switch", "host", "server", "p4switch", "wifiap", "sdnrouter", "laptop", "workstation", "tablet", "ipphone", "smartphone", "iot"):
            dev_type = str(labels["netlab.type"])
        elif "server" in image or "nginx" in image or "http" in image or raw_str.lower().startswith(("srv", "server")):
            dev_type = "server"
        elif kind in ("frr", "crpd", "ceos", "sros", "vr-sros", "xrv", "csr1000v") or "frr" in image or "router" in kind or raw_str.lower().startswith("r"):
            dev_type = "router"
        elif kind in ("ovs-bridge", "bridge", "openvswitch") or "ovs" in image or "switch" in kind or raw_str.lower().startswith(("s", "leaf", "spine", "bridge")):
            dev_type = "switch"
        elif "p4" in kind or "p4" in image or "bmv2" in image:
            dev_type = "p4switch"
        else:
            dev_type = classify_device_type(kind, image, raw_str)

        clean_name = sanitize_device_name(raw_str, existing_names, dev_type)
        name_map[raw_str] = clean_name
        name_map[raw_str.lower()] = clean_name
        node_port_map[clean_name] = {}

        # Coordinates
        x_val = 120 + ((dev_counter - 1) % 4) * 200
        y_val = 140 + ((dev_counter - 1) // 4) * 160
        if "netlab.x" in labels:
            try:
                x_val = int(float(labels["netlab.x"]))
            except (ValueError, TypeError):
                pass
        if "netlab.y" in labels:
            try:
                y_val = int(float(labels["netlab.y"]))
            except (ValueError, TypeError):
                pass

        dev_entry: Dict[str, Any] = {
            "type": dev_type,
            "id": dev_counter,
            "x": x_val,
            "y": y_val,
            "config": {
                "interfaces": {},
            },
        }

        if dev_type == "router":
            dev_entry["config"]["daemons"] = ["ospfd"]
        if "netlab.gateway" in labels:
            dev_entry["config"]["gateway"] = str(labels["netlab.gateway"])

        project["devices"][clean_name] = dev_entry
        dev_counter += 1

    # Extract Links
    links_raw = topo.get("links") or []
    link_counter = 1
    used_endpoints: Set[Tuple[str, int]] = set()

    for l_raw in links_raw:
        if not isinstance(l_raw, dict):
            continue
        endpoints = l_raw.get("endpoints")
        if not endpoints or not isinstance(endpoints, list) or len(endpoints) < 2:
            continue

        ep1 = str(endpoints[0]).strip()
        ep2 = str(endpoints[1]).strip()

        def resolve_endpoint(ep: str) -> Tuple[str, int]:
            parts = ep.split(":", 1)
            if len(parts) == 2:
                n_str, if_str = parts[0].strip(), parts[1].strip()
            else:
                n_str, if_str = ep.strip(), "eth1"

            clean_n = name_map.get(n_str) or name_map.get(n_str.lower())
            if not clean_n:
                # Add node on the fly if not in nodes section
                clean_n = sanitize_device_name(n_str, existing_names, "host")
                name_map[n_str] = clean_n
                name_map[n_str.lower()] = clean_n
                node_port_map[clean_n] = {}
                project["devices"][clean_n] = {
                    "type": "host",
                    "id": len(project["devices"]) + 1,
                    "x": 100 + len(project["devices"]) * 60,
                    "y": 200,
                    "config": {"interfaces": {}},
                }

            port_num = get_or_allocate_port(node_port_map[clean_n], if_str)
            return clean_n, port_num

        dev_a, port_a = resolve_endpoint(ep1)
        dev_b, port_b = resolve_endpoint(ep2)

        if dev_a == dev_b:
            continue

        # Prevent duplicate endpoint port assignments
        while (dev_a, port_a) in used_endpoints:
            port_a += 1
            node_port_map[dev_a][f"eth{port_a}"] = port_a
        while (dev_b, port_b) in used_endpoints:
            port_b += 1
            node_port_map[dev_b][f"eth{port_b}"] = port_b

        used_endpoints.add((dev_a, port_a))
        used_endpoints.add((dev_b, port_b))

        # Register interfaces
        if_a_name = f"{dev_a}-eth{port_a}"
        if_b_name = f"{dev_b}-eth{port_b}"
        project["devices"][dev_a]["config"]["interfaces"].setdefault(if_a_name, {})
        project["devices"][dev_b]["config"]["interfaces"].setdefault(if_b_name, {})

        # Link parameters
        vars_dict = l_raw.get("vars") or l_raw.get("params") or {}
        bw_val = vars_dict.get("bw", 100)
        delay_val = str(vars_dict.get("delay", "2ms"))
        loss_val = float(vars_dict.get("loss", 0))

        lid = f"l{link_counter}"
        project["links"][lid] = {
            "a": {"dev": dev_a, "port": port_a},
            "b": {"dev": dev_b, "port": port_b},
            "params": {
                "bw": bw_val,
                "delay": delay_val,
                "jitter": "0ms",
                "loss": loss_val,
                "queue": 1000,
            },
            "up": True,
        }
        link_counter += 1

    # Validate and normalize project
    errors = validate_project(project)
    if errors:
        # Re-index ids if necessary
        for idx, (_, dev) in enumerate(project["devices"].items(), start=1):
            dev["id"] = idx

    return project
