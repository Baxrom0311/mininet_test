"""OPNET-named statistics collected from REAL counters (FRR vtysh JSON, Linux /proc, iproute2, tcpdump).

Nothing here is simulated: every sample carries `source: "measured"` and `origin` (the exact command
or /proc file it was read from).  Samples that need a capability the router lacks (e.g. soft-reconfiguration
for inbound policy discards) are reported with `value: None` and a `note`, never guessed.

Collectors take two callables supplied by the driver (Mininet node namespace):
    vty(cmd) -> str    e.g. lambda c: node.cmd(f"vtysh -N r1 -c {shlex.quote(c)}")
    sh(cmd)  -> str    plain shell in the router namespace
Counters are cumulative; `rates(prev, cur, dt)` turns two snapshots into OPNET-style per-second statistics.

Naming follows OPNET's `<Group>.<Name> (unit)` convention.  `opnet_documented=True` means the exact
name appears in docs/opnet-study/03 (statistics list); others follow the same convention for the
equivalent OPNET model statistic but their exact OPNET spelling is unverified.
"""

from __future__ import annotations

import json
import re
from typing import Callable, Iterable

Runner = Callable[[str], str]

# name -> (unit, kind, opnet_documented, how it is measured)
CATALOG: dict[str, dict] = {
    # --- BGP ---------------------------------------------------------------------------------------------
    "BGP.Traffic Received (bits/sec)": dict(unit="bits/sec", kind="rate", documented=True,
        measure="tcpdump tcp port 179 payload bytes (parse_tcpdump_bgp), per router address set"),
    "BGP.Traffic Sent (bits/sec)": dict(unit="bits/sec", kind="rate", documented=True,
        measure="tcpdump tcp port 179 payload bytes (parse_tcpdump_bgp)"),
    "BGP.Policy Discards": dict(unit="routes", kind="gauge", documented=True,
        measure="`show bgp ipv4 unicast neighbors X received-routes json` count minus accepted prefixes "
                "(needs neighbor soft-reconfig_in)"),
    "bgp.Updates Sent": dict(unit="messages", kind="counter", documented=True,
        measure="`show bgp neighbors json` messageStats.updatesSent summed over peers"),
    "BGP.Updates Received (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="`show bgp neighbors json` messageStats.updatesRecv"),
    "BGP.Keepalives Sent (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="`show bgp neighbors json` messageStats.keepalivesSent"),
    "BGP.Notifications Sent (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="`show bgp neighbors json` messageStats.notificationsSent"),
    "BGP.Open Messages Sent (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="`show bgp neighbors json` messageStats.opensSent"),
    "BGP.Established Sessions (sessions)": dict(unit="sessions", kind="gauge", documented=False,
        measure="`show bgp summary json` peers with state Established"),
    "BGP.Session Flaps (count)": dict(unit="count", kind="counter", documented=False,
        measure="`show bgp neighbors json` connectionsDropped"),
    "BGP.Routing Table Size (routes)": dict(unit="routes", kind="gauge", documented=False,
        measure="`show bgp ipv4 unicast summary json` ribCount"),
    "BGP.Prefixes Received (routes)": dict(unit="routes", kind="gauge", documented=False,
        measure="`show bgp summary json` peers[].pfxRcd"),
    # --- MPLS / LDP --------------------------------------------------------------------------------------
    "MPLS.Traffic Received (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`ip -j stats show group afstats subgroup mpls` rx_packets (kernel MPLS)"),
    "MPLS.Traffic Sent (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`ip -j stats ... mpls` tx_packets"),
    "MPLS.Traffic Received (bytes)": dict(unit="bytes", kind="counter", documented=False,
        measure="`ip -j stats ... mpls` rx_bytes"),
    "MPLS.Traffic Sent (bytes)": dict(unit="bytes", kind="counter", documented=False,
        measure="`ip -j stats ... mpls` tx_bytes"),
    "MPLS.Traffic Dropped (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`ip -j stats ... mpls` rx_dropped+rx_noroute+rx_errors"),
    "MPLS.LSP Count (LSPs)": dict(unit="LSPs", kind="gauge", documented=False,
        measure="`ip -j -f mpls route show` entries (kernel label forwarding table)"),
    "MPLS LDP.Established Sessions (sessions)": dict(unit="sessions", kind="gauge", documented=False,
        measure="`show mpls ldp neighbor json` state OPERATIONAL"),
    "MPLS LDP.FEC Bindings (bindings)": dict(unit="bindings", kind="gauge", documented=False,
        measure="`show mpls ldp binding json` (FEC -> label) rows"),
    "MPLS LDP.Installed LSPs (LSPs)": dict(unit="LSPs", kind="gauge", documented=False,
        measure="`show mpls table json` entries with installed=true"),
    "MPLS VPN.VRF Routes (routes)": dict(unit="routes", kind="gauge", documented=False,
        measure="`show bgp vrf all ipv4 unicast summary json` ribCount per VRF"),
    # --- multicast ---------------------------------------------------------------------------------------
    "IGMP.Messages Received (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="/proc/net/snmp Igmp InMsgs"),
    "IGMP.Messages Sent (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="/proc/net/snmp Igmp OutMsgs"),
    "IGMP.Queries Received (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="/proc/net/snmp Igmp InQueries"),
    "IGMP.Reports Received (messages)": dict(unit="messages", kind="counter", documented=False,
        measure="/proc/net/snmp Igmp InReports"),
    "IGMP.Groups Joined (groups)": dict(unit="groups", kind="gauge", documented=False,
        measure="`show ip igmp groups json` rows"),
    "PIM-SM.Neighbors (neighbors)": dict(unit="neighbors", kind="gauge", documented=False,
        measure="`show ip pim neighbor json` rows"),
    "PIM-SM.Hello Traffic Sent (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`show ip pim interface traffic json` helloTx"),
    "PIM-SM.Hello Traffic Received (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`show ip pim interface traffic json` helloRx"),
    "PIM-SM.Join/Prune Traffic Sent (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`show ip pim interface traffic json` joinPruneTx / joinTx"),
    "PIM-SM.Join/Prune Traffic Received (packets)": dict(unit="packets", kind="counter", documented=False,
        measure="`show ip pim interface traffic json` joinPruneRx / joinRx"),
    "IP.Multicast Traffic Forwarded (bits)": dict(unit="bits", kind="counter", documented=False,
        measure="/proc/net/ip_mr_cache Bytes*8 (kernel MFC)"),
    "IP.Multicast Traffic Dropped (bits)": dict(unit="bits", kind="counter", documented=True,
        measure="closest honest: /proc/net/ip_mr_cache 'Wrong' = packets failing the RPF iif check "
                "(multiplied by mean packet size); NOT queue drops"),
    "IP.Multicast Routes (entries)": dict(unit="entries", kind="gauge", documented=False,
        measure="/proc/net/ip_mr_cache rows (kernel multicast forwarding cache)"),
}


