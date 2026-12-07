"""Extended OSPFv2 attributes (OPNET "OSPF Parameters") rendered as FRR vtysh lines.

Extends lab/ospf.py (called from ``lab.ospf.frr_config``); it never repeats what that
generator already emits. Output re-enters ``router ospf`` / ``interface X`` blocks, which is
valid for `vtysh -f` and keeps working on FRR 8.x and 10.x (no version-specific syntax).

dev["config"]["ospf"] additions
  profile                      "opnet-default" | "frr-default" | "lab-fast" (see profiles.py)
  areas: {AREA: {type: normal|stub|totally-stub|nssa|totally-nssa, default_cost,
                 ranges: [{prefix, cost|not_advertise}], virtual_links: [ROUTER_ID]}}
  spf_throttle {delay_ms, initial_holdtime_ms, max_holdtime_ms}
  lsa_min_arrival_ms, refresh_timer, auto_cost_reference_bandwidth, default_metric,
  abr_type (cisco|ibm|shortcut|standard), rfc1583_compat,
  default_information {originate, always, metric, metric_type}
  interfaces[IF]: hello_interval, dead_interval, retransmit_interval, transmit_delay, cost,
                  priority, mtu_ignore, authentication (null|simple|message-digest),
                  auth_key, md5_keys {id: key}
Not expressible in FRR (documented in docs/opnet-study/port-igp.md): OPNET "Periodic" SPF
style, MIN_LS_INTERVAL, per-LSA-type flood pacing, NSSA external-route type translation knobs.
"""

import ipaddress

from . import profiles

AREA_TYPES = ("normal", "stub", "totally-stub", "nssa", "totally-nssa")
ABR_TYPES = ("cisco", "ibm", "shortcut", "standard")
AUTH_TYPES = ("null", "simple", "message-digest")


def _area_id(value):
    value = str(value)
    if "." in value:
        return int(ipaddress.IPv4Address(value))
    if not value.isdecimal() or not 0 <= int(value) <= 4294967295:
        raise ValueError(f"area must be 0..4294967295 or dotted IPv4: {value!r}")
    return int(value)


def _int(val, name, lo, hi):
    if isinstance(val, bool) or not isinstance(val, (int, str)) or (
            isinstance(val, str) and not val.strip().lstrip("+-").isdigit()):
        raise ValueError(f"ospf {name} must be an integer: {val!r}")
    iv = int(val)
    if not lo <= iv <= hi:
        raise ValueError(f"ospf {name} must be {lo}..{hi}: {iv}")
    return iv


def _profile(ospf):
    name = ospf.get("profile")
    try:
        return profiles.get("ospf", name) if name else {}
    except KeyError as exc:
        raise ValueError(exc.args[0]) from None


def effective_interface(ospf, ifname):
    """Per-interface timers: profile < interfaces[ifname]. Returns only keys that are set."""
    prof = _profile(ospf)
    iface = (ospf.get("interfaces") or {}).get(ifname) or {}
    out = {}
    for key in ("hello_interval", "dead_interval", "retransmit_interval", "transmit_delay", "priority"):
        if iface.get(key) is not None:
            out[key] = iface[key]
        elif key in prof:
            out[key] = prof[key]
    return out


def validate(ospf, interfaces=None):
    """Return a list of error strings (never raises)."""
    errors = []
    if ospf is None:
        return errors
    if not isinstance(ospf, dict):
        return ["ospf config must be an object"]
    try:
        _render_router(ospf)
    except ValueError as exc:
        errors.append(str(exc))
    for ifn in sorted(set((ospf.get("interfaces") or {})) | set(interfaces or {})):
        try:
            _render_interface(ospf, ifn)
        except ValueError as exc:
            errors.append(f"{ifn}: {exc}")
    return errors


