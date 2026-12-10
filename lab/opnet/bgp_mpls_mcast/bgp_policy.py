"""OPNET BGP attributes -> FRR (bgpd) configuration, as an extension of `lab.bgp.frr_config`.

OPNET "BGP Parameters" (Neighbor Information, Route Map Configuration, Confederation, Route
Reflector, timers, Community/Local-Pref/MED/AS-path policy) map onto extra keys of `config.bgp`.
`lab.bgp.frr_config()` stays the single entry point: it renders the base block and then calls
`wrap(b, base)` from here, which is a no-op when none of the extension keys are present.

Extension keys (all optional)
  global:   cluster_id, confederation{identifier, peers[]}, timers{keepalive, hold},
            bestpath{always_compare_med, deterministic_med, as_path_multipath_relax,
                     compare_routerid, med_confed}, maximum_paths{ebgp, ibgp},
            default_local_pref, graceful_restart, aggregates[{prefix, summary_only, as_set}]
  policy:   prefix_lists{name:[{seq, action, prefix, ge, le}]}
            as_path_lists{name:[{action, regex}]}
            community_lists{name:[{action, communities[], type: standard|expanded}]}
            route_maps{name:[{seq, action, match{...}, set{...}, call, on_match}]}
  neighbor: route_reflector_client, send_community, route_map_in/out, prefix_list_in/out,
            filter_list_in/out, soft_reconfig_in, maximum_prefix{limit, warning_only},
            default_originate, remove_private_as, allowas_in, weight, advertisement_interval,
            timers{keepalive, hold, connect}, ebgp_multihop, update_source, password,
            description, shutdown

Generated text is plain FRR vtysh syntax valid for 8.x and 10.x.
"""

from __future__ import annotations

import ipaddress
import re

GLOBAL_KEYS = frozenset({
    "cluster_id", "confederation", "timers", "bestpath", "maximum_paths", "default_local_pref",
    "graceful_restart", "aggregates", "prefix_lists", "as_path_lists", "community_lists", "route_maps",
})
NEIGHBOR_KEYS = frozenset({
    "route_reflector_client", "send_community", "route_map_in", "route_map_out", "prefix_list_in",
    "prefix_list_out", "filter_list_in", "filter_list_out", "soft_reconfig_in", "maximum_prefix",
    "default_originate", "remove_private_as", "allowas_in", "weight", "advertisement_interval",
    "timers", "ebgp_multihop", "update_source", "password", "description", "shutdown",
})
_BESTPATH = {
    "always_compare_med": "bgp always-compare-med",
    "deterministic_med": "bgp deterministic-med",
    "as_path_multipath_relax": "bgp bestpath as-path multipath-relax",
    "compare_routerid": "bgp bestpath compare-routerid",
    "med_confed": "bgp bestpath med confed",
}
_ORIGINS = ("igp", "egp", "incomplete")
_SEND_COMM = ("standard", "both", "extended", "large", "all")
_NAME = re.compile(r"^[A-Za-z0-9_.:-]{1,64}$")
_COMM = re.compile(r"^(\d{1,5}|\d{1,10}):\d{1,5}$|^(internet|local-AS|no-advertise|no-export|additive|none)$")


def uses_extensions(b: dict) -> bool:
    if any(k in b for k in GLOBAL_KEYS):
        return True
    return any(isinstance(nb, dict) and any(k in nb for k in NEIGHBOR_KEYS) for nb in b.get("neighbors") or [])


def _asn(v, what):
    if isinstance(v, bool) or not isinstance(v, (int, str)) or not str(v).strip().isdigit() or not 1 <= int(v) <= 4294967295:
        raise ValueError(f"BGP {what}: noto'g'ri ASN {v!r}")
    return int(v)


def _int(v, what, lo, hi):
    if isinstance(v, bool) or not isinstance(v, (int, str)) or not str(v).strip().lstrip("-").isdigit() \
            or not lo <= int(v) <= hi:
        raise ValueError(f"BGP {what}: {lo}..{hi} oralig'ida butun son kerak: {v!r}")
    return int(v)


