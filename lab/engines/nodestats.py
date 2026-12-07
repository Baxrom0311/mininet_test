"""Qurilma darajasidagi statistika (OPNET "node statistics"): IP forwarding,
tashlanishlar, routing jadvali va konvergensiya — barcha dvigatellar uchun umumiy.

Natija formati (run natijasida):
    nodes: {dev: [{"t", "routes", "fwd_pps", "rx_pps", "tx_pps", "noroute", "discards"}, ...]}
    route_events: [{"t", "dev", "added": [..], "removed": [..]}]
    convergence: [{"t", "action", "link", "converged_s", "first_change_s", "activity", "per_router", ...}]
                 (see convergence() for all fields)

Marshrut kaliti — "prefix via|dev" satri (masalan "10.0.2.0/24 via 10.0.12.2",
"10.0.1.0/24 dev r1-eth1"); metric/protokol hisobga olinmaydi.
"""

import ipaddress
import socket
import struct

L3_NS = ("host", "server", "router", "laptop", "workstation", "ipphone", "smartphone")


def route_key(net, via, ifname):
    return f"{net} via {via}" if via else f"{net} dev {ifname}"


def read_proc_routes(pid):
    """/proc/<pid>/net/route -> {key} (IPv4, namespace ichidagi asosiy jadval)."""
    out = set()
    try:
        with open(f"/proc/{pid}/net/route") as f:
            lines = f.readlines()[1:]
    except OSError:
        return out
    for line in lines:
        v = line.split()
        if len(v) < 8:
            continue
        ifn, dst, gw, flags, mask = v[0], v[1], v[2], int(v[3], 16), v[7]
        if not flags & 1:          # RTF_UP
            continue
        h2ip = lambda h: socket.inet_ntoa(struct.pack("<I", int(h, 16)))  # noqa: E731
        try:
            net = ipaddress.ip_network(f"{h2ip(dst)}/{h2ip(mask)}", strict=False)
        except ValueError:
            continue
        via = h2ip(gw) if flags & 2 else None   # RTF_GATEWAY
        out.add(route_key(net, via, ifn))
    return out


def _proc_table(path, prefix):
    try:
        with open(path) as f:
            lines = [ln.split() for ln in f if ln.startswith(prefix)]
    except OSError:
        return {}
    if len(lines) < 2:
        return {}
    return {k: int(v) for k, v in zip(lines[0][1:], lines[1][1:]) if v.lstrip("-").isdigit()}


def read_proc_snmp(pid):
    """/proc/<pid>/net/snmp "Ip:" + netstat "IpExt:" -> dict (ForwDatagrams,
    InReceives, OutRequests, InDiscards, OutNoRoutes, InNoRoutes, ...)."""
    out = _proc_table(f"/proc/{pid}/net/snmp", "Ip:")
    if out:
        out.update(_proc_table(f"/proc/{pid}/net/netstat", "IpExt:"))
    return out


class RouteTracker:
    """Har namunada qurilma marshrutlar to'plamini solishtiradi -> route_events."""

    def __init__(self):
        self.prev = {}
        self.events = []

    def update(self, t, dev, routes):
        old = self.prev.get(dev)
        self.prev[dev] = routes
        if old is None or old == routes:
            return
        self.events.append({"t": round(float(t), 3), "dev": dev,
                            "added": sorted(routes - old), "removed": sorted(old - routes)})


DEFAULT_QUIET_S = 1.0   # one sampling step: emulation polls routes once per second


def quiet_from_scenario(sc):
    """Scenario field `convergence_quiet_s` (seconds, > 0) or the default (1 sampling step)."""
    try:
        v = float((sc or {}).get("convergence_quiet_s", DEFAULT_QUIET_S))
    except (TypeError, ValueError):
        return DEFAULT_QUIET_S
    return v if v > 0 else DEFAULT_QUIET_S


