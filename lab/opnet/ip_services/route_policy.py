"""Static/default routes, administrative distance, route redistribution and policy routing.

Pure functions. Two kinds of output, always labelled:
  * `commands`  -> real config for FRR (vtysh) / iproute2 (`ip route`, `ip rule`) applied on the live network
  * `analytic`  -> RIB-selection preview computed with OPNET/Cisco rules (AD, longest prefix, metric)
Administrative distances come from lab.routing_lpm.PROTOCOL_AD (single source of truth).
"""
import ipaddress
import re

from lab.routing_lpm import PROTOCOL_AD

_NAME_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_-]{0,30}$")
_IF_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,14}$")
REDIST_SOURCES = ("connected", "static", "kernel", "ospf", "rip", "isis", "bgp")
REDIST_TARGETS = ("ospf", "rip", "isis", "bgp")
OSPF_METRIC_TYPES = (1, 2)


def _net(s):
    try:
        return ipaddress.ip_network(str(s), strict=False)
    except ValueError:
        raise ValueError(f"invalid prefix {s!r}")


def _ip(s):
    try:
        return ipaddress.ip_address(str(s))
    except ValueError:
        raise ValueError(f"invalid address {s!r}")


# ───────────────────────── static / default routes ─────────────────────────
def static_route_argv(route):
    """route: {dst|'default', via?, dev?, metric?, table?} -> `ip route replace ...` argv (v4/v6 auto)."""
    dst = route.get("dst") or "default"
    dst = "default" if str(dst).lower() in ("default", "0.0.0.0/0", "::/0") else str(_net(dst))
    a = ["ip"]
    via = route.get("via")
    if via:
        v = _ip(via)
        if v.version == 6:
            a.append("-6")
    elif dst != "default" and _net(dst).version == 6:
        a.append("-6")
    a += ["route", "replace", dst]
    if via:
        a += ["via", str(_ip(via))]
    if route.get("dev"):
        if not _IF_RE.match(str(route["dev"])):
            raise ValueError(f"invalid dev {route['dev']!r}")
        a += ["dev", route["dev"]]
    if not via and not route.get("dev"):
        raise ValueError("static route needs via and/or dev")
    if route.get("metric") is not None:
        m = int(route["metric"])
        if not 0 <= m <= 4294967295:
            raise ValueError("metric out of range")
        a += ["metric", str(m)]
    if route.get("table") is not None:
        t = int(route["table"])
        if not 1 <= t <= 4294967295:
            raise ValueError("table out of range")
        a += ["table", str(t)]
    return a


def frr_static_commands(route):
    """Static route with a custom administrative distance (floating static) via FRR zebra."""
    dst = route.get("dst") or "0.0.0.0/0"
    n = _net("0.0.0.0/0" if str(dst).lower() == "default" else dst)
    kw = "ipv6" if n.version == 6 else "ip"
    nh = str(_ip(route["via"])) if route.get("via") else str(route.get("dev") or "")
    if not nh or (not route.get("via") and not _IF_RE.match(nh)):
        raise ValueError("static route needs via or dev")
    line = f"{kw} route {n} {nh}"
    if route.get("distance") is not None:
        d = int(route["distance"])
        if not 1 <= d <= 255:
            raise ValueError("distance 1..255")
        line += f" {d}"
    return [line]


# ───────────────────────── administrative distance ─────────────────────────
def admin_distance(proto, overrides=None):
    p = str(proto).lower()
    if overrides and p in overrides:
        d = int(overrides[p])
        if not 0 <= d <= 255:
            raise ValueError("distance 0..255")
        return d
    return PROTOCOL_AD.get(p, PROTOCOL_AD["unknown"])


def select_rib(candidates, overrides=None):
    """candidates: [{prefix, proto, metric, nexthop?}] -> best route per prefix.
    Rule (Cisco/FRR): per prefix lowest AD wins, tie -> lowest metric. Longest-prefix is applied at lookup.
    Returns {'source':'analytic', 'rib':[...], 'rejected':[...]}"""
    by = {}
    for c in candidates or []:
        n = _net(c["prefix"])
        ad = admin_distance(c["proto"], overrides)
        by.setdefault(n, []).append({**c, "prefix": str(n), "ad": ad, "metric": int(c.get("metric", 0))})
    rib, rej = [], []
    for n in sorted(by, key=lambda x: (x.version, int(x.network_address), x.prefixlen)):
        ranked = sorted(by[n], key=lambda r: (r["ad"], r["metric"]))
        rib.append(ranked[0])
        rej += [{**r, "reason": f"AD {r['ad']}/metric {r['metric']} worse than {ranked[0]['proto']}"}
                for r in ranked[1:]]
    return {"source": "analytic", "model": "AD then metric per prefix (Cisco/FRR rule)", "rib": rib, "rejected": rej}


def lookup(rib, dst):
    """Longest-prefix match over a RIB list (see select_rib)."""
    a = _ip(dst)
    best = None
    for r in rib:
        n = _net(r["prefix"])
        if a.version == n.version and a in n and (best is None or n.prefixlen > _net(best["prefix"]).prefixlen):
            best = r
    return best