def sample(name: str, value, scope: str, origin: str, note: str | None = None) -> dict:
    meta = CATALOG[name]
    s = {"name": name, "value": value, "unit": meta["unit"], "kind": meta["kind"], "scope": scope,
         "source": "measured", "origin": origin, "opnet_documented": meta["documented"]}
    if note:
        s["note"] = note
    return s


def _json(text: str):
    """Parse vtysh JSON; tolerate banner lines before the first brace/bracket. None when unparsable."""
    if not isinstance(text, str):
        return None
    for i, ch in enumerate(text):
        if ch in "{[":
            try:
                return json.loads(text[i:])
            except ValueError:
                return None
    return None


def _num(v):
    return v if isinstance(v, (int, float)) and not isinstance(v, bool) else None


def _walk(obj: object, key: str) -> Iterable:
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k == key:
                yield v
            yield from _walk(v, key)
    elif isinstance(obj, list):
        for v in obj:
            yield from _walk(v, key)


# ───────────────────────────────── BGP ─────────────────────────────────

def _bgp_peers(summary) -> dict:
    """FRR summary json: {"ipv4Unicast": {"peers": {...}, "ribCount": n}} (or flat). -> {afi: obj}"""
    if not isinstance(summary, dict):
        return {}
    if "peers" in summary:
        return {"all": summary}
    return {k: v for k, v in summary.items() if isinstance(v, dict) and "peers" in v}