def _check_timers(ka, hd):
    """RFC 4271 §4.2: hold time is 0 or >= 3 s; keepalive must not exceed hold (FRR rejects ka > hold)."""
    if hd != 0 and (hd < 3 or ka > hd):
        raise ValueError(f"BGP timers: hold ({hd}) 0 yoki >=3 va keepalive ({ka}) dan kichik emas bo'lmasin (RFC 4271 4.2)")


def _name(v, what):
    if not isinstance(v, str) or not _NAME.match(v):
        raise ValueError(f"BGP {what}: noto'g'ri nom {v!r}")
    return v


def _action(v, what):
    if v not in ("permit", "deny"):
        raise ValueError(f"BGP {what}: action permit|deny bo'lsin: {v!r}")
    return v


def _comms(lst, what):
    if isinstance(lst, str):
        lst = lst.split()
    if not isinstance(lst, list) or not lst:
        raise ValueError(f"BGP {what}: community ro'yxati kerak")
    out = []
    for c in lst:
        c = str(c).strip()
        if not _COMM.match(c):
            raise ValueError(f"BGP {what}: noto'g'ri community {c!r} (AA:NN yoki no-export/no-advertise/local-AS/internet)")
        out.append(c)
    return out


def _regex(v, what):
    if not isinstance(v, str) or not v.strip() or "\n" in v:
        raise ValueError(f"BGP {what}: regex bo'sh yoki noto'g'ri: {v!r}")
    return v.strip()


# ───────────────────────── policy objects (global, rendered before `router bgp`) ─────────────────────────

def _prefix_lists(pl) -> list[str]:
    out = []
    for name, entries in (pl or {}).items():
        _name(name, "prefix-list nomi")
        if not isinstance(entries, list) or not entries:
            raise ValueError(f"BGP prefix-list {name}: yozuvlar ro'yxati kerak")
        for i, e in enumerate(entries):
            seq = _int(e.get("seq", (i + 1) * 10), f"prefix-list {name} seq", 1, 4294967295)
            try:
                pn = ipaddress.ip_network(str(e.get("prefix")), strict=False)
            except ValueError as exc:
                raise ValueError(f"BGP prefix-list {name}: noto'g'ri prefiks {e.get('prefix')!r}") from exc
            maxlen = 32 if pn.version == 4 else 128
            s = f"{'ip' if pn.version == 4 else 'ipv6'} prefix-list {name} seq {seq} {_action(e.get('action'), 'prefix-list ' + name)} {pn}"
            ge = le = None
            if e.get("ge") is not None:
                ge = _int(e["ge"], f"prefix-list {name} ge", pn.prefixlen, maxlen)
                s += f" ge {ge}"
            if e.get("le") is not None:
                le = _int(e["le"], f"prefix-list {name} le", pn.prefixlen, maxlen)
                s += f" le {le}"
            if ge is not None and le is not None and ge > le:
                raise ValueError(f"BGP prefix-list {name}: ge > le")
            out.append(s)
    return out


def _as_path_lists(al) -> list[str]:
    out = []
    for name, entries in (al or {}).items():
        _name(name, "as-path access-list nomi")
        for e in entries or []:
            out.append(f"bgp as-path access-list {name} {_action(e.get('action'), 'as-path ' + name)} "
                       f"{_regex(e.get('regex'), 'as-path ' + name)}")
        if not entries:
            raise ValueError(f"BGP as-path access-list {name}: yozuvlar kerak")
    return out


def _community_lists(cl) -> list[str]:
    out = []
    for name, entries in (cl or {}).items():
        _name(name, "community-list nomi")
        if not entries:
            raise ValueError(f"BGP community-list {name}: yozuvlar kerak")
        for e in entries:
            typ = e.get("type", "standard")
            if typ not in ("standard", "expanded"):
                raise ValueError(f"BGP community-list {name}: type standard|expanded")
            act = _action(e.get("action"), "community-list " + name)
            if typ == "expanded":
                out.append(f"bgp community-list expanded {name} {act} {_regex(e.get('regex'), 'community-list ' + name)}")
            else:
                out.append(f"bgp community-list standard {name} {act} {' '.join(_comms(e.get('communities'), 'community-list ' + name))}")
    return out


