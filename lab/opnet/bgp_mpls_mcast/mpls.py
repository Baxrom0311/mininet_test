"""OPNET MPLS model -> Linux MPLS data plane + FRR ldpd/bgpd configuration.

`config.mpls` (router, `ldpd` in `daemons` for LDP):
    {"interfaces": ["r1-eth1"],              # label-switching interfaces (default: every addressed iface)
     "platform_labels": 100000,
     "ldp": {"router_id": "1.1.1.1", "transport_address": "1.1.1.1",
             "interfaces": ["r1-eth1"],       # default: mpls interfaces
             "hello_holdtime": 15, "hello_interval": 5, "session_holdtime": 180,
             "label_allocate": "host-routes", # or "all" (FRR default)
             "explicit_null": false,
             "targeted_neighbors": ["3.3.3.3"], "accept_targeted_hello": true,
             "passwords": {"2.2.2.2": "secret"}},
     "static_lsps": [ ... ]                   # see plan_te_tunnel(); statically signalled TE LSPs
     "l3vpn": {"vrfs": [{"name": "red", "table": 10, "interfaces": ["r1-eth2"],
                          "rd": "65000:1", "rt_import": ["65000:1"], "rt_export": ["65000:1"],
                          "redistribute": ["connected"]}],
               "vpnv4_neighbors": ["3.3.3.3"]}}  # PE-PE MP-BGP VPNv4 sessions (ASN from config.bgp)

What is NOT possible (see NOT_POSSIBLE): RSVP-TE signalling (FRR has no rsvpd), CR-LDP, OPNET
"MPLS TE" bandwidth-based CSPF. Closest honest alternatives: statically-configured explicit-path
LSPs (Linux `ip route ... encap mpls`, `ip -f mpls route`), SR-TE (lab/routing/segment_routing.py)
and LDP over the IGP shortest path.
"""

from __future__ import annotations

import ipaddress
import re

NOT_POSSIBLE = {
    "rsvp_te_signalling": {
        "why": "FRR ships no RSVP-TE daemon (no rsvpd); the Linux kernel only forwards labels.",
        "alternative": "static explicit-path LSPs (plan_te_tunnel) or SR-TE policies (lab.routing.segment_routing)",
    },
    "cr_ldp": {"why": "CR-LDP is obsolete (RFC 3468) and not implemented by FRR ldpd.",
               "alternative": "static LSPs / SR-TE"},
    "te_bandwidth_reservation_cspf": {
        "why": "No RSVP signalling and no TE database in FRR (isisd/ospfd TE extensions are advertisement only).",
        "alternative": "route the explicit path through `plan_te_tunnel` and enforce rate with tc on the links",
    },
    "frame_relay_atm_lsp": {"why": "No ATM/FR data plane in Linux/Mininet.", "alternative": "Ethernet LSPs"},
}

_IFNAME = re.compile(r"^[A-Za-z0-9_.@:-]{1,15}$")
_NAME = re.compile(r"^[A-Za-z0-9_.-]{1,15}$")
_RD = re.compile(r"^(\d{1,10}|\d+\.\d+\.\d+\.\d+):\d{1,10}$")
LABEL_MIN, LABEL_MAX = 16, 1048575


def mpls_cfg(dev) -> dict | None:
    cfg = (dev or {}).get("config") or {}
    m = cfg.get("mpls")
    if (dev or {}).get("type") != "router" or not isinstance(m, dict):
        return None
    return m


def _ip(v, what):
    try:
        return str(ipaddress.IPv4Address(str(v)))
    except ValueError as exc:
        raise ValueError(f"MPLS {what}: noto'g'ri IPv4 {v!r}") from exc


def _int(v, what, lo, hi):
    if isinstance(v, bool) or not isinstance(v, (int, str)) or not str(v).strip().isdigit() or not lo <= int(v) <= hi:
        raise ValueError(f"MPLS {what}: {lo}..{hi} oralig'ida butun son kerak: {v!r}")
    return int(v)


def _if(v, what):
    if not isinstance(v, str) or not _IFNAME.match(v):
        raise ValueError(f"MPLS {what}: noto'g'ri interfeys nomi {v!r}")
    return v


def mpls_interfaces(m: dict, addressed: list[str] | None = None) -> list[str]:
    ifs = m.get("interfaces")
    if ifs:
        return [_if(i, "interfaces") for i in ifs]
    return list(addressed or [])