# ───────────────────────── redistribution ─────────────────────────
def redistribute_commands(target, rules):
    """rules: [{from, metric?, metric_type?, route_map?}] -> FRR config lines inside the target router block.
    Validated: protocols from fixed sets, names by regex (no shell/CLI injection)."""
    target = str(target).lower()
    if target not in REDIST_TARGETS:
        raise ValueError(f"redistribution target must be one of {REDIST_TARGETS}")
    out = []
    for r in rules or []:
        src = str(r.get("from", "")).lower()
        if src not in REDIST_SOURCES:
            raise ValueError(f"redistribute source must be one of {REDIST_SOURCES}")
        if src == target:
            raise ValueError("cannot redistribute a protocol into itself")
        line = f"redistribute {src}"
        if r.get("metric") is not None:
            m = int(r["metric"])
            if not 0 <= m <= 16777214:
                raise ValueError("metric out of range")
            line += f" metric {m}"
        if r.get("metric_type") is not None:
            if target != "ospf" or int(r["metric_type"]) not in OSPF_METRIC_TYPES:
                raise ValueError("metric_type 1|2 is valid for ospf only")
            line += f" metric-type {int(r['metric_type'])}"
        if r.get("route_map"):
            if not _NAME_RE.match(str(r["route_map"])):
                raise ValueError("invalid route-map name")
            line += f" route-map {r['route_map']}"
        out.append(line)
    return out


def redistribute_preview(ribs_by_proto, rules, target, default_seed=None):
    """Analytic: which prefixes of source protocols enter `target` and with what metric.
    OPNET/Cisco semantics: seed metric = rule metric, else protocol default (ospf 20 type-2, rip 1=unreachable->must set,
    bgp = IGP metric). connected/static need no seed for ospf (default 20).
    ribs_by_proto: {proto: [{prefix, metric}]} -> {'source':'analytic','imported':[...]}"""
    defaults = {"ospf": 20, "bgp": 0, "isis": 0, "rip": 1}
    seed_def = defaults[target] if default_seed is None else int(default_seed)
    imported = []
    for r in rules or []:
        src = str(r["from"]).lower()
        for e in ribs_by_proto.get(src, []):
            m = r.get("metric")
            imported.append({"prefix": str(_net(e["prefix"])), "from": src, "to": target,
                             "metric": int(m) if m is not None else seed_def,
                             "seed": "rule" if m is not None else "protocol-default",
                             **({"ospf_type": int(r.get("metric_type") or 2)} if target == "ospf" else {})})
    return {"source": "analytic", "imported": imported}


# ───────────────────────── policy routing ─────────────────────────
def policy_routing_argv(policies):
    """policies: [{priority, table, from?, to?, iif?, fwmark?, tos?, via?, dev?}] ->
    argv list: `ip route replace default ... table T` (when via/dev) + `ip rule add ...`."""
    cmds = []
    seen = set()
    for p in policies or []:
        pr, tb = int(p["priority"]), int(p["table"])
        if not 1 <= pr <= 32765 or not 1 <= tb <= 4294967295 or tb in (253, 254, 255):
            raise ValueError("priority 1..32765, table must not be local/main/default")
        if pr in seen:
            raise ValueError(f"duplicate rule priority {pr}")
        seen.add(pr)
        if p.get("via") or p.get("dev"):
            cmds.append(static_route_argv({"dst": "default", "via": p.get("via"), "dev": p.get("dev"), "table": tb}))
        rule = ["ip", "rule", "add"]
        sel = False
        for k, flag in (("from", "from"), ("to", "to")):
            if p.get(k):
                rule += [flag, str(_net(p[k]))]
                sel = True
        if p.get("iif"):
            if not _IF_RE.match(str(p["iif"])):
                raise ValueError("invalid iif")
            rule += ["iif", p["iif"]]
            sel = True
        if p.get("fwmark") is not None:
            rule += ["fwmark", str(int(p["fwmark"]))]
            sel = True
        if p.get("tos") is not None:
            t = int(p["tos"])
            if not 0 <= t <= 255:
                raise ValueError("tos 0..255")
            rule += ["tos", str(t)]
            sel = True
        if not sel:
            raise ValueError("policy rule needs a selector (from/to/iif/fwmark/tos)")
        rule += ["priority", str(pr), "lookup", str(tb)]
        cmds.append(rule)
    return cmds


def policy_decide(policies, flow):
    """Analytic: which table does `flow` ({src,dst,iif?,tos?}) use? lowest priority number first; else main."""
    for p in sorted(policies or [], key=lambda x: int(x["priority"])):
        ok = True
        if p.get("from") and _ip(flow.get("src", "0.0.0.0")) not in _net(p["from"]):
            ok = False
        if p.get("to") and _ip(flow.get("dst", "0.0.0.0")) not in _net(p["to"]):
            ok = False
        if p.get("iif") and p["iif"] != flow.get("iif"):
            ok = False
        if p.get("tos") is not None and int(p["tos"]) != int(flow.get("tos", -1)):
            ok = False
        if ok:
            return {"source": "analytic", "table": int(p["table"]), "priority": int(p["priority"])}
    return {"source": "analytic", "table": 254, "priority": 32766, "note": "main table (no rule matched)"}