def _route_maps(rm, known) -> list[str]:
    out = []
    for name, stanzas in (rm or {}).items():
        _name(name, "route-map nomi")
        if not isinstance(stanzas, list) or not stanzas:
            raise ValueError(f"BGP route-map {name}: stanzalar ro'yxati kerak")
        for i, st in enumerate(stanzas):
            seq = _int(st.get("seq", (i + 1) * 10), f"route-map {name} seq", 1, 65535)
            out.append(f"route-map {name} {_action(st.get('action', 'permit'), 'route-map ' + name)} {seq}")
            m = st.get("match") or {}
            if "prefix_list" in m:
                pn = _name(m["prefix_list"], "match prefix-list")
                if pn not in known["prefix"]:
                    raise ValueError(f"BGP route-map {name}: prefix-list {pn!r} aniqlanmagan")
                out.append(f" match ip address prefix-list {pn}")
            if "as_path" in m:
                an = _name(m["as_path"], "match as-path")
                if an not in known["aspath"]:
                    raise ValueError(f"BGP route-map {name}: as-path list {an!r} aniqlanmagan")
                out.append(f" match as-path {an}")
            if "community" in m:
                cn = _name(m["community"], "match community")
                if cn not in known["comm"]:
                    raise ValueError(f"BGP route-map {name}: community-list {cn!r} aniqlanmagan")
                out.append(f" match community {cn}")
            if "metric" in m:
                out.append(f" match metric {_int(m['metric'], 'match metric', 0, 4294967295)}")
            if "next_hop" in m:
                out.append(f" match ip next-hop address {ipaddress.IPv4Address(str(m['next_hop']))}")
            s = st.get("set") or {}
            if "local_pref" in s:
                out.append(f" set local-preference {_int(s['local_pref'], 'set local-preference', 0, 4294967295)}")
            if "metric" in s:
                out.append(f" set metric {_int(s['metric'], 'set metric (MED)', 0, 4294967295)}")
            if "weight" in s:
                out.append(f" set weight {_int(s['weight'], 'set weight', 0, 4294967295)}")
            if "as_path_prepend" in s:
                pp = s["as_path_prepend"]
                pp = pp.split() if isinstance(pp, str) else pp
                if not isinstance(pp, list) or not pp:
                    raise ValueError(f"BGP route-map {name}: as_path_prepend ro'yxat kerak")
                out.append(" set as-path prepend " + " ".join(str(_asn(x, "as_path_prepend")) for x in pp))
            if "community" in s:
                add = " additive" if s.get("community_additive") else ""
                out.append(f" set community {' '.join(_comms(s['community'], 'set community'))}{add}")
            if "comm_delete" in s:
                cn = _name(s["comm_delete"], "set comm-list delete")
                if cn not in known["comm"]:
                    raise ValueError(f"BGP route-map {name}: community-list {cn!r} aniqlanmagan")
                out.append(f" set comm-list {cn} delete")
            if "next_hop" in s:
                out.append(f" set ip next-hop {ipaddress.IPv4Address(str(s['next_hop']))}")
            if "origin" in s:
                if s["origin"] not in _ORIGINS:
                    raise ValueError(f"BGP route-map {name}: origin {_ORIGINS}")
                out.append(f" set origin {s['origin']}")
            if st.get("on_match") == "next":
                out.append(" on-match next")
            out.append("exit")
    return out


# ───────────────────────── router bgp extras ─────────────────────────

