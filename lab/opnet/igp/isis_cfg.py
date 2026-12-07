"""Extended IS-IS attributes appended to lab/isis.py's FRR config.

dev["config"]["isis"] additions
  profile                   profiles.py name (fills hello/LSP/SPF/CSNP timers)
  lsp_refresh_interval, max_lsp_lifetime, lsp_mtu, set_overload_bit
  interfaces[IF]: priority (0..127, DIS election), circuit_type, csnp_interval, psnp_interval,
                  hello_interval/hello_multiplier (per-interface override)
Base lab/isis.py already emits net / is-type / metric-style / lsp-gen / spf-interval, metric,
hello-interval / hello-multiplier and passive; this module only adds what is missing and
re-emits the profile timers (last statement wins in FRR).
"""

import ipaddress

from . import profiles

CIRCUIT_TYPES = ("level-1", "level-1-2", "level-2-only")


def _int(val, name, lo, hi):
    if isinstance(val, bool) or not isinstance(val, (int, str)) or (
            isinstance(val, str) and not val.strip().isdigit()):
        raise ValueError(f"IS-IS {name} must be an integer: {val!r}")
    iv = int(val)
    if not lo <= iv <= hi:
        raise ValueError(f"IS-IS {name} must be {lo}..{hi}: {iv}")
    return iv


def _prof(isis):
    name = isis.get("profile")
    return profiles.get("isis", name) if name else {}


def validate(isis):
    if not isinstance(isis, dict):
        return ["IS-IS config must be an object"]
    errors = []
    try:
        _prof(isis)
        _router(isis)
        for ifn in (isis.get("interfaces") or {}):
            _interface(isis, ifn)
    except (KeyError, ValueError) as exc:
        errors.append(str(exc.args[0]) if isinstance(exc, KeyError) else str(exc))
    return errors


def _router(isis):
    prof = _prof(isis)
    get = lambda k: isis.get(k, prof.get(k))  # noqa: E731
    lines = []
    if get("lsp_gen_interval") is not None:
        lines.append(f" lsp-gen-interval {_int(get('lsp_gen_interval'), 'lsp_gen_interval', 1, 120)}")
    if get("spf_interval") is not None:
        lines.append(f" spf-interval {_int(get('spf_interval'), 'spf_interval', 1, 120)}")
    if get("lsp_refresh_interval") is not None:
        lines.append(f" lsp-refresh-interval {_int(get('lsp_refresh_interval'), 'lsp_refresh_interval', 1, 65235)}")
    if get("max_lsp_lifetime") is not None:
        lines.append(f" max-lsp-lifetime {_int(get('max_lsp_lifetime'), 'max_lsp_lifetime', 350, 65535)}")
    if get("lsp_mtu") is not None:
        lines.append(f" lsp-mtu {_int(get('lsp_mtu'), 'lsp_mtu', 128, 4352)}")
    if isis.get("set_overload_bit"):
        lines.append(" set-overload-bit")
    lr, mx = get("lsp_refresh_interval"), get("max_lsp_lifetime")
    if lr is not None and mx is not None and int(lr) >= int(mx):
        raise ValueError("IS-IS lsp_refresh_interval must be smaller than max_lsp_lifetime")
    return lines


def _interface(isis, ifn):
    prof = _prof(isis)
    o = (isis.get("interfaces") or {}).get(ifn) or {}
    if not isinstance(o, dict):
        raise ValueError(f"IS-IS interface {ifn} must be an object")
    lines = []
    hello = o.get("hello_interval", isis.get("hello_interval", prof.get("hello_interval")))
    mult = o.get("hello_multiplier", isis.get("hello_multiplier", prof.get("hello_multiplier")))
    if hello is not None and (o.get("hello_interval") is not None or prof.get("hello_interval") is not None
                              and isis.get("hello_interval") is None):
        lines.append(f" isis hello-interval {_int(hello, 'hello_interval', 1, 600)}")
    if mult is not None and (o.get("hello_multiplier") is not None or prof.get("hello_multiplier") is not None
                             and isis.get("hello_multiplier") is None):
        lines.append(f" isis hello-multiplier {_int(mult, 'hello_multiplier', 2, 100)}")
    if o.get("priority") is not None:
        lines.append(f" isis priority {_int(o['priority'], 'priority', 0, 127)}")
    if o.get("circuit_type") is not None:
        if o["circuit_type"] not in CIRCUIT_TYPES:
            raise ValueError(f"IS-IS circuit_type must be one of {CIRCUIT_TYPES}")
        lines.append(f" isis circuit-type {o['circuit_type']}")
    csnp = o.get("csnp_interval", isis.get("csnp_interval", prof.get("csnp_interval")))
    if csnp is not None:
        lines.append(f" isis csnp-interval {_int(csnp, 'csnp_interval', 1, 600)}")
    psnp = o.get("psnp_interval", isis.get("psnp_interval", prof.get("psnp_interval")))
    if psnp is not None:
        lines.append(f" isis psnp-interval {_int(psnp, 'psnp_interval', 1, 120)}")
    return lines


def extra_config(dev):
    cfg = (dev or {}).get("config") or {}
    isis = cfg.get("isis") or {}
    if not isis or "isisd" not in (cfg.get("daemons") or []):
        return ""
    tag = str(isis.get("tag", "CORE"))
    out = []
    router = _router(isis)
    if router:
        out += [f"router isis {tag}", *router, "exit"]
    for ifn, ic in sorted((cfg.get("interfaces") or {}).items()):
        try:
            ok = bool((ic or {}).get("ip")) and ipaddress.ip_interface(ic["ip"])
        except ValueError:
            ok = False
        if not ok:
            continue
        body = _interface(isis, ifn)
        if body:
            out += [f"interface {ifn}", *body, "exit"]
    return "\n".join(out) + "\n" if out else ""