# ───────────────────────── Linux data plane ─────────────────────────

def sysctl_cmds(m: dict, ifaces: list[str], vrf_names: list[str] | None = None) -> list[str]:
    """Shell commands enabling the kernel MPLS stack (mpls_router module + per-interface input)."""
    labels = _int(m.get("platform_labels", 100000), "platform_labels", 1, 1048575)
    cmds = ["modprobe mpls_router 2>/dev/null; modprobe mpls_iptunnel 2>/dev/null; modprobe vrf 2>/dev/null",
            f"sysctl -qw net.mpls.platform_labels={labels}"]
    for i in list(ifaces) + list(vrf_names or []):
        cmds.append(f"sysctl -qw net.mpls.conf.{_if(i, 'interface')}.input=1")
    return cmds


def _label(v, what):
    return _int(v, what, LABEL_MIN, LABEL_MAX)


def plan_te_tunnel(name: str, hops: list[dict], fec: str) -> dict[str, list[dict]]:
    """Explicit-path (statically signalled) LSP: the honest NetLab stand-in for an OPNET RSVP-TE LSP.

    hops = [{"router": "r1", "dev": "r1-eth1", "via": "10.0.12.2"},     # ingress, first hop
            {"router": "r2", "dev": "r2-eth2", "via": "10.0.23.3"},
            {"router": "r3", "dev": "r3-eth1", "via": "10.0.34.4"},
            {"router": "r4"}]                                          # egress (no dev/via)
    fec  = destination prefix steered into the LSP at the ingress.
    Labels are allocated deterministically from 1000+ (one per hop link). Penultimate-hop popping is
    used: the last transit router pops, the egress receives plain IP.
    -> {router: [static_lsp entry, ...]} ready to be appended to each router's config.mpls.static_lsps.
    """
    if not isinstance(hops, list) or len(hops) < 2:
        raise ValueError("TE tunnel kamida 2 hop (ingress, egress) talab qiladi")
    _name = str(name)
    if not _NAME.match(_name):
        raise ValueError(f"TE tunnel nomi noto'g'ri: {name!r}")
    fec = str(ipaddress.ip_network(fec, strict=False))
    base = 1000 + (sum(_name.encode()) % 100) * 100        # per-tunnel label block, deterministic
    out: dict[str, list[dict]] = {}
    n = len(hops)
    for idx, h in enumerate(hops):
        r = h["router"]
        if idx < n - 1:
            _if(h.get("dev"), "hop dev")
            _ip(h.get("via"), "hop via")
        entry: dict = {"tunnel": _name, "fec": fec}
        if idx == 0:
            # ingress: push label for next hop; with only 2 hops PHP means no label is pushed
            entry.update(role="ingress", dev=h["dev"], via=h["via"],
                         push=[] if n == 2 else [base + 1])
        elif idx == n - 1:
            entry.update(role="egress", in_label=None)     # PHP: egress receives plain IP
        else:
            in_label = base + idx
            if idx == n - 2:
                entry.update(role="transit", in_label=in_label, dev=h["dev"], via=h["via"], out_label=None)   # PHP pop
            else:
                entry.update(role="transit", in_label=in_label, dev=h["dev"], via=h["via"], out_label=base + idx + 1)
        out.setdefault(r, []).append(entry)
    return out


def static_lsp_cmds(lsps: list[dict]) -> list[str]:
    """Linux iproute2 commands for the router's static LSP entries (run inside the router netns)."""
    cmds = []
    for e in lsps or []:
        role = e.get("role")
        if role == "ingress":
            fec = str(ipaddress.ip_network(e["fec"], strict=False))
            push = [_label(x, "push label") for x in e.get("push") or []]
            via, dev = _ip(e["via"], "via"), _if(e["dev"], "dev")
            if push:
                cmds.append(f"ip route replace {fec} encap mpls {'/'.join(map(str, push))} via inet {via} dev {dev}")
            else:
                cmds.append(f"ip route replace {fec} via {via} dev {dev}")
        elif role == "transit":
            il = _label(e["in_label"], "in_label")
            via, dev = _ip(e["via"], "via"), _if(e["dev"], "dev")
            if e.get("out_label") is None:
                cmds.append(f"ip -f mpls route replace {il} via inet {via} dev {dev}")          # pop (PHP)
            else:
                cmds.append(f"ip -f mpls route replace {il} as {_label(e['out_label'], 'out_label')} via inet {via} dev {dev}")
        elif role == "egress":
            if e.get("in_label") is not None:
                cmds.append(f"ip -f mpls route replace {_label(e['in_label'], 'in_label')} via inet 127.0.0.1 dev lo")
        else:
            raise ValueError(f"MPLS static LSP role noma'lum: {role!r}")
    return cmds