def _neighbor_extras(b, rmaps, plists, alists):
    strict = bool(rmaps or plists or alists)   # policy objects defined in this config -> references must resolve
    nbs = {str(nb["ip"]): nb for nb in b.get("neighbors") or [] if isinstance(nb, dict) and nb.get("ip")}
    router, af = [], []
    for ip, nb in nbs.items():
        if not any(k in nb for k in NEIGHBOR_KEYS):
            continue
        if nb.get("description"):
            d = str(nb["description"])
            if "\n" in d:
                raise ValueError("BGP neighbor description bir qatorli bo'lsin")
            router.append(f" neighbor {ip} description {d}")
        if nb.get("password"):
            router.append(f" neighbor {ip} password {nb['password']}")
        if nb.get("update_source"):
            router.append(f" neighbor {ip} update-source {_name(str(nb['update_source']), 'update_source')}")
        if nb.get("ebgp_multihop") is not None:
            router.append(f" neighbor {ip} ebgp-multihop {_int(nb['ebgp_multihop'], 'ebgp_multihop', 1, 255)}")
        t = nb.get("timers")
        if t:
            if "keepalive" in t or "hold" in t:
                ka = _int(t.get("keepalive", 60), "timers keepalive", 0, 65535)
                hd = _int(t.get("hold", 180), "timers hold", 0, 65535)
                _check_timers(ka, hd)
                router.append(f" neighbor {ip} timers {ka} {hd}")
            if "connect" in t:
                router.append(f" neighbor {ip} timers connect {_int(t['connect'], 'timers connect', 1, 65535)}")
        if nb.get("advertisement_interval") is not None:
            router.append(f" neighbor {ip} advertisement-interval {_int(nb['advertisement_interval'], 'advertisement_interval', 0, 600)}")
        if nb.get("shutdown"):
            router.append(f" neighbor {ip} shutdown")
        v6 = ipaddress.ip_address(ip).version == 6
        if v6:
            continue                     # address-family bo'lagi faqat IPv4 unicast uchun
        if nb.get("route_reflector_client"):
            af.append(f"  neighbor {ip} route-reflector-client")
        if nb.get("send_community") not in (None, False):
            sc = nb["send_community"]
            sc = "standard" if sc is True else sc
            if sc not in _SEND_COMM:
                raise ValueError(f"BGP send_community: {_SEND_COMM}")
            af.append(f"  neighbor {ip} send-community" + ("" if sc == "standard" else f" {sc}"))
        for key, cmd, known, what in (("route_map", "route-map", rmaps, "route-map"),
                                      ("prefix_list", "prefix-list", plists, "prefix-list"),
                                      ("filter_list", "filter-list", alists, "as-path list")):
            for d in ("in", "out"):
                v = nb.get(f"{key}_{d}")
                if v:
                    v = _name(v, f"{key}_{d}")
                    if v not in known:
                        if strict:
                            raise ValueError(f"BGP neighbor {ip}: {what} {v!r} aniqlanmagan")
                        continue     # legacy descriptive name (city topologies): nothing defined -> nothing rendered
                    af.append(f"  neighbor {ip} {cmd} {v} {d}")
        if nb.get("soft_reconfig_in"):
            af.append(f"  neighbor {ip} soft-reconfiguration inbound")
        mp = nb.get("maximum_prefix")
        if mp:
            lim = _int(mp.get("limit") if isinstance(mp, dict) else mp, "maximum_prefix", 1, 4294967295)
            af.append(f"  neighbor {ip} maximum-prefix {lim}" + (" warning-only" if isinstance(mp, dict) and mp.get("warning_only") else ""))
        if nb.get("default_originate"):
            af.append(f"  neighbor {ip} default-originate")
        if nb.get("remove_private_as"):
            af.append(f"  neighbor {ip} remove-private-AS")
        if nb.get("allowas_in") is not None:
            af.append(f"  neighbor {ip} allowas-in {_int(nb['allowas_in'], 'allowas_in', 1, 10)}")
        if nb.get("weight") is not None:
            af.append(f"  neighbor {ip} weight {_int(nb['weight'], 'weight', 0, 65535)}")
    unknown = {str(k) for nb in b.get("neighbors") or [] for k in (nb if isinstance(nb, dict) else {})
               if k.endswith(("_in", "_out")) and k not in NEIGHBOR_KEYS}
    if unknown:
        raise ValueError(f"BGP neighbor noma'lum kalitlar: {sorted(unknown)}")
    return router, af


