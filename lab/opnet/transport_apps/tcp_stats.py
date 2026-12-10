"""OPNET ``TCP.*`` / ``TCP Connection.*`` statistics from the REAL Linux stack.

Per-connection values come from ``ss -tinO`` (struct tcp_info, kernel-measured);
node-level values come from ``/proc/net/snmp`` (Tcp: line).  Nothing is simulated.

Each OPNET statistic is tagged with how it was obtained:
  ``measured``  - read straight from the kernel counter
  ``derived``   - arithmetic on measured counters (formula in ``note``)
  ``n/a``       - OPNET statistic with no Linux equivalent (listed in ``UNSUPPORTED``)
"""
from __future__ import annotations

import re
from typing import Any, Dict, Iterable, List, Optional, Tuple

STATES = {"ESTAB": "ESTAB", "ESTABLISHED": "ESTAB", "SYN-SENT": "SYN_SENT", "SYN-RECV": "SYN_RCVD",
          "FIN-WAIT-1": "FINWAIT1", "FIN-WAIT-2": "FINWAIT2", "TIME-WAIT": "TIME_WAIT", "CLOSE-WAIT": "CLOSE_WAIT",
          "LAST-ACK": "LAST_ACK", "CLOSING": "CLOSING", "LISTEN": "LISTEN", "UNCONN": "CLOSED", "CLOSE": "CLOSED"}

# OPNET statistic -> (unit, source, note)
CONNECTION_STATS: Dict[str, Tuple[str, str, str]] = {
    "TCP Connection.Congestion Window Size (bytes)": ("bytes", "measured", "tcp_info snd_cwnd * snd_mss"),
    "TCP Connection.Slow Start Threshold (bytes)": ("bytes", "measured", "ssthresh * mss (unset = 0x7fffffff -> None)"),
    "TCP Connection.Flight Size (bytes)": ("bytes", "derived", "unacked segments * mss"),
    "TCP Connection.Segment Round Trip Time (sec)": ("sec", "measured", "kernel smoothed RTT (srtt)"),
    "TCP Connection.Segment Round Trip Time Deviation": ("sec", "measured", "kernel rttvar"),
    "TCP Connection.Retransmission Timeout (seconds)": ("sec", "measured", "current RTO"),
    "TCP Connection.Remote Receive Window Size (bytes)": ("bytes", "measured", "snd_wnd advertised by peer"),
    "TCP Connection.Selectively ACKed Data (bytes)": ("bytes", "derived", "sacked segments * mss"),
    "TCP Connection.Retransmission Count": ("segments", "measured", "total retransmitted segments (retrans:x/TOTAL)"),
    "TCP Connection.Send Delay (RCV-WND) (sec)": ("sec", "measured", "cumulative rwnd_limited time"),
    "TCP Connection.Send Delay (CWND) (sec)": ("sec", "derived",
                                              "busy - rwnd_limited - sndbuf_limited: cumulative time the sender had data "
                                              "but was held back by cwnd/pacing (upper bound)"),
    "TCP Connection.Traffic Received (bytes)": ("bytes", "measured", "bytes_received (cumulative)"),
    "TCP Connection.Traffic Sent (bytes)": ("bytes", "measured", "bytes_sent (cumulative)"),
    "TCP Connection.Delivery Rate (bits/sec)": ("bits/sec", "measured", "kernel delivery_rate (no OPNET equivalent)"),
}
NODE_STATS: Dict[str, Tuple[str, str, str]] = {
    "TCP.Active Connection Count": ("connections", "measured", "/proc/net/snmp Tcp: CurrEstab"),
    "TCP.Retransmission Count": ("segments", "measured", "/proc/net/snmp Tcp: RetransSegs (delta)"),
    "TCP.Traffic Received (segments/sec)": ("segments/sec", "measured", "InSegs delta / dt"),
    "TCP.Traffic Sent (segments/sec)": ("segments/sec", "measured", "OutSegs delta / dt"),
    "TCP.Connection Aborts": ("connections", "derived", "EstabResets + AttemptFails (delta)"),
    "TCP.Connection Aborts (RST Sent)": ("segments", "measured", "OutRsts delta"),
}
UNSUPPORTED = {
    "TCP.Blocked Connection Count": "no per-node counter in /proc/net/snmp (ListenOverflows is in /proc/net/netstat; not wired)",
    "TCP.Delay (sec)": "needs application-layer timestamps at both ends (one-way); use app response time instead",
    "TCP.Segment Delay (sec)": "one-way segment delay is not exposed by Linux; TCP Connection.Segment Round Trip Time is",
    "TCP Connection.Send Delay (Nagle's) (sec)": "Linux does not export Nagle hold time",
    "TCP Connection.Received/Sent Segment Sequence Number": "available only in packet captures (pcap exporter), not ss",
    "TCP Connection.Received/Sent Segment Ack Number": "available only in packet captures (pcap exporter), not ss",
}