def parse_bgp_summary(summary) -> dict:
    est = rcvd = 0
    rib = None
    peers_seen = {}
    for afi, obj in _bgp_peers(summary).items():
        if _num(obj.get("ribCount")) is not None and afi in ("ipv4Unicast", "all"):
            rib = obj["ribCount"]
        for ip, p in (obj.get("peers") or {}).items():
            if p.get("state") == "Established":
                peers_seen[ip] = p
    for p in peers_seen.values():
        est += 1
        rcvd += _num(p.get("pfxRcd")) or 0
    return {"established": est, "prefixes_received": rcvd, "rib": rib, "peers": sorted(peers_seen)}


def parse_bgp_neighbors(neigh) -> dict:
    """`show bgp neighbors json` -> per-peer message counters and totals."""
    tot = {k: 0 for k in ("updatesSent", "updatesRecv", "keepalivesSent", "notificationsSent", "opensSent",
                          "connectionsDropped")}
    per_peer = {}
    if isinstance(neigh, dict):
        for ip, n in neigh.items():
            if not isinstance(n, dict):
                continue
            ms = n.get("messageStats") or {}
            row = {k: _num(ms.get(k)) or 0 for k in ("updatesSent", "updatesRecv", "keepalivesSent",
                                                      "notificationsSent", "opensSent")}
            row["connectionsDropped"] = _num(n.get("connectionsDropped")) or 0
            af = (n.get("addressFamilyInfo") or {}).get("ipv4Unicast") or {}
            row["acceptedPrefixCounter"] = _num(af.get("acceptedPrefixCounter"))
            per_peer[ip] = row
            for k in tot:
                tot[k] += row[k]
    return {"totals": tot, "peers": per_peer}


def count_received_routes(received) -> int | None:
    if not isinstance(received, dict):
        return None
    if _num(received.get("totalRoutes")) is not None:
        return int(received["totalRoutes"])
    if isinstance(received.get("routes"), dict):
        return len(received["routes"])
    return None


_TCPDUMP = re.compile(r"^(?P<ts>\d+(?:\.\d+)?)\s+IP6?\s+(?P<src>\S+)\.(?P<sp>\d+)\s+>\s+(?P<dst>\S+)\.(?P<dp>\d+):\s+"
                      r"(?:Flags\s+\[[^\]]*\].*?length\s+(?P<l1>\d+)|tcp\s+(?P<l2>\d+))")


def parse_tcpdump_bgp(text: str, local_ips: Iterable[str], port: int = 179) -> dict:
    """Sum BGP TCP payload per direction from `tcpdump -nn -tt [-q] 'tcp port 179'` text.
    Accepts both `-q` (`... tcp 19`) and normal (`Flags [P.], ... length 19`) lines.
    A segment is 'sent' if its source address is local, 'received' otherwise. Pure-ACK segments
    (length 0) are ignored: OPNET counts BGP packets, not TCP control segments."""
    local = set(local_ips)
    out = {"sent_bytes": 0, "received_bytes": 0, "sent_pkts": 0, "received_pkts": 0,
           "first_ts": None, "last_ts": None}
    for line in (text or "").splitlines():
        m = _TCPDUMP.match(line.strip())
        if not m or port not in (int(m["sp"]), int(m["dp"])):
            continue
        length = int(m["l1"] or m["l2"] or 0)
        if length <= 0:
            continue
        ts = float(m["ts"])
        out["first_ts"] = ts if out["first_ts"] is None else min(out["first_ts"], ts)
        out["last_ts"] = ts if out["last_ts"] is None else max(out["last_ts"], ts)
        d = "sent" if m["src"] in local else "received"
        out[f"{d}_bytes"] += length
        out[f"{d}_pkts"] += 1
    return out


