"""Cisco pyATS and Genie YAML Testbed Exporter for NetLab Topologies.

Generates a fully compliant pyATS / Genie testbed YAML configuration
ready for automated testing, device connectivity, and topology verification.
"""

from __future__ import annotations

import re
from typing import Any, Dict, List, Optional, Tuple
from urllib.parse import urlparse
import yaml


def _parse_server_url(server_url: str) -> Tuple[str, str, int]:
    """Parses a server URL into (protocol, host, port)."""
    parsed = urlparse(server_url or "http://127.0.0.1:8000")
    protocol = parsed.scheme or "http"
    host = parsed.hostname or "127.0.0.1"
    if parsed.port:
        port = parsed.port
    elif protocol == "https":
        port = 443
    elif "8000" in (server_url or ""):
        port = 8000
    else:
        port = 80
    return protocol, host, port


def _classify_pyats_device(dtype: str) -> Tuple[str, str, str, str]:
    """Returns (pyats_type, pyats_os, pyats_platform, pyats_series) based on NetLab device type."""
    dt = (dtype or "router").lower().strip()
    if dt in ("router", "cisco_router", "frr"):
        return "router", "ios", "ios", "c7200"
    if dt in ("switch", "cisco_switch", "ovs", "bridge"):
        return "switch", "ios", "ios", "catalyst"
    if dt in ("host", "pc", "client"):
        return "host", "linux", "linux", "generic_host"
    if dt in ("server", "srv"):
        return "server", "linux", "linux", "generic_server"
    if dt in ("p4", "bmv2", "p4_switch"):
        return "p4_switch", "bmv2", "p4", "simple_switch"
    if dt in ("controller", "sdn", "ryu"):
        return "controller", "linux", "ryu", "openflow_controller"
    if dt in ("ap", "wifi_ap", "access_point"):
        return "access_point", "linux", "wifi", "ap_controller"
    return dt, "generic", "generic", "generic_device"


def _parse_link_endpoints(link: Dict[str, Any]) -> Tuple[str, int, str, int]:
    """Extracts (dev_a, port_a, dev_b, port_b) from a NetLab link definition."""
    a = link.get("a")
    b = link.get("b")
    if isinstance(a, dict) and isinstance(b, dict):
        return (
            str(a.get("dev") or ""),
            int(a.get("port") or 1),
            str(b.get("dev") or ""),
            int(b.get("port") or 1),
        )
    return (
        str(link.get("src") or link.get("dev_a") or ""),
        int(link.get("src_port") or link.get("port_a") or 1),
        str(link.get("dst") or link.get("dev_b") or ""),
        int(link.get("dst_port") or link.get("port_b") or 1),
    )