_STATE_FIRST = re.compile(r"^(?:tcp\s+)?([A-Za-z-]+)\s+(\d+)\s+(\d+)\s+(\S+)\s+(\S+)\s*(.*)$")


def _f(rx: str, blob: str, cast=float):
    m = re.search(rx, blob)
    return cast(m.group(1)) if m else None


def _split_addr(a: str) -> Tuple[str, int]:
    a = a.strip()
    if a.startswith("[") and "]:" in a:
        ip, port = a[1:].split("]:", 1)
    elif ":" in a:
        ip, port = a.rsplit(":", 1)
    else:
        return a, 0
    ip = ip.split("%", 1)[0]
    return ip, int(port) if port.isdigit() else 0


def parse_ss(text: str) -> List[Dict[str, Any]]:
    """Parse ``ss -tin`` (one-line -O or two-line) into raw per-connection dicts (kernel units)."""
    rows: List[str] = []
    for line in (text or "").splitlines():
        if not line.strip():
            continue
        if line[0] in " \t" and rows:
            rows[-1] += " " + line.strip()
        else:
            rows.append(line.strip())
    out = []
    for row in rows:
        m = _STATE_FIRST.match(row)
        if not m or m.group(1).upper() in ("STATE", "NETID"):
            continue
        st = STATES.get(m.group(1).upper())
        if st is None:
            continue
        sip, sport = _split_addr(m.group(4))
        dip, dport = _split_addr(m.group(5))
        b = m.group(6)
        rtt = re.search(r"\brtt:([\d.]+)/([\d.]+)", b)
        retr = re.search(r"\bretrans:(\d+)/(\d+)", b)
        ss_th = _f(r"\bssthresh:(\d+)", b, int)
        cc = re.search(r"\b(cubic|reno|bbr\d?|vegas|westwood|htcp|highspeed|dctcp|bic|cdg|illinois|yeah|scalable|veno|hybla|nv|lp)\b", b)
        algo = cc.group(1) if cc else None
        rec = {
            "state": st, "src_ip": sip, "src_port": sport, "dst_ip": dip, "dst_port": dport,
            "algo": algo, "mss": _f(r"\bmss:(\d+)", b, int), "cwnd": _f(r"\bcwnd:(\d+)", b, int),
            "ssthresh": ss_th if ss_th is not None and ss_th < 0x7fffffff else None,
            "rto_ms": _f(r"\brto:([\d.]+)", b), "rtt_ms": float(rtt.group(1)) if rtt else None,
            "rttvar_ms": float(rtt.group(2)) if rtt else None, "unacked": _f(r"\bunacked:(\d+)", b, int) or 0,
            "sacked": _f(r"\bsacked:(\d+)", b, int) or 0, "retrans_cur": int(retr.group(1)) if retr else 0,
            "retrans_total": int(retr.group(2)) if retr else (_f(r"\bbytes_retrans:(\d+)", b, int) or 0),
            "snd_wnd": _f(r"\bsnd_wnd:(\d+)", b, int),
            "bytes_sent": _f(r"\bbytes_sent:(\d+)", b, int), "bytes_acked": _f(r"\bbytes_acked:(\d+)", b, int),
            "bytes_received": _f(r"\bbytes_received:(\d+)", b, int),
            "busy_ms": _f(r"\bbusy:(\d+)ms", b), "rwnd_limited_ms": _f(r"\brwnd_limited:(\d+)ms", b) or 0.0,
            "sndbuf_limited_ms": _f(r"\bsndbuf_limited:(\d+)ms", b) or 0.0,
        }
        dr = re.search(r"\bdelivery_rate\s+([\d.]+)([KMG]?)bps", b)
        if dr:
            rec["delivery_rate_bps"] = float(dr.group(1)) * {"": 1, "K": 1e3, "M": 1e6, "G": 1e9}[dr.group(2)]
        out.append(rec)
    return out