def _burst(times, quiet_s):
    """Sorted change times -> (end of the first burst, number of changes after it).
    A burst continues while the gap to the next change is <= quiet_s."""
    end = times[0]
    n = 1
    while n < len(times) and times[n] - end <= quiet_s + 1e-9:
        end = times[n]
        n += 1
    return end, len(times) - n


def convergence(events, route_events, duration, quiet_s=DEFAULT_QUIET_S, source=None):
    """Per topology event (OPNET "Convergence Duration" / "Convergence Activity" idea).

    Window = [event time, next topology event or run end). End rule: converged_s is the
    time of the LAST route change in the window minus the trigger time, and the network is
    only declared `settled` when it then stayed quiet for >= quiet_s until the window end
    (otherwise the number is a lower bound). The quiet period is a parameter; OPNET's exact
    rule is UNVERIFIED. Fields: trigger_t, first_change_s (detection + first reaction),
    converged_s (None if no route changed), last_change (absolute time), settled,
    quiet_s, first_burst_s (end of the first burst of changes closer than quiet_s; shorter
    than converged_s when timers such as RIP/STP produce a second wave), late_changes
    (route events after the first burst), activity (route events in the window = number
    of per-router table changes), route_changes (prefixes added+removed), per_router
    {dev: {first_change_s, converged_s, activity}}, devices, source (when given)."""
    quiet_s = float(quiet_s)
    topo = sorted((e for e in events if e.get("action") in ("link_down", "link_up", "link_params", "move")),
                  key=lambda e: float(e.get("t", 0)))
    out = []
    for i, e in enumerate(topo):
        t0 = float(e.get("t", 0))
        t1 = float(topo[i + 1]["t"]) if i + 1 < len(topo) else float(duration) + 1e9
        t_end = min(t1, float(duration))
        win = sorted((r for r in route_events if t0 - 1e-6 <= r["t"] < t1), key=lambda r: r["t"])
        times = [r["t"] for r in win]
        rec = {"t": t0, "trigger_t": t0, "action": e.get("action"), "link": e.get("link") or e.get("device"),
               "converged_s": None, "first_change_s": None, "last_change": None, "settled": None,
               "first_burst_s": None, "late_changes": 0, "activity": len(win),
               "route_changes": sum(len(r.get("added") or []) + len(r.get("removed") or []) for r in win),
               "per_router": {}, "devices": sorted({r["dev"] for r in win}), "quiet_s": quiet_s}
        if times:
            burst_end, late = _burst(times, quiet_s)
            rec.update(converged_s=round(times[-1] - t0, 3), first_change_s=round(times[0] - t0, 3),
                       last_change=times[-1], settled=t_end - times[-1] >= quiet_s - 1e-9,
                       first_burst_s=round(burst_end - t0, 3), late_changes=late)
            for dev in rec["devices"]:
                dt = [r["t"] for r in win if r["dev"] == dev]
                rec["per_router"][dev] = {"first_change_s": round(dt[0] - t0, 3),
                                          "converged_s": round(dt[-1] - t0, 3), "activity": len(dt)}
        if source:
            rec["source"] = source
        out.append(rec)
    return out


class SnmpSampler:
    """Soniyalik IP hisoblagichlari farqi -> node nuqtasi."""

    def __init__(self):
        self.prev = {}

    def point(self, t, dev, snmp, routes, dt=1.0):
        p0 = self.prev.get(dev)
        self.prev[dev] = snmp
        pt = {"t": float(t), "routes": len(routes)}
        if not p0 or not snmp:
            pt.update(fwd_pps=0, rx_pps=0, tx_pps=0, noroute=0, discards=0)
            return pt
        d = lambda k: max(snmp.get(k, 0) - p0.get(k, 0), 0)  # noqa: E731
        dt = max(dt, 1e-9)
        pt.update(fwd_pps=round(d("ForwDatagrams") / dt, 1), rx_pps=round(d("InReceives") / dt, 1),
                  tx_pps=round((d("OutRequests") + d("ForwDatagrams")) / dt, 1),
                  noroute=d("OutNoRoutes") + d("InNoRoutes"), discards=d("InDiscards") + d("OutDiscards"))
        return pt
