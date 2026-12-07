"""EIGRP via FRR eigrpd (IPv4 only; FRR eigrpd is community-maintained and IPv6/named-mode/
stub/summary features are partial -- see docs/opnet-study/port-igp.md).

dev["config"]["eigrp"]
  asn (1..65535, required), router_id, profile, k_values [k1..k5], variance, maximum_paths,
  networks: [prefix], passive_default, passive_interfaces: [IF], redistribute: [proto ...],
  interfaces[IF]: hello_interval, hold_time, bandwidth_kbps, delay_usec, summary_addresses [prefix]
Needs the "eigrpd" daemon. Syntax is identical on FRR 8.x and 10.x.
"""

import ipaddress

from . import profiles

REDIST = frozenset({"kernel", "connected", "static", "ospf", "isis", "bgp", "rip", "table"})


def _int(val, name, lo, hi):
    if isinstance(val, bool) or not isinstance(val, (int, str)) or (
            isinstance(val, str) and not val.strip().isdigit()):
        raise ValueError(f"EIGRP {name} must be an integer: {val!r}")
    iv = int(val)
    if not lo <= iv <= hi:
        raise ValueError(f"EIGRP {name} must be {lo}..{hi}: {iv}")
    return iv


def _k(values):
    if not isinstance(values, (list, tuple)) or len(values) != 5:
        raise ValueError("EIGRP k_values must be a list of 5 integers [K1..K5]")
    ks = [_int(v, f"K{i + 1}", 0, 255) for i, v in enumerate(values)]
    return ks


def _resolve(eigrp):
    prof = profiles.get("eigrp", eigrp["profile"]) if eigrp.get("profile") else {}
    return {**prof, **{k: v for k, v in eigrp.items() if v is not None}}


def validate(eigrp):
    if not isinstance(eigrp, dict):
        return ["EIGRP config must be an object"]
    if not eigrp:
        return ["EIGRP asn is required"]
    try:
        frr_config({"config": {"eigrp": eigrp, "daemons": ["eigrpd"],
                               "interfaces": {"eth0": {"ip": "10.255.255.1/30"}}}})
    except (KeyError, ValueError) as exc:
        return [str(exc.args[0]) if isinstance(exc, KeyError) else str(exc)]
    return []


def frr_config(dev):
    cfg = (dev or {}).get("config") or {}
    raw = cfg.get("eigrp")
    if not raw or "eigrpd" not in (cfg.get("daemons") or []):
        return ""
    if not isinstance(raw, dict):
        raise ValueError("EIGRP config must be an object")
    e = _resolve(raw)
    if "asn" not in e:
        raise ValueError("EIGRP asn is required")
    asn = _int(e["asn"], "asn", 1, 65535)
    lines = [f"router eigrp {asn}"]
    if e.get("router_id"):
        lines.append(f" eigrp router-id {ipaddress.IPv4Address(str(e['router_id']))}")
    if e.get("k_values") is not None:
        ks = _k(e["k_values"])
        lines.append(" metric weights 0 " + " ".join(map(str, ks)))
    if e.get("variance") is not None:
        lines.append(f" variance {_int(e['variance'], 'variance', 1, 128)}")
    if e.get("maximum_paths") is not None:
        lines.append(f" maximum-paths {_int(e['maximum_paths'], 'maximum_paths', 1, 32)}")
    seen = set()
    nets = e.get("networks")
    if nets is None:
        nets = []
        for _ifn, ic in sorted((cfg.get("interfaces") or {}).items()):
            ip = (ic or {}).get("ip")
            if ip and str(ip).lower() != "dhcp":
                try:
                    n = ipaddress.ip_interface(ip)
                    if n.version == 4:
                        nets.append(str(n.network))
                except ValueError:
                    pass
    for n in nets:
        try:
            p = str(ipaddress.IPv4Network(str(n), strict=False))
        except ValueError as exc:
            raise ValueError(f"EIGRP network invalid: {n!r}") from exc
        if p not in seen:
            seen.add(p)
            lines.append(f" network {p}")
    if e.get("passive_default"):
        lines.append(" passive-interface default")
    for pif in e.get("passive_interfaces") or []:
        if not isinstance(pif, str) or not pif.strip():
            raise ValueError(f"EIGRP passive interface invalid: {pif!r}")
        lines.append(f" passive-interface {pif.strip()}")
    for r in e.get("redistribute") or []:
        if str(r).split()[:1] and str(r).split()[0] not in REDIST:
            raise ValueError(f"EIGRP redistribute unknown protocol: {r!r}")
        lines.append(f" redistribute {' '.join(str(r).split())}")
    lines.append("exit")

    ifopts = e.get("interfaces") or {}
    for ifn, ic in sorted((cfg.get("interfaces") or {}).items()):
        if not (ic or {}).get("ip"):
            continue
        o = ifopts.get(ifn) or {}
        body = []
        hello = o.get("hello_interval", e.get("hello_interval"))
        hold = o.get("hold_time", e.get("hold_time"))
        if hello is not None:
            body.append(f" ip hello-interval eigrp {asn} {_int(hello, 'hello_interval', 1, 65535)}")
        if hold is not None:
            body.append(f" ip hold-time eigrp {asn} {_int(hold, 'hold_time', 1, 65535)}")
        if hello is not None and hold is not None and int(hold) < int(hello):
            raise ValueError(f"EIGRP hold_time ({hold}) must not be below hello_interval ({hello})")
        if o.get("bandwidth_kbps") is not None:
            body.append(f" bandwidth {_int(o['bandwidth_kbps'], 'bandwidth_kbps', 1, 10000000)}")
        if o.get("delay_usec") is not None:
            body.append(f" delay {_int(o['delay_usec'], 'delay_usec', 1, 16777215) // 10 or 1}")
        for s in o.get("summary_addresses") or []:
            try:
                body.append(f" ip summary-address eigrp {asn} {ipaddress.IPv4Network(str(s), strict=False)}")
            except ValueError as exc:
                raise ValueError(f"EIGRP summary address invalid: {s!r}") from exc
        if body:
            lines += [f"interface {ifn}", *body, "exit"]
    return "\n".join(lines) + "\n"
