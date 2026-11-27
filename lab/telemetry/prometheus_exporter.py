"""Prometheus / OpenMetrics text exposition exporter for NetLab.

Generates standards-compliant Prometheus metrics:
- netlab_device_up: Device operational status (1=up, 0=down)
- netlab_device_info: Device metadata
- netlab_interface_up: Interface operational status
- netlab_interface_rx_bytes_total / netlab_interface_tx_bytes_total
- netlab_interface_rx_drops_total / netlab_interface_tx_drops_total
- netlab_queue_depth_packets / netlab_queue_depth_bytes / netlab_queue_drops_total
- netlab_tcp_rtt_seconds / netlab_tcp_cwnd_packets / netlab_tcp_retransmissions_total
- netlab_bgp_session_up / netlab_bgp_prefixes_received / netlab_bgp_prefixes_advertised
"""

from __future__ import annotations

import re
from typing import Any, Dict, List, Optional, Tuple


def parse_link_endpoints(link: Dict[str, Any]) -> Tuple[str, int, str, int]:
    """Extracts (dev_a, port_a, dev_b, port_b) supporting both a/b dicts and src/dst styles."""
    a = link.get("a")
    b = link.get("b")
    if isinstance(a, dict) and isinstance(b, dict):
        dev_a = str(a.get("dev") or "")
        port_a = int(a.get("port") or 1)
        dev_b = str(b.get("dev") or "")
        port_b = int(b.get("port") or 1)
        return dev_a, port_a, dev_b, port_b
    dev_a = str(link.get("src") or link.get("dev_a") or "")
    port_a = int(link.get("src_port") or link.get("port_a") or 1)
    dev_b = str(link.get("dst") or link.get("dev_b") or "")
    port_b = int(link.get("dst_port") or link.get("port_b") or 1)
    return dev_a, port_a, dev_b, port_b


def _sanitize_label_value(val: Any) -> str:
    """Escapes quotes and backslashes in Prometheus label values."""
    s = str(val if val is not None else "")
    return s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


def _format_metric_line(name: str, labels: Dict[str, Any], value: Any) -> str:
    if labels:
        label_str = ",".join(f'{k}="{_sanitize_label_value(v)}"' for k, v in sorted(labels.items()))
        return f"{name}{{{label_str}}} {value}"
    return f"{name} {value}"


class PrometheusMetricsBuilder:
    """Helper to collect and serialize Prometheus/OpenMetrics lines with HELP & TYPE."""

    def __init__(self):
        self._metric_help: Dict[str, str] = {}
        self._metric_type: Dict[str, str] = {}
        self._samples: Dict[str, List[Tuple[Dict[str, Any], Any]]] = {}

    def register_metric(self, name: str, mtype: str, doc: str) -> None:
        if name not in self._metric_help:
            self._metric_help[name] = doc
            self._metric_type[name] = mtype
            self._samples[name] = []

    def add_sample(self, name: str, labels: Dict[str, Any], value: Any) -> None:
        if name not in self._samples:
            self._samples[name] = []
        self._samples[name].append((labels, value))

    def to_text(self) -> str:
        lines: List[str] = []
        for name, doc in self._metric_help.items():
            lines.append(f"# HELP {name} {doc}")
            lines.append(f"# TYPE {name} {self._metric_type.get(name, 'untyped')}")
            samples = self._samples.get(name, [])
            for labels, val in samples:
                lines.append(_format_metric_line(name, labels, val))
        return "\n".join(lines) + "\n"


