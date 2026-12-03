"""GraphML topology converter for NetLab (Academic & Gephi/yEd GraphML).

Supports exporting NetLab topologies to GraphML with yEd visual graphics and importing
standard GraphML topologies into NetLab project schema.
"""

from __future__ import annotations

import re
from typing import Any, Dict, List, Optional, Set, Tuple
import xml.etree.ElementTree as ET
from xml.sax.saxutils import escape

from lab.converters.utils import (
    classify_device_type,
    get_or_allocate_port,
    sanitize_device_name,
)
from lab.model import empty_project, validate_project

GRAPHML_NS = "http://graphml.graphdrawing.org/xmlns"
YFILES_NS = "http://www.yworks.com/xml/yfilescommon/1.0/graphml"
YED_NS = "http://www.yworks.com/xml/yed/3"


def _xml_attr(val: Any) -> str:
    return escape(str(val), {'"': "&quot;", "'": "&apos;"})


def export_graphml(project: Dict[str, Any]) -> str:
    """Export NetLab project dictionary into standard academic and Gephi/yEd GraphML XML format."""
    if not isinstance(project, dict):
        raise ValueError("Invalid project: expected a dictionary")

    proj_name = project.get("name") or "netlab_topology"
    clean_name = re.sub(r"[^a-zA-Z0-9_-]", "_", str(proj_name)).lower()[:32] or "netlab_topo"

    lines: List[str] = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        '<graphml xmlns="http://graphml.graphdrawing.org/xmlns"',
        '         xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance"',
        '         xmlns:y="http://www.yworks.com/xml/yfilescommon/1.0/graphml"',
        '         xmlns:yed="http://www.yworks.com/xml/yed/3"',
        '         xsi:schemaLocation="http://graphml.graphdrawing.org/xmlns',
        '         http://graphml.graphdrawing.org/xmlns/1.0/graphml.xsd">',
        '  <!-- NetLab GraphML Keys Definition -->',
        '  <key id="d_label" for="node" attr.name="label" attr.type="string"/>',
        '  <key id="d_type" for="node" attr.name="type" attr.type="string"/>',
        '  <key id="d_x" for="node" attr.name="x" attr.type="double"/>',
        '  <key id="d_y" for="node" attr.name="y" attr.type="double"/>',
        '  <key id="d_ips" for="node" attr.name="ips" attr.type="string"/>',
        '  <key id="d_graphics" for="node" yfiles.type="nodegraphics"/>',
        '  <key id="d_port_a" for="edge" attr.name="port_a" attr.type="int"/>',
        '  <key id="d_port_b" for="edge" attr.name="port_b" attr.type="int"/>',
        '  <key id="d_bw" for="edge" attr.name="bw" attr.type="double"/>',
        '  <key id="d_delay" for="edge" attr.name="delay" attr.type="string"/>',
        f'  <graph id="{_xml_attr(clean_name)}" edgedefault="undirected">',
    ]

    # Node styling map (for yEd visual editor)
    color_map = {
        "router": ("#DBEAFE", "#2563EB", "roundrectangle"),
        "switch": ("#E0E7FF", "#4F46E5", "rectangle"),
        "host": ("#DCFCE7", "#16A34A", "ellipse"),
        "laptop": ("#DCFCE7", "#16A34A", "ellipse"),
        "workstation": ("#DCFCE7", "#16A34A", "ellipse"),
        "tablet": ("#DCFCE7", "#16A34A", "ellipse"),
        "ipphone": ("#DCFCE7", "#16A34A", "ellipse"),
        "smartphone": ("#DCFCE7", "#16A34A", "ellipse"),
        "iot": ("#DCFCE7", "#16A34A", "ellipse"),
        "server": ("#FEF3C7", "#D97706", "rectangle3d"),
        "wifiap": ("#FFEDD5", "#EA580C", "hexagon"),
        "p4switch": ("#F3E8FF", "#9333EA", "diamond"),
        "sdnrouter": ("#CCFBF1", "#0D9488", "trapezoid"),
    }

    devices = project.get("devices") or {}
    for dev_name, dev in sorted(devices.items()):
        dev_type = dev.get("type", "router")
        x_val = float(dev.get("x", 120))
        y_val = float(dev.get("y", 120))
        cfg = dev.get("config") or {}
        interfaces = cfg.get("interfaces") or {}
        ips = [str(ic.get("ip")) for ic in interfaces.values() if ic and ic.get("ip")]
        ips_str = ", ".join(ips)

        fill_color, border_color, shape_type = color_map.get(
            dev_type, ("#E2E8F0", "#475569", "rectangle")
        )

        lines.extend([
            f'    <node id="{_xml_attr(dev_name)}">',
            f'      <data key="d_label">{escape(str(dev_name))}</data>',
            f'      <data key="d_type">{escape(str(dev_type))}</data>',
            f'      <data key="d_x">{x_val:.1f}</data>',
            f'      <data key="d_y">{y_val:.1f}</data>',
            f'      <data key="d_ips">{escape(ips_str)}</data>',
            '      <data key="d_graphics">',
            '        <y:ShapeNode>',
            f'          <y:Geometry x="{x_val:.1f}" y="{y_val:.1f}" width="65.0" height="42.0"/>',
            f'          <y:Fill color="{fill_color}" transparent="false"/>',
            f'          <y:BorderStyle color="{border_color}" type="line" width="1.5"/>',
            f'          <y:NodeLabel alignment="center" fontFamily="Helvetica" fontSize="11" textColor="#1E293B">{escape(str(dev_name))}</y:NodeLabel>',
            f'          <y:Shape type="{shape_type}"/>',
            '        </y:ShapeNode>',
            '      </data>',
            '    </node>',
        ])

    links = project.get("links") or {}
    for lid, link in sorted(links.items()):
        dev_a = link.get("a", {}).get("dev")
        port_a = link.get("a", {}).get("port", 1)
        dev_b = link.get("b", {}).get("dev")
        port_b = link.get("b", {}).get("port", 1)

        if not dev_a or not dev_b:
            continue

        params = link.get("params") or {}
        bw_val = params.get("bw", 100)
        delay_val = params.get("delay", "2ms")

        lines.extend([
            f'    <edge id="{_xml_attr(lid)}" source="{_xml_attr(dev_a)}" target="{_xml_attr(dev_b)}">',
            f'      <data key="d_port_a">{port_a}</data>',
            f'      <data key="d_port_b">{port_b}</data>',
            f'      <data key="d_bw">{bw_val}</data>',
            f'      <data key="d_delay">{escape(str(delay_val))}</data>',
            '    </edge>',
        ])

    lines.extend([
        '  </graph>',
        '</graphml>',
        '',
    ])

    return "\n".join(lines)