def collect_bgp(vty: Runner, scope: str, sh: Runner | None = None, local_ips: Iterable[str] = (),
                tcpdump_seconds: int = 0) -> list[dict]:
    out = []
    sj = _json(vty("show bgp summary json"))
    o = "vtysh: show bgp summary json"
    if sj is None:
        return [sample("BGP.Established Sessions (sessions)", None, scope, o, "bgpd not running / no JSON")]
    s = parse_bgp_summary(sj)
    out.append(sample("BGP.Established Sessions (sessions)", s["established"], scope, o))
    out.append(sample("BGP.Prefixes Received (routes)", s["prefixes_received"], scope, o))
    if s["rib"] is not None:
        out.append(sample("BGP.Routing Table Size (routes)", s["rib"], scope, o))
    nj = parse_bgp_neighbors(_json(vty("show bgp neighbors json")))
    o = "vtysh: show bgp neighbors json"
    t = nj["totals"]
    out += [sample("bgp.Updates Sent", t["updatesSent"], scope, o),
            sample("BGP.Updates Received (messages)", t["updatesRecv"], scope, o),
            sample("BGP.Keepalives Sent (messages)", t["keepalivesSent"], scope, o),
            sample("BGP.Notifications Sent (messages)", t["notificationsSent"], scope, o),
            sample("BGP.Open Messages Sent (messages)", t["opensSent"], scope, o),
            sample("BGP.Session Flaps (count)", t["connectionsDropped"], scope, o)]
    # Policy discards: received (pre-policy, Adj-RIB-In) minus accepted (post-policy)
    discards, missing = 0, []
    for ip, row in nj["peers"].items():
        rr = count_received_routes(_json(vty(f"show bgp ipv4 unicast neighbors {ip} received-routes json")))
        if rr is None or row["acceptedPrefixCounter"] is None:
            missing.append(ip)
        else:
            discards += max(0, rr - int(row["acceptedPrefixCounter"]))
    out.append(sample("BGP.Policy Discards", None if missing and not discards else discards, scope,
                      "vtysh: neighbors X received-routes json vs acceptedPrefixCounter",
                      f"received-routes unavailable for {missing} (set neighbor soft_reconfig_in)" if missing else None))
    if sh and tcpdump_seconds > 0 and local_ips:
        txt = sh(f"timeout {int(tcpdump_seconds)} tcpdump -nn -tt -q -i any 'tcp port 179' 2>/dev/null")
        td = parse_tcpdump_bgp(txt, local_ips)
        for nm, k in (("BGP.Traffic Received (bits/sec)", "received_bytes"), ("BGP.Traffic Sent (bits/sec)", "sent_bytes")):
            out.append(sample(nm, td[k] * 8 / tcpdump_seconds, scope, f"tcpdump {tcpdump_seconds}s tcp port 179 (payload)"))
    return out


# ───────────────────────────────── MPLS ─────────────────────────────────

def parse_mpls_afstats(js) -> dict:
    """`ip -j stats show group afstats subgroup mpls` -> summed counters (tolerates stats/stats64 spellings)."""
    tot = {k: 0 for k in ("rx_packets", "tx_packets", "rx_bytes", "tx_bytes", "rx_dropped", "rx_noroute", "rx_errors")}
    found = False
    for e in js if isinstance(js, list) else []:
        st = e.get("stats64") or e.get("stats") or {}
        if not st:
            continue
        found = True
        for k in tot:
            tot[k] += _num(st.get(k)) or 0
    return {"found": found, **tot}


def parse_ldp_neighbors(js) -> dict:
    rows = js.get("neighbors") if isinstance(js, dict) else js
    rows = rows if isinstance(rows, list) else []
    op = sum(1 for r in rows if isinstance(r, dict) and str(r.get("state", "")).upper() in ("OPERATIONAL", "ESTABLISHED"))
    return {"total": len(rows), "operational": op}


def parse_ldp_bindings(js) -> int:
    rows = js.get("bindings") if isinstance(js, dict) else js
    return len(rows) if isinstance(rows, list) else 0


def parse_mpls_table(js) -> dict:
    """`show mpls table json`: {"16": {"inLabel": 16, "installed": true, "type": "LDP", ...}, ...}"""
    n = inst = 0
    if isinstance(js, dict):
        for v in js.values():
            if isinstance(v, dict):
                n += 1
                inst += 1 if v.get("installed") else 0
    return {"entries": n, "installed": inst}