def _global_extras(b):
    router = []
    if b.get("cluster_id") is not None:
        cid = str(b["cluster_id"])
        try:
            ipaddress.IPv4Address(cid)
        except ValueError:
            _int(cid, "cluster_id", 1, 4294967295)
        router.append(f" bgp cluster-id {cid}")
    if b.get("timers"):
        t = b["timers"]
        ka = _int(t.get("keepalive", 60), "timers keepalive", 0, 65535)
        hd = _int(t.get("hold", 180), "timers hold", 0, 65535)
        _check_timers(ka, hd)
        router.append(f" timers bgp {ka} {hd}")
    for k, line in _BESTPATH.items():
        if (b.get("bestpath") or {}).get(k):
            router.append(f" {line}")
    if b.get("default_local_pref") is not None:
        router.append(f" bgp default local-preference {_int(b['default_local_pref'], 'default_local_pref', 0, 4294967295)}")
    if b.get("graceful_restart"):
        router.append(" bgp graceful-restart")
    return router


def _af_global(b):
    af = []
    mp = b.get("maximum_paths") or {}
    if "ebgp" in mp:
        af.append(f"  maximum-paths {_int(mp['ebgp'], 'maximum_paths.ebgp', 1, 256)}")
    if "ibgp" in mp:
        af.append(f"  maximum-paths ibgp {_int(mp['ibgp'], 'maximum_paths.ibgp', 1, 256)}")
    for a in b.get("aggregates") or []:
        pn = ipaddress.ip_network(str(a.get("prefix")), strict=False)
        if pn.version != 4:
            raise ValueError("BGP aggregates: faqat IPv4")
        af.append(f"  aggregate-address {pn}" + (" as-set" if a.get("as_set") else "")
                  + (" summary-only" if a.get("summary_only") else ""))
    return af


def confederation_lines(b):
    c = b.get("confederation")
    if not c:
        return []
    ident = _asn(c.get("identifier"), "confederation identifier")
    lines = [f" bgp confederation identifier {ident}"]
    peers = [str(_asn(p, "confederation peer")) for p in c.get("peers") or []]
    if peers:
        lines.append(f" bgp confederation peers {' '.join(peers)}")
    return lines


def render(b: dict) -> tuple[str, str]:
    """-> (pre, post): `pre` goes before the base `router bgp` block (policy objects, confederation),
    `post` after it (neighbor / address-family extras). Raises ValueError on bad input."""
    if not uses_extensions(b):
        return "", ""
    asn = _asn(b["asn"], "ASN")
    pl, al, cl = _prefix_lists(b.get("prefix_lists")), _as_path_lists(b.get("as_path_lists")), _community_lists(b.get("community_lists"))
    known = {"prefix": set(b.get("prefix_lists") or {}), "aspath": set(b.get("as_path_lists") or {}),
             "comm": set(b.get("community_lists") or {})}
    rm = _route_maps(b.get("route_maps"), known)
    nb_router, nb_af = _neighbor_extras(b, set(b.get("route_maps") or {}), known["prefix"], known["aspath"])
    conf = confederation_lines(b)
    pre = list(pl) + al + cl + rm
    if conf:
        pre += [f"router bgp {asn}"] + conf + ["exit"]
    router = _global_extras(b) + nb_router
    af = nb_af + _af_global(b)
    post = []
    if router or af:
        post.append(f"router bgp {asn}")
        post += router
        if af:
            post.append(" address-family ipv4 unicast")
            post += af
            post.append(" exit-address-family")
        post += ["exit", ""]
    return ("\n".join(pre) + "\n" if pre else ""), "\n".join(post)


def wrap(b: dict, base: str) -> str:
    pre, post = render(b)
    return pre + base + post if (pre or post) else base


def validate(b: dict) -> list[str]:
    """Project-validation hook: returns error strings instead of raising."""
    try:
        render(b)
    except (ValueError, TypeError, AttributeError, KeyError, ipaddress.AddressValueError) as exc:
        return [str(exc)]
    errs = []
    known = {str(nb.get("ip")) for nb in b.get("neighbors") or [] if isinstance(nb, dict)}
    return errs if known or not uses_extensions(b) else ["BGP policy kalitlari bor, lekin neighbors bo'sh"]