def _render_areas(areas):
    if areas is None:
        return []
    if not isinstance(areas, dict):
        raise ValueError("ospf areas must be an object {area: {...}}")
    lines, vl_seen = [], set()
    for raw_id, spec in sorted(areas.items(), key=lambda kv: _area_id(kv[0])):
        aid = _area_id(raw_id)
        out_id = raw_id if "." in str(raw_id) else aid
        if isinstance(spec, (list, tuple)):
            continue  # legacy descriptive form {area: [prefixes]} (lab/geo): no FRR meaning, ignored
        spec = spec or {}
        if not isinstance(spec, dict):
            raise ValueError(f"ospf area {raw_id} must be an object")
        typ = spec.get("type", "normal")
        if typ not in AREA_TYPES:
            raise ValueError(f"ospf area {raw_id} type must be one of {AREA_TYPES}: {typ!r}")
        if aid == 0 and typ != "normal":
            raise ValueError("ospf backbone area 0 cannot be stub/NSSA")
        if typ in ("stub", "totally-stub"):
            lines.append(f" area {out_id} stub" + (" no-summary" if typ == "totally-stub" else ""))
        elif typ in ("nssa", "totally-nssa"):
            lines.append(f" area {out_id} nssa" + (" no-summary" if typ == "totally-nssa" else ""))
        if spec.get("default_cost") is not None:
            if typ == "normal":
                raise ValueError(f"ospf area {raw_id}: default_cost needs a stub/NSSA area")
            lines.append(f" area {out_id} default-cost {_int(spec['default_cost'], 'default_cost', 0, 16777215)}")
        for rng in spec.get("ranges") or []:
            if isinstance(rng, str):
                rng = {"prefix": rng}
            if not isinstance(rng, dict) or "prefix" not in rng:
                raise ValueError(f"ospf area {raw_id} range needs 'prefix': {rng!r}")
            try:
                pfx = ipaddress.IPv4Network(str(rng["prefix"]), strict=False)
            except ValueError as exc:
                raise ValueError(f"ospf area {raw_id} range prefix invalid: {rng['prefix']!r}") from exc
            tail = ""
            if rng.get("not_advertise"):
                tail = " not-advertise"
            elif rng.get("cost") is not None:
                tail = f" cost {_int(rng['cost'], 'range cost', 0, 16777215)}"
            lines.append(f" area {out_id} range {pfx}{tail}")
        for peer in spec.get("virtual_links") or []:
            if aid == 0 or typ != "normal":
                raise ValueError(f"ospf virtual link cannot transit area {raw_id} (backbone/stub/NSSA)")
            try:
                rid = str(ipaddress.IPv4Address(str(peer)))
            except ValueError as exc:
                raise ValueError(f"ospf virtual link peer router-id invalid: {peer!r}") from exc
            if (aid, rid) not in vl_seen:
                vl_seen.add((aid, rid))
                lines.append(f" area {out_id} virtual-link {rid}")
    return lines


def _render_router(ospf):
    prof = _profile(ospf)
    lines = []
    st = ospf.get("spf_throttle") or prof.get("spf_throttle")
    if st:
        d = _int(st.get("delay_ms", 0), "spf delay_ms", 0, 600000)
        i = _int(st.get("initial_holdtime_ms", 50), "spf initial_holdtime_ms", 0, 600000)
        m = _int(st.get("max_holdtime_ms", 5000), "spf max_holdtime_ms", 0, 600000)
        if m < i:
            raise ValueError("ospf spf max_holdtime_ms must be >= initial_holdtime_ms")
        lines.append(f" timers throttle spf {d} {i} {m}")
    lsa = ospf.get("lsa_min_arrival_ms", prof.get("lsa_min_arrival_ms"))
    if lsa is not None:
        lines.append(f" timers lsa min-arrival {_int(lsa, 'lsa_min_arrival_ms', 0, 5000)}")
    refresh = ospf.get("refresh_timer", prof.get("refresh_timer"))
    if refresh is not None:
        lines.append(f" refresh timer {_int(refresh, 'refresh_timer', 10, 1800)}")
    ref = ospf.get("auto_cost_reference_bandwidth", prof.get("auto_cost_reference_bandwidth"))
    if ref is not None:
        lines.append(f" auto-cost reference-bandwidth {_int(ref, 'auto_cost_reference_bandwidth', 1, 4294967)}")
    if ospf.get("default_metric") is not None:
        lines.append(f" default-metric {_int(ospf['default_metric'], 'default_metric', 0, 16777214)}")
    if ospf.get("abr_type") is not None:
        if ospf["abr_type"] not in ABR_TYPES:
            raise ValueError(f"ospf abr_type must be one of {ABR_TYPES}")
        lines.append(f" ospf abr-type {ospf['abr_type']}")
    if ospf.get("rfc1583_compat") is not None:
        lines.append(f" {'' if ospf['rfc1583_compat'] else 'no '}compatible rfc1583")
    di = ospf.get("default_information")
    if di:
        if not isinstance(di, dict):
            raise ValueError("ospf default_information must be an object")
        if di.get("originate"):
            parts = ["default-information originate"]
            if di.get("always"):
                parts.append("always")
            if di.get("metric") is not None:
                parts.append(f"metric {_int(di['metric'], 'default_information metric', 0, 16777214)}")
            if di.get("metric_type") is not None:
                parts.append(f"metric-type {_int(di['metric_type'], 'default_information metric_type', 1, 2)}")
            lines.append(" " + " ".join(parts))
    lines += _render_areas(ospf.get("areas"))
    return lines