def _strip_ns(tag: str) -> str:
    """Return local tag name stripped of XML namespace."""
    if "}" in tag:
        return tag.split("}", 1)[1]
    return tag


def import_graphml(xml_str: str) -> Dict[str, Any]:
    """Import GraphML XML format (Gephi, yEd, academic topologies) into NetLab project schema."""
    if not xml_str or not str(xml_str).strip():
        raise ValueError("Empty GraphML XML content")

    try:
        root = ET.fromstring(xml_str)
    except ET.ParseError as pe:
        raise ValueError(f"GraphML XML parse error: {pe}") from pe

    # Key definitions mapping
    # id -> attr_name (e.g. 'd_label' -> 'label', 'd_type' -> 'type')
    key_map: Dict[str, str] = {}
    for elem in root.iter():
        if _strip_ns(elem.tag) == "key":
            k_id = elem.attrib.get("id")
            attr_name = elem.attrib.get("attr.name") or elem.attrib.get("yfiles.type") or k_id
            if k_id and attr_name:
                key_map[k_id] = attr_name.lower()

    # Find graph
    graph_elem = None
    for elem in root.iter():
        if _strip_ns(elem.tag) == "graph":
            graph_elem = elem
            break

    if graph_elem is None:
        raise ValueError("Invalid GraphML: no <graph> element found")

    graph_id = graph_elem.attrib.get("id") or "graphml_topology"
    clean_name = re.sub(r"[^a-zA-Z0-9_-]", "_", str(graph_id)).lower()[:32] or "graphml_topo"
    project = empty_project(clean_name)

    existing_names: Set[str] = set()
    node_id_map: Dict[str, str] = {}  # graphml node id -> clean NetLab name
    node_port_map: Dict[str, Dict[str, int]] = {}

    dev_counter = 1

    # Extract Nodes
    for elem in graph_elem:
        if _strip_ns(elem.tag) != "node":
            continue

        raw_id = elem.attrib.get("id") or f"n{dev_counter}"
        label_val = None
        type_val = None
        x_val: Optional[float] = None
        y_val: Optional[float] = None
        ips_val: Optional[str] = None

        # Inspect data elements
        for child in elem:
            if _strip_ns(child.tag) == "data":
                k_ref = child.attrib.get("key", "")
                mapped = key_map.get(k_ref, k_ref.lower())
                text_content = (child.text or "").strip()

                if mapped in ("label", "d_label", "name", "node_label"):
                    label_val = text_content
                elif mapped in ("type", "d_type", "device_type", "node_type"):
                    type_val = text_content
                elif mapped in ("x", "d_x", "pos_x"):
                    try:
                        x_val = float(text_content)
                    except ValueError:
                        pass
                elif mapped in ("y", "d_y", "pos_y"):
                    try:
                        y_val = float(text_content)
                    except ValueError:
                        pass
                elif mapped in ("ips", "d_ips", "ip"):
                    ips_val = text_content

                # Check for yEd ShapeNode geometry inside data
                for sub in child.iter():
                    sub_tag = _strip_ns(sub.tag)
                    if sub_tag == "Geometry":
                        if "x" in sub.attrib and x_val is None:
                            try:
                                x_val = float(sub.attrib["x"])
                            except ValueError:
                                pass
                        if "y" in sub.attrib and y_val is None:
                            try:
                                y_val = float(sub.attrib["y"])
                            except ValueError:
                                pass
                    elif sub_tag == "NodeLabel" and not label_val:
                        label_val = (sub.text or "").strip()

        candidate_name = label_val or raw_id
        dev_type = classify_device_type(type_val or "", "", candidate_name)
        clean_name = sanitize_device_name(candidate_name, existing_names, dev_type)

        node_id_map[raw_id] = clean_name
        node_id_map[str(raw_id).lower()] = clean_name
        node_port_map[clean_name] = {}

        if x_val is None:
            x_val = float(120 + ((dev_counter - 1) % 4) * 200)
        if y_val is None:
            y_val = float(140 + ((dev_counter - 1) // 4) * 160)

        dev_entry: Dict[str, Any] = {
            "type": dev_type,
            "id": dev_counter,
            "x": int(x_val),
            "y": int(y_val),
            "config": {
                "interfaces": {},
            },
        }

        if dev_type == "router":
            dev_entry["config"]["daemons"] = ["ospfd"]

        # If IPs were preserved in data
        if ips_val:
            for idx, ip_item in enumerate(ips_val.split(",")):
                ip_clean = ip_item.strip()
                if ip_clean:
                    p_num = idx + 1
                    if_name = f"{clean_name}-eth{p_num}"
                    dev_entry["config"]["interfaces"][if_name] = {"ip": ip_clean}
                    node_port_map[clean_name][f"eth{p_num}"] = p_num

        project["devices"][clean_name] = dev_entry
        dev_counter += 1

    # Extract Edges
    link_counter = 1
    used_endpoints: Set[Tuple[str, int]] = set()

    for elem in graph_elem:
        if _strip_ns(elem.tag) != "edge":
            continue

        source_raw = elem.attrib.get("source")
        target_raw = elem.attrib.get("target")

        if not source_raw or not target_raw:
            continue

        dev_a = node_id_map.get(source_raw) or node_id_map.get(source_raw.lower())
        dev_b = node_id_map.get(target_raw) or node_id_map.get(target_raw.lower())

        if not dev_a or not dev_b or dev_a == dev_b:
            continue

        port_a: Optional[int] = None
        port_b: Optional[int] = None
        bw_val = 100
        delay_val = "2ms"

        for child in elem:
            if _strip_ns(child.tag) == "data":
                k_ref = child.attrib.get("key", "")
                mapped = key_map.get(k_ref, k_ref.lower())
                txt = (child.text or "").strip()

                if mapped in ("port_a", "d_port_a"):
                    try:
                        port_a = int(txt)
                    except ValueError:
                        pass
                elif mapped in ("port_b", "d_port_b"):
                    try:
                        port_b = int(txt)
                    except ValueError:
                        pass
                elif mapped in ("bw", "d_bw", "bandwidth"):
                    try:
                        bw_val = float(txt)
                    except ValueError:
                        pass
                elif mapped in ("delay", "d_delay", "latency"):
                    delay_val = txt or "2ms"

        if port_a is None:
            port_a = get_or_allocate_port(node_port_map[dev_a], f"eth{len(node_port_map[dev_a]) + 1}")
        if port_b is None:
            port_b = get_or_allocate_port(node_port_map[dev_b], f"eth{len(node_port_map[dev_b]) + 1}")

        # Ensure no endpoint collisions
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

        lid = f"l{link_counter}"
        project["links"][lid] = {
            "a": {"dev": dev_a, "port": port_a},
            "b": {"dev": dev_b, "port": port_b},
            "params": {
                "bw": bw_val,
                "delay": delay_val,
                "jitter": "0ms",
                "loss": 0,
                "queue": 1000,
            },
            "up": True,
        }
        link_counter += 1

    validate_project(project)
    return project
