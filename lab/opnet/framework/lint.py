"""Config lint with a 0-100 score (OPNET "Network Difference/Config best-practice" idea).

    lint(project, scenario=None) -> {"score": 0..100, "findings": [{rule, severity, device, message}],
                                     "counts": {...}, "source": "static-analysis"}

Pure static analysis of the project JSON (no daemons are run). Score = 100 minus 15 per error,
5 per warning, 1 per info (floor 0). Rules are conservative: each fires only when the project
text states the fact (e.g. an explicit `ip ospf hello-interval`), so defaults never trigger them.
"""

import ipaddress
import re

from lab.model import ifname

PENALTY = {"error": 15, "warning": 5, "info": 1}
L3_ROUTING = ("router",)
_RE_IFACE = re.compile(r"^\s*interface\s+(\S+)", re.M)
_RE_RID = re.compile(r"^\s*(?:ospf\s+)?router-id\s+\S+", re.M)


def _finding(rule, severity, device, message):
    return {"rule": rule, "severity": severity, "device": device, "message": message}


def _iface_blocks(startup):
    """{ifname: [lines]} for `interface X` blocks and "" for global lines."""
    blocks, cur = {"": []}, ""
    for line in (startup or "").splitlines():
        m = _RE_IFACE.match(line)
        if m:
            cur = m.group(1)
            blocks.setdefault(cur, [])
        elif line.strip() == "!" or (line and not line[0].isspace() and not line.startswith("interface")
                                     and cur):
            cur = ""
        blocks[cur].append(line)
    return blocks


def _ospf_if(startup):
    """{ifname: {"hello": int, "dead": int}} for explicitly configured timers."""
    out = {}
    for name, lines in _iface_blocks(startup).items():
        if not name:
            continue
        for line in lines:
            m = re.match(r"\s*ip ospf (hello-interval|dead-interval)\s+(\d+)", line)
            if m:
                out.setdefault(name, {})["hello" if m.group(1) == "hello-interval" else "dead"] = int(m.group(2))
    return out


def _ospf_areas(startup):
    return {m.group(1) for m in re.finditer(r"^\s*network\s+\S+\s+area\s+(\S+)", startup or "", re.M)}


def _norm_area(a):
    try:
        return int(a)
    except ValueError:
        try:
            return int(ipaddress.IPv4Address(a))
        except ValueError:
            return a


def _components(project, scenario=None):
    parent = {d: d for d in project.get("devices") or {}}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for link in (project.get("links") or {}).values():
        if link.get("up") is False:
            continue
        a, b = (link.get("a") or {}).get("dev"), (link.get("b") or {}).get("dev")
        if a in parent and b in parent:
            parent[find(a)] = find(b)
    return find