def _render_interface(ospf, ifn):
    iface = (ospf.get("interfaces") or {}).get(ifn) or {}
    if not isinstance(iface, dict):
        raise ValueError("ospf interface settings must be an object")
    eff = effective_interface(ospf, ifn)
    lines = []
    hello = eff.get("hello_interval")
    dead = eff.get("dead_interval")
    if hello is not None:
        hello = _int(hello, "hello_interval", 1, 65535)
        lines.append(f" ip ospf hello-interval {hello}")
    if dead is not None:
        dead = _int(dead, "dead_interval", 1, 65535)
        lines.append(f" ip ospf dead-interval {dead}")
    if hello is not None and dead is not None and dead <= hello:
        raise ValueError(f"ospf dead_interval ({dead}) must exceed hello_interval ({hello})")
    if "retransmit_interval" in eff:
        lines.append(f" ip ospf retransmit-interval {_int(eff['retransmit_interval'], 'retransmit_interval', 1, 65535)}")
    if "transmit_delay" in eff:
        lines.append(f" ip ospf transmit-delay {_int(eff['transmit_delay'], 'transmit_delay', 1, 65535)}")
    if "priority" in eff and iface.get("priority") is None:
        lines.append(f" ip ospf priority {_int(eff['priority'], 'priority', 0, 255)}")
    if iface.get("mtu_ignore"):
        lines.append(" ip ospf mtu-ignore")
    auth = iface.get("authentication")
    if auth is not None:
        if auth not in AUTH_TYPES:
            raise ValueError(f"ospf authentication must be one of {AUTH_TYPES}: {auth!r}")
        if auth == "null":
            lines.append(" ip ospf authentication null")
        elif auth == "simple":
            key = str(iface.get("auth_key") or "")
            if not key or len(key) > 8 or " " in key:
                raise ValueError("ospf simple authentication needs auth_key (1..8 chars, no spaces)")
            lines += [" ip ospf authentication", f" ip ospf authentication-key {key}"]
        else:
            keys = iface.get("md5_keys") or {}
            if not keys:
                raise ValueError("ospf message-digest authentication needs md5_keys {id: key}")
            lines.append(" ip ospf authentication message-digest")
            for kid, key in sorted(keys.items(), key=lambda kv: int(kv[0])):
                key = str(key)
                if not key or len(key) > 16 or " " in key:
                    raise ValueError("ospf md5 key must be 1..16 chars, no spaces")
                lines.append(f" ip ospf message-digest-key {_int(kid, 'md5 key id', 1, 255)} md5 {key}")
    return lines


def extra_config(dev):
    """vtysh text for the extended attributes; empty string when nothing is configured."""
    cfg = (dev or {}).get("config") or {}
    ospf = cfg.get("ospf") or {}
    if not ospf:
        return ""
    router = _render_router(ospf)
    out = []
    if router:
        out += ["router ospf", *router, "!"]
    for ifn, ic in sorted((cfg.get("interfaces") or {}).items()):
        ip_str = (ic or {}).get("ip")
        if not ip_str or str(ip_str).lower() == "dhcp":
            continue
        try:
            if ipaddress.ip_interface(ip_str).version != 4:
                continue
        except ValueError:
            continue
        body = _render_interface(ospf, ifn)
        if body:
            out += [f"interface {ifn}", *body, "!"]
    return "\n".join(out) + "\n" if out else ""
