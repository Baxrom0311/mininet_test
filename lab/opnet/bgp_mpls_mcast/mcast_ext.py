"""OPNET IP-multicast parameters (IGMP, PIM-SM, MSDP, RP sets) -> FRR pimd vtysh lines.

Extension keys of `config.pim` (all optional; consumed by lab.mcast.frr_config_lines):
    mode            "sm" (default) | "ssm"    ("dm", "dvmrp", "mospf" -> rejected, see NOT_POSSIBLE)
    rps             [{"rp": "10.0.0.1", "group_range": "224.0.0.0/4"}]   extra static RPs (global `ip pim rp`)
    igmp            {version: 2|3, query_interval: s, query_max_response_time: ds,
                     last_member_query_count: n, last_member_query_interval: ds}
    static_joins    [{"interface": "r1-eth2", "group": "239.1.1.1", "source": "10.1.1.1"?}]
    join_syntax     "join" (FRR 8.x, default) | "join-group" (FRR >= 10)
    hello           {interval: s, holdtime: s}        per PIM interface
    dr_priority     int                                per PIM interface
    join_prune_interval, keep_alive_timer, register_suppress_time   (s, global)
    spt_switchover  "immediate" (default) | "never"   ("never" = stay on the RP tree, OPNET "RP tree only")
    ssm_ranges      ["232.0.0.0/8"]                    PIM-SSM ranges (via ip prefix-list + `ip pim ssm`)
    msdp_peers      [{"peer": "10.9.9.2", "source": "10.9.9.1"}]    anycast-RP / inter-domain RP sync
"""

from __future__ import annotations

import ipaddress

NOT_POSSIBLE = {
    "pim_dm": {
        "why": "FRR pimd implements PIM-SM/SSM only; there is no dense mode (RFC 3973 flood-and-prune).",
        "alternative": "PIM-SM with spt_switchover=immediate (source tree built on first packet) which gives "
                       "the same shortest-path distribution without flooding",
    },
    "dvmrp": {"why": "No DVMRP implementation in FRR or Linux (mrouted is out of tree).",
              "alternative": "PIM-SM"},
    "mospf": {
        "why": "MOSPF (RFC 1584 group-membership LSAs) was never implemented in FRR ospfd and is obsolete.",
        "alternative": "OSPF for unicast RPF + PIM-SM; lab.mcast keeps its shortest-path-tree demo model, "
                       "which is the tree MOSPF would compute (documented as analytic model)",
    },
    "cbt_bidir_pim": {"why": "FRR pimd supports no bidirectional PIM data plane.", "alternative": "PIM-SM"},
    "igmp_proxy_snooping_querier_on_l3": {
        "why": "OVS IGMP snooping is already supported on switches (config.igmp_snooping); IGMP proxy is not in FRR.",
        "alternative": "per-segment IGMP querier on the FRR router interface",
    },
}

_SM_ONLY = ("sm", "ssm")


def _int(v, what, lo, hi):
    if isinstance(v, bool) or not isinstance(v, (int, str)) or not str(v).strip().isdigit() or not lo <= int(v) <= hi:
        raise ValueError(f"PIM {what}: {lo}..{hi} oralig'ida butun son kerak: {v!r}")
    return int(v)


def _group(v, what, allow_ssm=True):
    try:
        g = ipaddress.IPv4Address(str(v))
    except ValueError as exc:
        raise ValueError(f"PIM {what}: noto'g'ri IPv4 {v!r}") from exc
    if not g.is_multicast or g in ipaddress.ip_network("224.0.0.0/24"):
        raise ValueError(f"PIM {what}: 224.0.1.0..239.255.255.255 multicast manzil kerak: {v!r}")
    return str(g)


def check_mode(pim: dict) -> None:
    mode = pim.get("mode", "sm")
    if mode in NOT_POSSIBLE:
        raise ValueError(f"PIM mode {mode!r} FRR'da yo'q: {NOT_POSSIBLE[mode]['why']} "
                         f"Alternativ: {NOT_POSSIBLE[mode]['alternative']}")
    if mode == "dm":
        raise ValueError(f"PIM mode 'dm' FRR'da yo'q: {NOT_POSSIBLE['pim_dm']['why']} "
                         f"Alternativ: {NOT_POSSIBLE['pim_dm']['alternative']}")
    if mode not in _SM_ONLY:
        raise ValueError(f"PIM mode noma'lum: {mode!r} (sm|ssm)")