# ───────────────────────── FRR ldpd ─────────────────────────

def ldp_frr_lines(m: dict, mpls_ifs: list[str]) -> list[str]:
    ldp = m.get("ldp")
    if not ldp:
        return []
    if not isinstance(ldp, dict):
        raise ValueError("MPLS ldp dict bo'lsin")
    lines = ["conf t", "mpls ldp"]
    rid = ldp.get("router_id")
    if rid:
        lines.append(f" router-id {_ip(rid, 'ldp router_id')}")
    for peer, pw in sorted((ldp.get("passwords") or {}).items()):
        if not isinstance(pw, str) or not pw or any(c.isspace() for c in pw):
            raise ValueError("MPLS ldp parol bo'sh yoki bo'shliqli bo'lmasin")
        lines.append(f" neighbor {_ip(peer, 'ldp password peer')} password {pw}")
    lines.append(" address-family ipv4")
    ta = ldp.get("transport_address") or rid
    if ta:
        lines.append(f"  discovery transport-address {_ip(ta, 'transport_address')}")
    if ldp.get("hello_holdtime") is not None:
        lines.append(f"  discovery hello holdtime {_int(ldp['hello_holdtime'], 'hello_holdtime', 1, 65535)}")
    if ldp.get("hello_interval") is not None:
        lines.append(f"  discovery hello interval {_int(ldp['hello_interval'], 'hello_interval', 1, 65535)}")
    if ldp.get("session_holdtime") is not None:
        lines.append(f"  session holdtime {_int(ldp['session_holdtime'], 'session_holdtime', 15, 65535)}")
    if ldp.get("accept_targeted_hello"):
        lines.append("  discovery targeted-hello accept")
    alloc = ldp.get("label_allocate")
    if alloc:
        if alloc not in ("host-routes", "all"):
            raise ValueError("MPLS ldp label_allocate: host-routes|all")
        lines.append("  label local allocate " + ("host-routes" if alloc == "host-routes" else "for all"))
    if ldp.get("explicit_null"):
        lines.append("  label local advertise explicit-null")
    for t in ldp.get("targeted_neighbors") or []:
        lines.append(f"  neighbor {_ip(t, 'targeted neighbor')} targeted")
    for ifn in dict.fromkeys(ldp.get("interfaces") or mpls_ifs):
        lines += [f"  interface {_if(ifn, 'ldp interface')}", "  exit"]
    lines += [" exit-address-family", "exit"]
    return lines


# ───────────────────────── L3VPN (VRF + MP-BGP VPNv4) ─────────────────────────

def _rts(lst, what):
    out = []
    for x in lst or []:
        if not _RD.match(str(x)):
            raise ValueError(f"MPLS l3vpn {what}: noto'g'ri route-target {x!r} (ASN:NN yoki IP:NN)")
        out.append(str(x))
    return out


def vrf_linux_cmds(l3vpn: dict) -> list[str]:
    """Linux VRF devices + enslaved interfaces (kernel `vrf` driver)."""
    cmds = ["sysctl -qw net.vrf.strict_mode=1 2>/dev/null"] if l3vpn.get("vrfs") else []
    seen_tables = set()
    for v in l3vpn.get("vrfs") or []:
        vn = v.get("name")
        if not isinstance(vn, str) or not _NAME.match(vn):
            raise ValueError(f"MPLS l3vpn VRF nomi noto'g'ri: {vn!r}")
        tbl = _int(v.get("table"), "vrf table", 1, 4294967295)
        if tbl in (253, 254, 255) or tbl in seen_tables:
            raise ValueError(f"MPLS l3vpn VRF table {tbl} band yoki zaxiralangan")
        seen_tables.add(tbl)
        cmds += [f"ip link add {vn} type vrf table {tbl}", f"ip link set {vn} up"]
        for ifn in v.get("interfaces") or []:
            cmds.append(f"ip link set {_if(ifn, 'vrf interface')} master {vn}")
    return cmds