def to_opnet(rec: Dict[str, Any]) -> Dict[str, Optional[float]]:
    """One parsed ss record -> {OPNET 'TCP Connection.*' statistic: value}."""
    mss = rec.get("mss") or 0
    s: Dict[str, Optional[float]] = {}
    s["TCP Connection.Congestion Window Size (bytes)"] = rec["cwnd"] * mss if rec.get("cwnd") and mss else None
    s["TCP Connection.Slow Start Threshold (bytes)"] = rec["ssthresh"] * mss if rec.get("ssthresh") and mss else None
    s["TCP Connection.Flight Size (bytes)"] = rec["unacked"] * mss if mss else None
    s["TCP Connection.Segment Round Trip Time (sec)"] = rec["rtt_ms"] / 1e3 if rec.get("rtt_ms") is not None else None
    s["TCP Connection.Segment Round Trip Time Deviation"] = rec["rttvar_ms"] / 1e3 if rec.get("rttvar_ms") is not None else None
    s["TCP Connection.Retransmission Timeout (seconds)"] = rec["rto_ms"] / 1e3 if rec.get("rto_ms") is not None else None
    s["TCP Connection.Remote Receive Window Size (bytes)"] = rec.get("snd_wnd")
    s["TCP Connection.Selectively ACKed Data (bytes)"] = rec["sacked"] * mss if mss else None
    s["TCP Connection.Retransmission Count"] = rec.get("retrans_total")
    s["TCP Connection.Send Delay (RCV-WND) (sec)"] = rec["rwnd_limited_ms"] / 1e3
    if rec.get("busy_ms") is not None:
        s["TCP Connection.Send Delay (CWND) (sec)"] = max(rec["busy_ms"] - rec["rwnd_limited_ms"] - rec["sndbuf_limited_ms"], 0.0) / 1e3
    else:
        s["TCP Connection.Send Delay (CWND) (sec)"] = None
    s["TCP Connection.Traffic Received (bytes)"] = rec.get("bytes_received")
    s["TCP Connection.Traffic Sent (bytes)"] = rec.get("bytes_sent")
    s["TCP Connection.Delivery Rate (bits/sec)"] = rec.get("delivery_rate_bps")
    return s


def parse_proc_snmp_tcp(text: str) -> Dict[str, int]:
    """Tcp counters from /proc/net/snmp (header line + value line)."""
    hdr = None
    for line in (text or "").splitlines():
        if not line.startswith("Tcp:"):
            continue
        parts = line.split()[1:]
        if hdr is None:
            hdr = parts
        else:
            try:
                return {k: int(v) for k, v in zip(hdr, parts)}
            except ValueError:
                return {}
    return {}


def node_stats(prev: Optional[Dict[str, int]], cur: Dict[str, int], dt: float) -> Dict[str, Optional[float]]:
    """OPNET node-level TCP statistics between two /proc/net/snmp snapshots (prev=None -> first sample)."""
    d = lambda k: (cur.get(k, 0) - prev.get(k, 0)) if prev else None  # noqa: E731
    rate = lambda k: (d(k) / dt if prev and dt > 0 else None)  # noqa: E731
    aborts = None if not prev else d("EstabResets") + d("AttemptFails")
    return {"TCP.Active Connection Count": cur.get("CurrEstab"), "TCP.Retransmission Count": d("RetransSegs"),
            "TCP.Traffic Received (segments/sec)": rate("InSegs"), "TCP.Traffic Sent (segments/sec)": rate("OutSegs"),
            "TCP.Connection Aborts": aborts, "TCP.Connection Aborts (RST Sent)": d("OutRsts")}


class ConnectionSeries:
    """Accumulates per-second ss samples -> per-connection OPNET statistic series + summary."""

    def __init__(self) -> None:
        self.conns: Dict[str, Dict[str, Any]] = {}

    @staticmethod
    def key(r: Dict[str, Any]) -> str:
        return f"{r['src_ip']}:{r['src_port']}->{r['dst_ip']}:{r['dst_port']}"

    def add(self, t: float, node: str, records: Iterable[Dict[str, Any]], only_ports: Optional[Iterable[int]] = None) -> None:
        ports = set(only_ports) if only_ports else None
        for r in records:
            if r["state"] == "LISTEN":
                continue
            if ports is not None and r["dst_port"] not in ports and r["src_port"] not in ports:
                continue
            c = self.conns.setdefault(f"{node}|{self.key(r)}", {"node": node, "conn": self.key(r), "state": r["state"],
                                                               "algo": r.get("algo"), "series": []})
            c["state"] = r["state"]
            c["algo"] = r.get("algo") or c["algo"]
            c["series"].append({"t": t, **to_opnet(r)})

    def summary(self) -> List[Dict[str, Any]]:
        out = []
        for c in self.conns.values():
            stats = {}
            for name in CONNECTION_STATS:
                vals = [p[name] for p in c["series"] if p.get(name) is not None]
                if vals:
                    stats[name] = {"min": min(vals), "avg": round(sum(vals) / len(vals), 6), "max": max(vals), "last": vals[-1],
                                   "samples": len(vals), "source": CONNECTION_STATS[name][1]}
            out.append({"node": c["node"], "conn": c["conn"], "state": c["state"], "congestion_control": c["algo"],
                        "statistics": stats, "series": c["series"], "source": "kernel (ss -tin)"})
        return out


def catalog() -> Dict[str, Any]:
    f = lambda d: {k: {"unit": u, "source": s, "note": n} for k, (u, s, n) in d.items()}  # noqa: E731
    return {"connection": f(CONNECTION_STATS), "node": f(NODE_STATS), "unsupported": UNSUPPORTED}