def lint(project, scenario=None):
    devs = project.get("devices") or {}
    links = project.get("links") or {}
    findings = []

    # --- addressing -------------------------------------------------------------------------
    owners, nets = {}, {}
    for dname, d in sorted(devs.items()):
        for ifn, ic in sorted(((d.get("config") or {}).get("interfaces") or {}).items()):
            raw = (ic or {}).get("ip")
            if not raw or raw == "dhcp":
                continue
            try:
                iface = ipaddress.ip_interface(raw)
            except ValueError:
                findings.append(_finding("bad_ip", "error", dname, f"{ifn}: invalid address {raw!r}"))
                continue
            owners.setdefault(iface.ip, []).append((dname, ifn))
            nets.setdefault(iface.network, []).append((dname, ifn))
    for ip, who in sorted(owners.items(), key=lambda kv: str(kv[0])):
        if len(who) > 1:
            findings.append(_finding("duplicate_ip", "error", who[0][0],
                                     f"{ip} configured on " + ", ".join(f"{d}:{i}" for d, i in who)))
    netlist = sorted(nets, key=lambda n: (n.version, int(n.network_address), n.prefixlen))
    for i, n1 in enumerate(netlist):
        for n2 in netlist[i + 1:]:
            if n1.version == n2.version and n1.overlaps(n2):
                findings.append(_finding("overlapping_subnet", "warning", nets[n1][0][0],
                                         f"{n1} overlaps {n2} ({nets[n2][0][0]}:{nets[n2][0][1]})"))

    # --- per-router OSPF facts ---------------------------------------------------------------
    timers, areas = {}, {}
    for dname, d in devs.items():
        cfg = d.get("config") or {}
        startup = cfg.get("startup") or ""
        if "ospfd" not in (cfg.get("daemons") or []):
            continue
        timers[dname] = _ospf_if(startup)
        areas[dname] = {_norm_area(a) for a in _ospf_areas(startup)}
        if not _RE_RID.search(startup):
            findings.append(_finding("missing_router_id", "warning", dname,
                                     "ospfd without explicit router-id (FRR picks the highest interface IP)"))
        for ifn, t in sorted(timers[dname].items()):
            if "hello" in t and "dead" in t and t["dead"] < 3 * t["hello"]:
                findings.append(_finding("ospf_dead_lt_3x_hello", "warning", dname,
                                         f"{ifn}: dead {t['dead']}s < 3 x hello {t['hello']}s (flaps on a lost packet)"))
    if any(a not in (0, "0") for s in areas.values() for a in s) and not any(0 in s for s in areas.values()):
        findings.append(_finding("ospf_no_backbone", "error", None, "non-zero OSPF areas exist but no router is in area 0"))

    # --- links ------------------------------------------------------------------------------
    for lid, link in sorted(links.items()):
        ea, eb = link.get("a") or {}, link.get("b") or {}
        da, db = ea.get("dev"), eb.get("dev")
        if da not in devs or db not in devs:
            findings.append(_finding("dangling_link", "error", None, f"{lid}: endpoint device missing"))
            continue
        ia, ib = ifname(da, ea.get("port")), ifname(db, eb.get("port"))
        if da in timers and db in timers:
            ta, tb = timers[da].get(ia, {}), timers[db].get(ib, {})
            for key in ("hello", "dead"):
                if key in ta and key in tb and ta[key] != tb[key]:
                    findings.append(_finding("ospf_timer_mismatch", "error", da,
                                             f"{lid}: {key} {ta[key]}s on {da} vs {tb[key]}s on {db} - adjacency will not form"))
                elif (key in ta) != (key in tb) and ta.get(key, tb.get(key)) is not None and (
                        (devs[da].get("config") or {}).get("startup") and (devs[db].get("config") or {}).get("startup")):
                    # one side explicit, other side default (hello 10 / dead 40)
                    default = 10 if key == "hello" else 40
                    val = ta.get(key, tb.get(key))
                    if val != default:
                        findings.append(_finding("ospf_timer_mismatch", "error", da,
                                                 f"{lid}: {key} {val}s set on one side only (other side uses default {default}s)"))
        mtu_a = (((devs[da].get("config") or {}).get("interfaces") or {}).get(ia) or {}).get("mtu")
        mtu_b = (((devs[db].get("config") or {}).get("interfaces") or {}).get(ib) or {}).get("mtu")
        if mtu_a and mtu_b and mtu_a != mtu_b:
            findings.append(_finding("mtu_mismatch", "warning", da, f"{lid}: MTU {mtu_a} vs {mtu_b}"))
        if devs[da].get("type") == "router" and devs[db].get("type") == "router":
            for dn in (da, db):
                cfg = devs[dn].get("config") or {}
                if not (cfg.get("daemons") or cfg.get("routes") or cfg.get("gateway")):
                    findings.append(_finding("link_no_routing", "info", dn,
                                             f"{lid}: router-router link but {dn} has no routing daemon, static route or gateway"))

    # --- connectivity of declared flows -----------------------------------------------------------
    if scenario:
        find = _components(project)
        for i, app in enumerate(scenario.get("apps") or []):
            src, dst = app.get("src"), app.get("dst")
            for dn in ([dst] if isinstance(dst, str) else (dst or [])):
                if src in devs and dn in devs and find(src) != find(dn):
                    findings.append(_finding("unreachable_flow", "error", src,
                                             f"apps[{i}] {src}->{dn}: no connected path (links down or missing)"))
    counts = {k: sum(f["severity"] == k for f in findings) for k in PENALTY}
    score = max(0, 100 - sum(PENALTY[f["severity"]] for f in findings))
    return {"score": score, "findings": findings, "counts": counts, "source": "static-analysis"}
