"""Built-in statistics: what NetLab already exports (Prometheus names and run-result series)."""

from lab.opnet.stats import register

# --- run results (flows / links / nodes / convergence) -------------------------------------------
for _f, _n, _u, _d in (("thr_bps", "Throughput", "bit/s", "Delivered application throughput"),
                       ("delay_ms", "End-to-End Delay", "ms", "Delay"),
                       ("jitter_ms", "Jitter", "ms", "Delay variation"),
                       ("loss_pct", "Packet Loss", "%", "Loss ratio"),
                       ("rtt_ms", "Round Trip Time", "ms", "Round-trip time"),
                       ("mos", "Voice MOS", "score", "E-model MOS estimate (analytic)")):
    register("Flow", _n, _u, "flow", result_key=f"flows.{_f}", description=_d,
             source="analytic" if _f == "mos" else "measured")
for _f, _n, _u in (("ab_bps", "Throughput A to B", "bit/s"), ("ba_bps", "Throughput B to A", "bit/s"),
                   ("util", "Utilization", "ratio"), ("queue_ab", "Queue Depth A to B", "packets"),
                   ("queue_ba", "Queue Depth B to A", "packets"), ("drops_ab", "Queue Drops A to B", "packets"),
                   ("drops_ba", "Queue Drops B to A", "packets")):
    register("Link", _n, _u, "link", result_key=f"links.{_f}")
for _f, _n, _u in (("routes", "Routing Table Size", "routes"), ("fwd_pps", "Traffic Forwarded", "packets/s"),
                   ("rx_pps", "Traffic Received", "packets/s"), ("tx_pps", "Traffic Sent", "packets/s"),
                   ("noroute", "No Route Drops", "packets"), ("discards", "Discards", "packets")):
    register("IP", _n, _u, "node", result_key=f"nodes.{_f}")
register("Routing", "Convergence Duration", "s", "network", result_key="convergence.converged_s",
         description="End of the first route-change burst minus trigger time (quiet-period end rule)")
register("Routing", "Convergence First Change", "s", "network", result_key="convergence.first_change_s",
         description="Trigger to first route change (detection + first reaction)")
register("Routing", "Convergence Activity", "route events", "network", result_key="convergence.activity",
         description="Number of per-router route-table changes in the event window")

# --- Prometheus exporter (names unchanged; dashboards depend on them) ----------------------------
for _p, _g, _n, _u, _s in (
        ("netlab_device_up", "Device", "Up", "boolean", "node"),
        ("netlab_device_info", "Device", "Info", "boolean", "node"),
        ("netlab_interface_up", "Interface", "Up", "boolean", "interface"),
        ("netlab_interface_rx_bytes_total", "Interface", "Bytes Received", "bytes", "interface"),
        ("netlab_interface_tx_bytes_total", "Interface", "Bytes Sent", "bytes", "interface"),
        ("netlab_interface_rx_packets_total", "Interface", "Packets Received", "packets", "interface"),
        ("netlab_interface_tx_packets_total", "Interface", "Packets Sent", "packets", "interface"),
        ("netlab_interface_rx_drops_total", "Interface", "Receive Drops", "packets", "interface"),
        ("netlab_interface_tx_drops_total", "Interface", "Transmit Drops", "packets", "interface"),
        ("netlab_queue_depth_packets", "Queue", "Depth", "packets", "interface"),
        ("netlab_queue_depth_bytes", "Queue", "Backlog", "bytes", "interface"),
        ("netlab_queue_limit_packets", "Queue", "Limit", "packets", "interface"),
        ("netlab_queue_drops_total", "Queue", "Drops", "packets", "interface"),
        ("netlab_tcp_active_connections", "TCP", "Active Connections", "connections", "global"),
        ("netlab_tcp_rtt_seconds", "TCP", "Smoothed RTT", "s", "flow"),
        ("netlab_tcp_cwnd_packets", "TCP", "Congestion Window", "packets", "flow"),
        ("netlab_tcp_bytes_acked_total", "TCP", "Bytes Acked", "bytes", "flow"),
        ("netlab_tcp_retransmissions_total", "TCP", "Retransmission Count", "segments", "flow"),
        ("netlab_bgp_session_up", "BGP", "Session Up", "boolean", "node"),
        ("netlab_bgp_prefixes_received", "BGP", "Prefixes Received", "prefixes", "node"),
        ("netlab_bgp_prefixes_advertised", "BGP", "Prefixes Advertised", "prefixes", "node")):
    register(_g, _n, _u, _s, prom_name=_p)