def export_pyats_testbed(
    project: Dict[str, Any],
    server_url: str = "http://127.0.0.1:8000",
) -> str:
    """Generates valid Cisco pyATS / Genie YAML testbed format from a NetLab project.

    Args:
        project: NetLab project dictionary containing devices, links, and metadata.
        server_url: Base URL of the NetLab server for CLI/REST automation endpoints.

    Returns:
        YAML formatted string adhering to Cisco pyATS testbed schema.
    """
    proj = project or {}
    raw_name = proj.get("name") or "netlab_topology"
    proj_name = re.sub(r"[^a-zA-Z0-9_\-]", "_", str(raw_name))

    protocol, host, port = _parse_server_url(server_url)
    clean_server_url = f"{protocol}://{host}:{port}" if (protocol == "http" and port != 80) or (protocol == "https" and port != 443) else f"{protocol}://{host}"

    testbed_dict: Dict[str, Any] = {
        "testbed": {
            "name": proj_name,
            "servers": {
                "netlab": {
                    "address": host,
                    "port": port,
                    "protocol": protocol,
                    "url": clean_server_url,
                }
            },
            "credentials": {
                "default": {
                    "username": "cisco",
                    "password": "cisco",
                },
                "enable": {
                    "password": "cisco",
                },
            },
        },
        "devices": {},
        "topology": {},
    }

    raw_devices = proj.get("devices") or {}
    raw_links = proj.get("links") or {}

    # Map device + port -> link_id and peer endpoint
    port_to_link: Dict[Tuple[str, int], Tuple[str, str, int]] = {}
    for lid, link in sorted(raw_links.items()):
        dev_a, port_a, dev_b, port_b = _parse_link_endpoints(link)
        if dev_a and dev_b:
            port_to_link[(dev_a, port_a)] = (lid, dev_b, port_b)
            port_to_link[(dev_b, port_b)] = (lid, dev_a, port_a)

    # Process all devices
    for dname, dev in sorted(raw_devices.items()):
        cfg = dev.get("config") or {}
        dtype = dev.get("type", "router")
        pyats_type, pyats_os, pyats_platform, pyats_series = _classify_pyats_device(dtype)

        cli_endpoint = f"/api/device/{dname}/cli/exec"
        ws_proto = "wss" if protocol == "https" else "ws"
        cli_ws_url = f"{ws_proto}://{host}:{port}/ws/device/{dname}/cli"

        dev_entry: Dict[str, Any] = {
            "alias": dname,
            "type": pyats_type,
            "os": pyats_os,
            "platform": pyats_platform,
            "series": pyats_series,
            "connections": {
                "cli": {
                    "protocol": protocol,
                    "ip": host,
                    "port": port,
                    "arguments": {
                        "endpoint": cli_endpoint,
                        "method": "POST",
                        "ws_url": cli_ws_url,
                    },
                },
                "rest": {
                    "protocol": protocol,
                    "ip": host,
                    "port": port,
                },
            },
            "custom": {
                "id": dev.get("id"),
                "device_type": dtype,
                "x": dev.get("x"),
                "y": dev.get("y"),
            },
            "interfaces": {},
        }

        # Include custom routing/startup attributes if available
        if "daemons" in cfg:
            dev_entry["custom"]["daemons"] = cfg.get("daemons")
        if "startup" in cfg:
            dev_entry["custom"]["startup"] = cfg.get("startup")
        if "gateway" in cfg:
            dev_entry["custom"]["gateway"] = cfg.get("gateway")

        # Process interfaces
        ifaces = cfg.get("interfaces") or {}
        seen_ports: set[int] = set()

        for idx, (if_name, if_data) in enumerate(sorted(ifaces.items()), start=1):
            if_entry: Dict[str, Any] = {
                "type": "ethernet",
            }
            if isinstance(if_data, dict):
                if if_data.get("ip"):
                    if_entry["ipv4"] = str(if_data["ip"])
                if if_data.get("ipv6"):
                    if_entry["ipv6"] = str(if_data["ipv6"])
                if if_data.get("mac"):
                    if_entry["mac"] = str(if_data["mac"])

            # Infer port number from name (e.g. eth1, port1, GigabitEthernet0/1)
            port_num = idx
            m = re.search(r"(\d+)$", if_name)
            if m:
                port_num = int(m.group(1))

            seen_ports.add(port_num)

            # Match link if connected
            if (dname, port_num) in port_to_link:
                lid, _, _ = port_to_link[(dname, port_num)]
                if_entry["link"] = lid

            dev_entry["interfaces"][if_name] = if_entry

        # If links refer to ports that weren't in config.interfaces, add interface stubs
        for (ldev, lport), (lid, _, _) in sorted(port_to_link.items()):
            if ldev == dname and lport not in seen_ports:
                stub_if_name = f"{dname}-eth{lport}"
                dev_entry["interfaces"][stub_if_name] = {
                    "type": "ethernet",
                    "link": lid,
                }
                seen_ports.add(lport)

        testbed_dict["devices"][dname] = dev_entry

    # Process topology links
    for lid, link in sorted(raw_links.items()):
        dev_a, port_a, dev_b, port_b = _parse_link_endpoints(link)
        if not (dev_a and dev_b):
            continue

        # Find interface name for dev_a
        dev_a_entry = testbed_dict["devices"].get(dev_a, {})
        if_name_a = None
        for iname, idata in dev_a_entry.get("interfaces", {}).items():
            if idata.get("link") == lid:
                if_name_a = iname
                break
        if not if_name_a:
            if_name_a = f"{dev_a}-eth{port_a}"

        # Find interface name for dev_b
        dev_b_entry = testbed_dict["devices"].get(dev_b, {})
        if_name_b = None
        for iname, idata in dev_b_entry.get("interfaces", {}).items():
            if idata.get("link") == lid:
                if_name_b = iname
                break
        if not if_name_b:
            if_name_b = f"{dev_b}-eth{port_b}"

        topo_entry: Dict[str, Any] = {
            "interfaces": [f"{dev_a}.{if_name_a}", f"{dev_b}.{if_name_b}"],
        }

        params = link.get("params") or {}
        topo_entry["custom"] = {
            "bandwidth": params.get("bw", 100),
            "delay": params.get("delay", "0ms"),
            "jitter": params.get("jitter", "0ms"),
            "loss": params.get("loss", 0),
            "queue": params.get("queue", 1000),
            "up": link.get("up", True),
        }

        testbed_dict["topology"][lid] = topo_entry

    header = (
        "# =============================================================================\n"
        f"# Cisco pyATS / Genie Testbed YAML: {proj_name}\n"
        "# Automatically generated by NetLab pyATS Exporter\n"
        "# =============================================================================\n\n"
    )

    yaml_content = yaml.dump(testbed_dict, sort_keys=False, default_flow_style=False)
    return header + yaml_content