def global_lines(pim: dict) -> list[str]:
    """Global-context vtysh lines (after `conf t`)."""
    check_mode(pim)
    out: list[str] = []
    for r in pim.get("rps") or []:
        rp = str(ipaddress.IPv4Address(str(r.get("rp"))))
        gr = str(ipaddress.ip_network(str(r.get("group_range", "224.0.0.0/4")), strict=False))
        out.append(f"ip pim rp {rp} {gr}")          # global syntax: valid on FRR 8.x and 10.x
    ranges = list(pim.get("ssm_ranges") or [])
    if pim.get("mode") == "ssm" and not ranges:
        ranges = ["232.0.0.0/8"]
    if ranges:
        for i, rg in enumerate(ranges):
            n = ipaddress.ip_network(str(rg), strict=False)
            if not n.is_multicast:
                raise ValueError(f"PIM ssm_ranges: multicast prefiks kerak: {rg!r}")
            out.append(f"ip prefix-list netlab-ssm seq {(i + 1) * 5} permit {n} le 32")
        out.append("ip pim ssm prefix-list netlab-ssm")
    if pim.get("join_prune_interval") is not None:
        out.append(f"ip pim join-prune-interval {_int(pim['join_prune_interval'], 'join_prune_interval', 1, 65535)}")
    if pim.get("keep_alive_timer") is not None:
        out.append(f"ip pim keep-alive-timer {_int(pim['keep_alive_timer'], 'keep_alive_timer', 31, 60000)}")
    if pim.get("register_suppress_time") is not None:
        out.append(f"ip pim register-suppress-time {_int(pim['register_suppress_time'], 'register_suppress_time', 5, 60000)}")
    sw = pim.get("spt_switchover", "immediate")
    if sw not in ("immediate", "never"):
        raise ValueError("PIM spt_switchover: immediate|never")
    if sw == "never":
        out.append("ip pim spt-switchover infinity-and-beyond")
    for m in pim.get("msdp_peers") or []:
        peer = str(ipaddress.IPv4Address(str(m.get("peer"))))
        src = str(ipaddress.IPv4Address(str(m.get("source"))))
        out.append(f"ip msdp peer {peer} source {src}")
    return out


def iface_lines(pim: dict, ifname: str) -> list[str]:
    """Interface-context lines for one PIM/IGMP interface (between `interface X` and `exit`)."""
    out: list[str] = []
    ig = pim.get("igmp") or {}
    if "version" in ig:
        out.append(f"ip igmp version {_int(ig['version'], 'igmp version', 2, 3)}")
    if "query_interval" in ig:
        out.append(f"ip igmp query-interval {_int(ig['query_interval'], 'igmp query_interval', 1, 1800)}")
    if "query_max_response_time" in ig:
        out.append(f"ip igmp query-max-response-time {_int(ig['query_max_response_time'], 'igmp query_max_response_time', 10, 250)}")
    if "last_member_query_count" in ig:
        out.append(f"ip igmp last-member-query-count {_int(ig['last_member_query_count'], 'igmp last_member_query_count', 1, 7)}")
    if "last_member_query_interval" in ig:
        out.append(f"ip igmp last-member-query-interval {_int(ig['last_member_query_interval'], 'igmp last_member_query_interval', 1, 255)}")
    h = pim.get("hello") or {}
    if "interval" in h:
        iv = _int(h["interval"], "hello interval", 1, 180)
        out.append(f"ip pim hello {iv}" + (f" {_int(h['holdtime'], 'hello holdtime', 1, 65535)}" if "holdtime" in h else ""))
    if pim.get("dr_priority") is not None:
        out.append(f"ip pim drpriority {_int(pim['dr_priority'], 'dr_priority', 0, 4294967295)}")
    syntax = pim.get("join_syntax", "join")
    if syntax not in ("join", "join-group"):
        raise ValueError("PIM join_syntax: join|join-group")
    for j in pim.get("static_joins") or []:
        if j.get("interface") != ifname:
            continue
        line = f"ip igmp {syntax} {_group(j.get('group'), 'static join group')}"
        if j.get("source"):
            line += f" {ipaddress.IPv4Address(str(j['source']))}"
        out.append(line)
    return out


def validate(pim: dict, iface_names=None) -> list[str]:
    try:
        global_lines(pim)
        for ifn in (iface_names or []):
            iface_lines(pim, ifn)
        for j in pim.get("static_joins") or []:
            _group(j.get("group"), "static join group")
    except (ValueError, TypeError, AttributeError) as exc:
        return [str(exc)]
    return []
