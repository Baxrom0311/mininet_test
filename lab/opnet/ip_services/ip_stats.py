"""OPNET-named IP statistics derived from REAL kernel/ping data (no fabrication).

  IP.Traffic Dropped   <- /proc/net/snmp Ip: InDiscards+OutDiscards+InHdrErrors+InAddrErrors+InNoRoutes+OutNoRoutes
  IP.Number of Hops    <- TTL of ping replies: hops = initial_ttl - ttl_recv + 1 (measured; initial TTL inferred as
                          the smallest of 64/128/255 >= ttl_recv, the usual OS defaults)
  IP.End-to-end Delay  <- ping RTT/2 (ESTIMATE: assumes a symmetric path; labelled)
"""
import re

OPNET_NAMES = ("IP.Traffic Dropped", "IP.End-to-end Delay", "IP.Number of Hops")
_DROP_FIELDS = ("InDiscards", "OutDiscards", "InHdrErrors", "InAddrErrors", "InNoRoutes", "OutNoRoutes")


def parse_snmp_ip(text):
    """/proc/net/snmp -> dict of the 'Ip:' counters (header line + value line)."""
    lines = [l.split() for l in (text or "").splitlines() if l.startswith("Ip:")]
    if len(lines) < 2:
        return {}
    out = {}
    for k, v in zip(lines[0][1:], lines[1][1:]):
        try:
            out[k] = int(v)
        except ValueError:
            pass
    return out


def traffic_dropped(before, after=None):
    """IP.Traffic Dropped (datagrams; delta when `after` is given)."""
    def f(k):
        return int(before.get(k, 0)) if after is None else int(after.get(k, 0)) - int(before.get(k, 0))
    detail = {k: f(k) for k in _DROP_FIELDS}
    return {"name": "IP.Traffic Dropped", "unit": "datagrams", "value": sum(detail.values()), "detail": detail,
            "source": "measured", "origin": "/proc/net/snmp"}


def initial_ttl(ttl_recv):
    for t in (64, 128, 255):
        if ttl_recv <= t:
            return t
    return 255


_PING_RE = re.compile(r"ttl=(\d+).*?time[=<]([\d.]+)\s*ms", re.I)


def parse_ping_replies(text):
    return [(int(m.group(1)), float(m.group(2))) for m in _PING_RE.finditer(text or "")]


def ping_ip_stats(text):
    """Ping output -> OPNET IP.Number of Hops / IP.End-to-end Delay (None values when no replies)."""
    rep = parse_ping_replies(text)
    if not rep:
        return {"source": "measured", "samples": 0, "IP.Number of Hops": None, "IP.End-to-end Delay": None}
    hops = sorted(initial_ttl(t) - t + 1 for t, _ in rep)
    rtts = [r for _, r in rep]
    avg = sum(rtts) / len(rtts)
    return {
        "source": "measured", "samples": len(rep),
        "IP.Number of Hops": {"value": hops[len(hops) // 2], "unit": "hops",
                              "initial_ttl_inferred": initial_ttl(rep[0][0])},
        "IP.End-to-end Delay": {"value": avg / 2000.0, "unit": "s", "rtt_ms_avg": avg,
                                "estimate": "measured RTT/2 (assumes symmetric path)"},
    }