def generate_metrics(
    project: Optional[Dict[str, Any]] = None,
    driver: Any = None,
    telemetry_manager: Any = None,
    telemetry: Any = None,
) -> str:
    """Generates OpenMetrics/Prometheus formatted text for the given project and driver."""
    builder = PrometheusMetricsBuilder()
    proj = project or {}
    devices = proj.get("devices") or {}
    links = proj.get("links") or {}

    # Register metric definitions
    builder.register_metric("netlab_device_up", "gauge", "Operational status of network device (1=up, 0=down)")
    builder.register_metric("netlab_device_info", "gauge", "Device metadata and hardware model details")
    builder.register_metric("netlab_interface_up", "gauge", "Operational status of interface (1=up, 0=down)")
    builder.register_metric("netlab_interface_rx_bytes_total", "counter", "Total bytes received on network interface")
    builder.register_metric("netlab_interface_tx_bytes_total", "counter", "Total bytes transmitted on network interface")
    builder.register_metric("netlab_interface_rx_packets_total", "counter", "Total packets received on interface")
    builder.register_metric("netlab_interface_tx_packets_total", "counter", "Total packets transmitted on interface")
    builder.register_metric("netlab_interface_rx_drops_total", "counter", "Total received packets dropped on interface")
    builder.register_metric("netlab_interface_tx_drops_total", "counter", "Total transmitted packets dropped on interface")
    builder.register_metric("netlab_queue_depth_packets", "gauge", "Current egress queue depth in packets")
    builder.register_metric("netlab_queue_depth_bytes", "gauge", "Current egress queue backlog in bytes")
    builder.register_metric("netlab_queue_limit_packets", "gauge", "Configured maximum queue limit in packets")
    builder.register_metric("netlab_queue_drops_total", "counter", "Total packets dropped due to queue congestion / buffer overflow")
    builder.register_metric("netlab_tcp_active_connections", "gauge", "Number of active L4 TCP telemetry flows")
    builder.register_metric("netlab_tcp_rtt_seconds", "gauge", "Current TCP Round Trip Time (RTT) in seconds")
    builder.register_metric("netlab_tcp_cwnd_packets", "gauge", "TCP congestion window size (snd_cwnd) in packets")
    builder.register_metric("netlab_tcp_bytes_acked_total", "counter", "Total cumulative bytes acknowledged by peer")
    builder.register_metric("netlab_tcp_retransmissions_total", "counter", "Total TCP segments retransmitted")
    builder.register_metric("netlab_bgp_session_up", "gauge", "BGP peering session operational status (1=Established, 0=other)")
    builder.register_metric("netlab_bgp_prefixes_received", "gauge", "Number of BGP prefixes received from peer")
    builder.register_metric("netlab_bgp_prefixes_advertised", "gauge", "Number of BGP prefixes advertised to peer")

    # 1. Device metrics
    driver_running = getattr(driver, "running", True) if driver is not None else True
    for dname, dev in devices.items():
        dtype = dev.get("type", "unknown")
        # Check if device is up
        dev_up = 1 if driver_running else 0
        builder.add_sample("netlab_device_up", {"device": dname, "type": dtype}, dev_up)
        builder.add_sample("netlab_device_info", {"device": dname, "type": dtype, "id": dev.get("id", 0)}, 1)

    # 2. Interface metrics
    # Build map of (device, port) -> (lid, link_up)
    link_map: Dict[Tuple[str, int], Tuple[str, bool, Dict[str, Any]]] = {}
    for lid, link in links.items():
        l_up = link.get("up") is not False
        src, src_port, dst, dst_port = parse_link_endpoints(link)
        params = link.get("params") or {}
        if src:
            link_map[(src, src_port)] = (lid, l_up, params)
        if dst:
            link_map[(dst, dst_port)] = (lid, l_up, params)

    # Get driver traffic counters if available
    driver_traffic = getattr(driver, "_traffic", {}) if driver else {}
    driver_port_counters = getattr(driver, "_port_counters", None) if driver else None

    for dname, dev in devices.items():
        cfg = dev.get("config") or {}
        ifaces = cfg.get("interfaces") or {}
        
        # If no explicit interfaces dict, scan device links
        if not ifaces:
            for (node, port), (lid, lup, params) in link_map.items():
                if node == dname:
                    ifaces[f"{dname}-eth{port}"] = {}

        for ifname, ifcfg in ifaces.items():
            # Determine port index from interface name, e.g., r1-eth2 -> 2
            m = re.search(r"-eth(\d+)$", ifname)
            port_num = int(m.group(1)) if m else 1
            link_entry = link_map.get((dname, port_num))
            
            if_up = 1
            lid = None
            params = {}
            if link_entry:
                lid, lup, params = link_entry
                if not lup or not driver_running:
                    if_up = 0
            elif not driver_running:
                if_up = 0

            # Traffic counters: prefer cumulative monotonic _port_counters when driver provides it
            rx_bytes = 0
            tx_bytes = 0
            rx_pkts = 0
            tx_pkts = 0
            rx_drops = 0
            tx_drops = 0

            if isinstance(driver_port_counters, dict):
                pc = driver_port_counters.get((dname, port_num))
                if isinstance(pc, dict):
                    rx_bytes = max(0, int(pc.get("rx_bytes", 0)))
                    tx_bytes = max(0, int(pc.get("tx_bytes", 0)))
                    rx_pkts = max(0, int(pc.get("rx_pkts", 0)))
                    tx_pkts = max(0, int(pc.get("tx_pkts", 0)))
                    tx_drops = max(0, int(pc.get("drops", pc.get("tx_drops", 0))))
                    rx_drops = max(0, int(pc.get("rx_drops", 0)))
            elif lid and lid in driver_traffic:
                traf = driver_traffic[lid]
                if isinstance(traf, (list, tuple)) and len(traf) >= 2:
                    # traf is [dir_ab_bytes, dir_ba_bytes]
                    link_obj = links.get(lid, {})
                    end_a, _, end_b, _ = parse_link_endpoints(link_obj)
                    if end_a == dname:
                        tx_bytes, rx_bytes = max(0, int(traf[0])), max(0, int(traf[1]))
                    else:
                        rx_bytes, tx_bytes = max(0, int(traf[0])), max(0, int(traf[1]))
                    rx_pkts = max(1, rx_bytes // 1500) if rx_bytes > 0 else 0
                    tx_pkts = max(1, tx_bytes // 1500) if tx_bytes > 0 else 0

            builder.add_sample("netlab_interface_up", {"device": dname, "interface": ifname}, if_up)
            builder.add_sample("netlab_interface_rx_bytes_total", {"device": dname, "interface": ifname}, rx_bytes)
            builder.add_sample("netlab_interface_tx_bytes_total", {"device": dname, "interface": ifname}, tx_bytes)
            builder.add_sample("netlab_interface_rx_packets_total", {"device": dname, "interface": ifname}, rx_pkts)
            builder.add_sample("netlab_interface_tx_packets_total", {"device": dname, "interface": ifname}, tx_pkts)
            builder.add_sample("netlab_interface_rx_drops_total", {"device": dname, "interface": ifname}, rx_drops)
            builder.add_sample("netlab_interface_tx_drops_total", {"device": dname, "interface": ifname}, tx_drops)

    # 3. Queue metrics
    if telemetry_manager is None:
        telemetry_manager = telemetry
    if telemetry_manager is None:
        telemetry_manager = getattr(driver, "telemetry_manager", None)
    if telemetry_manager is None:
        from lab.telemetry.manager import telemetry_manager as _global_tm
        telemetry_manager = _global_tm

    # Attempt to pull real queues from telemetry_manager
    live_queues: Dict[str, Any] = {}
    try:
        q_list = telemetry_manager.get_queues()
        for q in q_list:
            if isinstance(q, dict):
                node = q.get("node") or q.get("device") or ""
                iface = q.get("dev") or q.get("iface") or ""
            else:
                node = getattr(q, "node", None) or getattr(q, "device", "")
                iface = getattr(q, "dev", None) or getattr(q, "iface", "")
            if iface:
                if node:
                    live_queues[f"{node}:{iface}"] = q
                live_queues.setdefault(iface, q)
    except Exception:
        pass

    for lid, link in links.items():
        src, src_port, dst, dst_port = parse_link_endpoints(link)
        params = link.get("params") or {}
        qlimit = params.get("queue", 1000)
        qdisc = params.get("qdisc", "fifo")

        # Check live queue if any
        src_iface = f"{src}-eth{src_port}"
        live_q = live_queues.get(f"{src}:{src_iface}") or live_queues.get(src_iface)

        if isinstance(live_q, dict):
            depth_pkts = live_q.get("backlog_packets", 0)
            depth_bytes = live_q.get("backlog_bytes", 0)
            drops = live_q.get("dropped", live_q.get("drops", 0))
        elif live_q is not None:
            depth_pkts = getattr(live_q, "backlog_packets", 0)
            depth_bytes = getattr(live_q, "backlog_bytes", 0)
            drops = getattr(live_q, "dropped", getattr(live_q, "drops", 0))
        else:
            depth_pkts = 0
            depth_bytes = 0
            drops = 0

        builder.add_sample(
            "netlab_queue_limit_packets",
            {"link": lid, "src": src, "dst": dst, "qdisc": qdisc},
            qlimit,
        )
        builder.add_sample(
            "netlab_queue_depth_packets",
            {"link": lid, "src": src, "dst": dst, "qdisc": qdisc},
            depth_pkts,
        )
        builder.add_sample(
            "netlab_queue_depth_bytes",
            {"link": lid, "src": src, "dst": dst},
            depth_bytes,
        )
        builder.add_sample(
            "netlab_queue_drops_total",
            {"link": lid, "src": src, "dst": dst},
            drops,
        )

    # 4. TCP Transport metrics (RTT / CWND / Streams)
    active_streams = []
    try:
        active_streams = telemetry_manager.get_active_streams()
    except Exception:
        pass

    builder.add_sample("netlab_tcp_active_connections", {}, len(active_streams))

    for stream in active_streams:
        stream_id = stream.get("stream_id") or stream.get("stream_key") or ""
        src = stream.get("src_ip", "")
        dst = stream.get("dst_ip", "")
        latest = stream.get("latest_sample") or stream
        rtt_ms = float(latest.get("rtt_ms", 10.0))
        cwnd = int(latest.get("snd_cwnd", latest.get("cwnd", 10)))
        bytes_acked = int(latest.get("bytes_acked", 0))
        retrans = int(latest.get("retrans_total", latest.get("total_retrans", 0)))

        labels = {"stream": stream_id, "src": src, "dst": dst}
        builder.add_sample("netlab_tcp_rtt_seconds", labels, round(rtt_ms / 1000.0, 6))
        builder.add_sample("netlab_tcp_cwnd_packets", labels, cwnd)
        builder.add_sample("netlab_tcp_bytes_acked_total", {"stream": stream_id}, bytes_acked)
        builder.add_sample("netlab_tcp_retransmissions_total", {"stream": stream_id}, retrans)

    # 5. BGP Session metrics
    try:
        from lab.drivers.demo_driver import Net
        from lab.bgp import compute as bgp_compute

        net = Net(project=proj)
        _, bgp_sessions = bgp_compute(net)
        for router_name, sessions in bgp_sessions.items():
            for s in sessions:
                neighbor_ip = s.get("neighbor", "")
                remote_as = s.get("remote_as", 0)
                st_type = s.get("type", "ebgp")
                state_up = 1 if s.get("state") == "Established" else 0

                b_labels = {
                    "device": router_name,
                    "neighbor": neighbor_ip,
                    "remote_as": remote_as,
                    "type": st_type,
                }
                builder.add_sample("netlab_bgp_session_up", b_labels, state_up)

                # Prefixes
                recv_count = s.get("prefixes_received", 0 if state_up == 0 else 1)
                adv_count = s.get("prefixes_advertised", 0 if state_up == 0 else 1)
                builder.add_sample(
                    "netlab_bgp_prefixes_received",
                    {"device": router_name, "neighbor": neighbor_ip},
                    recv_count,
                )
                builder.add_sample(
                    "netlab_bgp_prefixes_advertised",
                    {"device": router_name, "neighbor": neighbor_ip},
                    adv_count,
                )
    except Exception:
        # Fallback to direct project parsing if Net or bgp_compute isn't available
        for dname, dev in devices.items():
            cfg = dev.get("config") or {}
            daemons = cfg.get("daemons") or []
            bgp_cfg = cfg.get("bgp") or {}
            if "bgpd" in daemons and bgp_cfg:
                local_as = bgp_cfg.get("asn", 0)
                for nb in bgp_cfg.get("neighbors") or []:
                    nip = nb.get("ip", "")
                    nas = nb.get("remote_as", 0)
                    st_type = "ebgp" if nas != local_as else "ibgp"
                    builder.add_sample(
                        "netlab_bgp_session_up",
                        {"device": dname, "neighbor": nip, "remote_as": nas, "type": st_type},
                        1 if driver_running else 0,
                    )
                    builder.add_sample(
                        "netlab_bgp_prefixes_received",
                        {"device": dname, "neighbor": nip},
                        len(bgp_cfg.get("networks", [])),
                    )
                    builder.add_sample(
                        "netlab_bgp_prefixes_advertised",
                        {"device": dname, "neighbor": nip},
                        len(bgp_cfg.get("networks", [])),
                    )

    return builder.to_text()
