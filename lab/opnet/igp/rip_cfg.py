"""RIP (v1/v2) extras and RIPng generator for FRR ripd / ripngd.

dev["config"]["rip"] additions (base: lab.drivers.mininet_driver.rip_frr_config)
  profile, version (1|2), default_information_originate, default_metric (1..16), distance (1..255),
  split_horizon ("simple"|"poisoned-reverse"|"disabled"),
  interfaces[IF]: send_version ("1"|"2"|"1 2"), receive_version, split_horizon
dev["config"]["ripng"]  (needs the ripngd daemon)
  profile, timers {update,timeout,garbage}, interfaces: [IF...], redistribute: [...],
  default_information_originate
OPNET "RIP Parameters / RIPng Parameters" statistics are in stats.py.
"""

from . import profiles

SPLIT = ("simple", "poisoned-reverse", "disabled")
VERSIONS = ("1", "2", "1 2")
REDIST = frozenset({"kernel", "connected", "static", "ospf6", "isis", "bgp", "table"})


def _int(val, name, lo, hi):
    if isinstance(val, bool) or not isinstance(val, (int, str)) or (
            isinstance(val, str) and not val.strip().isdigit()):
        raise ValueError(f"RIP {name} must be an integer: {val!r}")
    iv = int(val)
    if not lo <= iv <= hi:
        raise ValueError(f"RIP {name} must be {lo}..{hi}: {iv}")
    return iv


def _prof(cfg, proto="rip"):
    name = cfg.get("profile")
    return profiles.get(proto, name) if name else {}


def _split_lines(mode):
    if mode is None:
        return []
    if mode not in SPLIT:
        raise ValueError(f"RIP split_horizon must be one of {SPLIT}: {mode!r}")
    if mode == "simple":
        return [" ip split-horizon"]
    if mode == "poisoned-reverse":
        return [" ip split-horizon poisoned-reverse"]
    return [" no ip split-horizon"]


def _rip_router(rip):
    prof = _prof(rip)
    lines = []
    ver = rip.get("version", prof.get("version"))
    if ver is not None:
        if str(ver) not in ("1", "2"):
            raise ValueError(f"RIP version must be 1 or 2: {ver!r}")
        lines.append(f" version {ver}")
    if "timers" not in rip and prof:
        lines.append(f" timers basic {_int(prof['update'], 'update', 1, 32767)} "
                     f"{_int(prof['timeout'], 'timeout', 1, 32767)} {_int(prof['garbage'], 'garbage', 1, 32767)}")
    if rip.get("default_information_originate"):
        lines.append(" default-information originate")
    if rip.get("default_metric") is not None:
        lines.append(f" default-metric {_int(rip['default_metric'], 'default_metric', 1, 16)}")
    if rip.get("distance") is not None:
        lines.append(f" distance {_int(rip['distance'], 'distance', 1, 255)}")
    return lines


def _rip_iface(rip, ifn):
    o = (rip.get("interfaces") or {}).get(ifn) or {}
    if not isinstance(o, dict):
        raise ValueError(f"RIP interface {ifn} must be an object")
    prof = _prof(rip)
    lines = []
    for key, cmd in (("send_version", "send"), ("receive_version", "receive")):
        if o.get(key) is not None:
            if str(o[key]) not in VERSIONS:
                raise ValueError(f"RIP {key} must be one of {VERSIONS}: {o[key]!r}")
            lines.append(f" ip rip {cmd} version {o[key]}")
    lines += _split_lines(o.get("split_horizon", rip.get("split_horizon", prof.get("split_horizon"))))
    return lines


def validate_rip(rip):
    if not isinstance(rip, dict):
        return ["RIP config must be an object"]
    try:
        _prof(rip)
        _rip_router(rip)
        _split_lines(rip.get("split_horizon"))
        for ifn in (rip.get("interfaces") or {}):
            _rip_iface(rip, ifn)
    except (KeyError, ValueError) as exc:
        return [str(exc.args[0]) if isinstance(exc, KeyError) else str(exc)]
    return []


def rip_extra_config(dev):
    cfg = (dev or {}).get("config") or {}
    rip = cfg.get("rip") or {}
    if not rip:
        return ""
    out = []
    router = _rip_router(rip)
    if router:
        out += ["router rip", *router, "exit"]
    for ifn, ic in sorted((cfg.get("interfaces") or {}).items()):
        if not (ic or {}).get("ip"):
            continue
        body = _rip_iface(rip, ifn)
        if body:
            out += [f"interface {ifn}", *body, "exit"]
    return "\n".join(out) + "\n" if out else ""


# ───────────── RIPng ─────────────

def ripng_config(dev):
    """Full `router ripng` block. Empty string unless config.ripng is set and ripngd enabled."""
    cfg = (dev or {}).get("config") or {}
    rng = cfg.get("ripng")
    if rng is None or "ripngd" not in (cfg.get("daemons") or []):
        return ""
    if not isinstance(rng, dict):
        raise ValueError("RIPng config must be an object")
    prof = _prof(rng, "ripng")
    tm = {**{k: prof[k] for k in ("update", "timeout", "garbage") if k in prof}, **(rng.get("timers") or {})}
    lines = ["router ripng"]
    if tm:
        tm = {"update": 30, "timeout": 180, "garbage": 120, **tm}
        lines.append(f" timers basic {_int(tm['update'], 'update', 1, 32767)} "
                     f"{_int(tm['timeout'], 'timeout', 1, 32767)} {_int(tm['garbage'], 'garbage', 1, 32767)}")
    ifaces = rng.get("interfaces")
    if ifaces is None:
        ifaces = [i for i, ic in sorted((cfg.get("interfaces") or {}).items())
                  if str((ic or {}).get("ip", "")) and ":" in str((ic or {}).get("ip", ""))]
    for ifn in ifaces:
        if not isinstance(ifn, str) or not ifn.strip():
            raise ValueError(f"RIPng interface invalid: {ifn!r}")
        lines.append(f" network {ifn.strip()}")
    for r in rng.get("redistribute") or []:
        if str(r).split()[0] not in REDIST:
            raise ValueError(f"RIPng redistribute unknown protocol: {r!r}")
        lines.append(f" redistribute {' '.join(str(r).split())}")
    if rng.get("default_information_originate"):
        lines.append(" default-information originate")
    lines.append("exit")
    return "\n".join(lines) + "\n"


def validate_ripng(rng):
    if not isinstance(rng, dict):
        return ["RIPng config must be an object"]
    try:
        ripng_config({"config": {"ripng": rng, "daemons": ["ripngd"]}})
    except (KeyError, ValueError) as exc:
        return [str(exc.args[0]) if isinstance(exc, KeyError) else str(exc)]
    return []