def l3vpn_frr_lines(asn: int, l3vpn: dict) -> list[str]:
    """FRR bgpd L3VPN: per-VRF RD/RT/label export plus the global ipv4 vpn address-family."""
    if not l3vpn:
        return []
    lines = ["conf t"]
    for v in l3vpn.get("vrfs") or []:
        rd = v.get("rd")
        if not rd or not _RD.match(str(rd)):
            raise ValueError(f"MPLS l3vpn VRF {v.get('name')}: rd noto'g'ri {rd!r}")
        imp, exp = _rts(v.get("rt_import"), "rt_import"), _rts(v.get("rt_export"), "rt_export")
        if not imp and not exp:
            raise ValueError(f"MPLS l3vpn VRF {v.get('name')}: kamida bitta route-target kerak")
        lines += [f"router bgp {asn} vrf {v['name']}", " address-family ipv4 unicast"]
        for r in v.get("redistribute") or ["connected"]:
            if r not in ("connected", "static", "ospf", "rip", "kernel"):
                raise ValueError(f"MPLS l3vpn redistribute {r!r}")
            lines.append(f"  redistribute {r}")
        lines += ["  label vpn export auto", f"  rd vpn export {rd}"]
        if imp:
            lines.append(f"  rt vpn import {' '.join(imp)}")
        if exp:
            lines.append(f"  rt vpn export {' '.join(exp)}")
        lines += ["  export vpn", "  import vpn", " exit-address-family", "exit"]
    nbrs = l3vpn.get("vpnv4_neighbors") or []
    if nbrs:
        lines += [f"router bgp {asn}", " address-family ipv4 vpn"]
        for n in nbrs:
            lines.append(f"  neighbor {_ip(n, 'vpnv4 neighbor')} activate")
        lines += [" exit-address-family", "exit"]
    return lines


# ───────────────────────── validation / top-level ─────────────────────────

def validate(dev_name: str, dev: dict) -> list[str]:
    m = mpls_cfg(dev)
    cfg = (dev or {}).get("config") or {}
    if m is None:
        return [f"{dev_name}: config.mpls faqat router'da (dict)"] if cfg.get("mpls") not in (None, {}) else []
    errs = []
    try:
        ifs = mpls_interfaces(m)
        sysctl_cmds(m, ifs)
        ldp_frr_lines(m, ifs)
        static_lsp_cmds(m.get("static_lsps"))
        l3 = m.get("l3vpn") or {}
        vrf_linux_cmds(l3)
        if l3:
            bgp = cfg.get("bgp") or {}
            if not bgp.get("asn"):
                errs.append(f"{dev_name}: L3VPN uchun config.bgp.asn kerak")
            else:
                l3vpn_frr_lines(int(bgp["asn"]), l3)
    except (ValueError, KeyError, TypeError) as exc:
        errs.append(f"{dev_name}: {exc}")
    if m.get("ldp") and "ldpd" not in (cfg.get("daemons") or []):
        errs.append(f"{dev_name}: MPLS LDP sozlangan, lekin daemons ichida 'ldpd' yo'q")
    if (m.get("l3vpn") or {}).get("vrfs") and "bgpd" not in (cfg.get("daemons") or []):
        errs.append(f"{dev_name}: L3VPN uchun 'bgpd' kerak")
    return errs


def validate_project(project: dict) -> list[str]:
    errs = []
    for n, d in (project.get("devices") or {}).items():
        errs += validate(n, d)
    return errs


def render_all(dev_name: str, dev: dict, addressed_ifaces: list[str] | None = None) -> dict:
    """Everything the driver must run for this router: {"shell": [...], "vtysh": [...], "vtysh_vpn": [...]}."""
    m = mpls_cfg(dev)
    if m is None:
        return {"shell": [], "vtysh": [], "vtysh_vpn": []}
    cfg = dev.get("config") or {}
    ifs = mpls_interfaces(m, addressed_ifaces)
    l3 = m.get("l3vpn") or {}
    vrfs = [v["name"] for v in l3.get("vrfs") or []]
    shell = sysctl_cmds(m, ifs, vrfs) + vrf_linux_cmds(l3) + static_lsp_cmds(m.get("static_lsps"))
    vpn = l3vpn_frr_lines(int((cfg.get("bgp") or {}).get("asn", 0)), l3) if l3 else []
    return {"shell": shell, "vtysh": ldp_frr_lines(m, ifs), "vtysh_vpn": vpn}