def collect_mpls(vty: Runner, sh: Runner, scope: str, vrfs: Iterable[str] = ()) -> list[dict]:
    out = []
    o = "ip -j stats show group afstats subgroup mpls"
    a = parse_mpls_afstats(_json(sh("ip -j stats show group afstats subgroup mpls 2>/dev/null")))
    note = None if a["found"] else "kernel exposes no MPLS afstats (mpls_router not loaded or old iproute2)"
    for nm, k in (("MPLS.Traffic Received (packets)", "rx_packets"), ("MPLS.Traffic Sent (packets)", "tx_packets"),
                  ("MPLS.Traffic Received (bytes)", "rx_bytes"), ("MPLS.Traffic Sent (bytes)", "tx_bytes")):
        out.append(sample(nm, a[k] if a["found"] else None, scope, o, note))
    out.append(sample("MPLS.Traffic Dropped (packets)",
                      a["rx_dropped"] + a["rx_noroute"] + a["rx_errors"] if a["found"] else None, scope, o, note))
    routes = _json(sh("ip -j -f mpls route show 2>/dev/null"))
    out.append(sample("MPLS.LSP Count (LSPs)", len(routes) if isinstance(routes, list) else None, scope,
                      "ip -j -f mpls route show"))
    nb = parse_ldp_neighbors(_json(vty("show mpls ldp neighbor json")))
    out.append(sample("MPLS LDP.Established Sessions (sessions)", nb["operational"], scope, "vtysh: show mpls ldp neighbor json"))
    out.append(sample("MPLS LDP.FEC Bindings (bindings)", parse_ldp_bindings(_json(vty("show mpls ldp binding json"))),
                      scope, "vtysh: show mpls ldp binding json"))
    out.append(sample("MPLS LDP.Installed LSPs (LSPs)", parse_mpls_table(_json(vty("show mpls table json")))["installed"],
                      scope, "vtysh: show mpls table json"))
    for v in vrfs:
        sj = _json(vty(f"show bgp vrf {v} ipv4 unicast summary json"))
        rib = None
        for ob in ([sj] if isinstance(sj, dict) and "ribCount" in sj else list((sj or {}).values()) if isinstance(sj, dict) else []):
            if isinstance(ob, dict) and _num(ob.get("ribCount")) is not None:
                rib = ob["ribCount"]
        out.append(sample("MPLS VPN.VRF Routes (routes)", rib, f"{scope}/{v}", f"vtysh: show bgp vrf {v} ipv4 unicast summary json"))
    return out


# ───────────────────────────────── multicast ─────────────────────────────────

def parse_proc_snmp_igmp(text: str) -> dict:
    """/proc/net/snmp: two `Igmp:` lines (header, values)."""
    lines = [ln.split() for ln in (text or "").splitlines() if ln.startswith("Igmp:")]
    if len(lines) < 2 or len(lines[0]) != len(lines[1]):
        return {}
    return {k: int(v) for k, v in zip(lines[0][1:], lines[1][1:]) if v.isdigit()}


def parse_ip_mr_cache(text: str) -> dict:
    """/proc/net/ip_mr_cache: `Group Origin Iif Pkts Bytes Wrong Oifs` rows."""
    rows = []
    for ln in (text or "").splitlines()[1:]:
        p = ln.split()
        if len(p) >= 6 and all(x.isdigit() for x in (p[3], p[4], p[5])):
            rows.append({"group": p[0], "origin": p[1], "iif": p[2], "pkts": int(p[3]),
                         "bytes": int(p[4]), "wrong": int(p[5])})
    return {"entries": len(rows), "bytes": sum(r["bytes"] for r in rows), "pkts": sum(r["pkts"] for r in rows),
            "wrong_pkts": sum(r["wrong"] for r in rows), "rows": rows}


def parse_pim_traffic(js) -> dict:
    """`show ip pim interface traffic json` -> summed Hello/JoinPrune counters (key spellings vary by FRR)."""
    tot = {"helloTx": 0, "helloRx": 0, "joinPruneTx": 0, "joinPruneRx": 0}
    if isinstance(js, dict):
        for ent in js.values():
            if not isinstance(ent, dict):
                continue
            tot["helloTx"] += _num(ent.get("helloTx")) or 0
            tot["helloRx"] += _num(ent.get("helloRx")) or 0
            tot["joinPruneTx"] += _num(ent.get("joinPruneTx", ent.get("joinTx"))) or 0
            tot["joinPruneRx"] += _num(ent.get("joinPruneRx", ent.get("joinRx"))) or 0
    return tot


def _count_rows(js) -> int | None:
    """Count leaf records in nested FRR json: igmp groups {iface:{group:{...}}}, pim neighbors {iface:{ip:{...}}}."""
    if not isinstance(js, dict):
        return None
    n = 0
    for v in js.values():
        if isinstance(v, dict):
            n += len(v)
    return n


def collect_multicast(vty: Runner, sh: Runner, scope: str) -> list[dict]:
    out = []
    ig = parse_proc_snmp_igmp(sh("cat /proc/net/snmp 2>/dev/null"))
    o = "/proc/net/snmp Igmp"
    for nm, k in (("IGMP.Messages Received (messages)", "InMsgs"), ("IGMP.Messages Sent (messages)", "OutMsgs"),
                  ("IGMP.Queries Received (messages)", "InQueries"), ("IGMP.Reports Received (messages)", "InReports")):
        out.append(sample(nm, ig.get(k), scope, o, None if k in ig else "counter missing in /proc/net/snmp"))
    out.append(sample("IGMP.Groups Joined (groups)", _count_rows(_json(vty("show ip igmp groups json"))), scope,
                      "vtysh: show ip igmp groups json"))
    out.append(sample("PIM-SM.Neighbors (neighbors)", _count_rows(_json(vty("show ip pim neighbor json"))), scope,
                      "vtysh: show ip pim neighbor json"))
    pt = _json(vty("show ip pim interface traffic json"))
    tr = parse_pim_traffic(pt)
    o = "vtysh: show ip pim interface traffic json"
    for nm, k in (("PIM-SM.Hello Traffic Sent (packets)", "helloTx"), ("PIM-SM.Hello Traffic Received (packets)", "helloRx"),
                  ("PIM-SM.Join/Prune Traffic Sent (packets)", "joinPruneTx"),
                  ("PIM-SM.Join/Prune Traffic Received (packets)", "joinPruneRx")):
        out.append(sample(nm, tr[k] if pt is not None else None, scope, o, None if pt is not None else "pimd not running / command unsupported"))
    mr = parse_ip_mr_cache(sh("cat /proc/net/ip_mr_cache 2>/dev/null"))
    o = "/proc/net/ip_mr_cache"
    out.append(sample("IP.Multicast Routes (entries)", mr["entries"], scope, o))
    out.append(sample("IP.Multicast Traffic Forwarded (bits)", mr["bytes"] * 8, scope, o))
    mean = (mr["bytes"] / mr["pkts"]) if mr["pkts"] else 0
    out.append(sample("IP.Multicast Traffic Dropped (bits)", int(mr["wrong_pkts"] * mean * 8), scope, o,
                      "RPF-failed (wrong iif) packets x mean packet size; not queue drops"))
    return out


def collect_all(vty: Runner, sh: Runner, scope: str, daemons: Iterable[str], vrfs: Iterable[str] = (),
                local_ips: Iterable[str] = (), tcpdump_seconds: int = 0) -> list[dict]:
    d = set(daemons)
    out = []
    if "bgpd" in d:
        out += collect_bgp(vty, scope, sh, local_ips, tcpdump_seconds)
    if "ldpd" in d or "mpls" in d:
        out += collect_mpls(vty, sh, scope, vrfs)
    if "pimd" in d:
        out += collect_multicast(vty, sh, scope)
    return out


def rates(prev: list[dict], cur: list[dict], dt: float) -> list[dict]:
    """Turn two cumulative snapshots into per-second samples (counter kinds only)."""
    if dt <= 0:
        raise ValueError("dt must be > 0")
    before = {(s["name"], s["scope"]): s["value"] for s in prev}
    out = []
    for s in cur:
        if s["kind"] != "counter" or s["value"] is None:
            continue
        b = before.get((s["name"], s["scope"]))
        if b is None or s["value"] < b:           # missing or counter reset (daemon restart)
            continue
        r = dict(s, value=(s["value"] - b) / dt, kind="rate", unit=s["unit"] + "/sec")
        r["name"] = re.sub(r"\((\w+)\)$", r"(\1/sec)", s["name"]) if "(" in s["name"] else s["name"] + " (per sec)"
        out.append(r)
    return out
