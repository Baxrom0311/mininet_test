"""NAT rules (iptables nat table) beyond the existing masquerade: SNAT (static / pool), DNAT port-forward.

config.nat = {"outside": "r1-eth2",                       # existing masquerade (lab/drivers/mininet_driver._nat_cmds)
              "rules": [{"type": "snat", "src": "10.0.0.0/24", "out": "r1-eth2", "to": "203.0.113.1[-203.0.113.9]"},
                        {"type": "dnat", "in": "r1-eth2", "proto": "tcp", "dport": 80, "to": "10.0.0.10:8080"}]}
Pure argv builder (shell=False); all fields validated.
"""
import ipaddress
import re

_IF_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,14}$")
NAT_CHAINS = {"snat": "POSTROUTING", "dnat": "PREROUTING"}


def _addr(s):
    try:
        return str(ipaddress.IPv4Address(s))
    except ValueError:
        raise ValueError(f"invalid IPv4 {s!r}")


def _to(rule):
    to = str(rule.get("to", ""))
    if rule["type"] == "snat":
        parts = to.split("-")
        if len(parts) == 2:
            a, b = _addr(parts[0]), _addr(parts[1])
            if int(ipaddress.IPv4Address(a)) > int(ipaddress.IPv4Address(b)):
                raise ValueError("SNAT pool start > end")
            return f"{a}-{b}"
        return _addr(to)
    host, _, port = to.partition(":")
    out = _addr(host)
    if port:
        if not port.isdigit() or not 1 <= int(port) <= 65535:
            raise ValueError(f"invalid port in to: {to!r}")
        out += f":{int(port)}"
    return out


def nat_argv(rules, table_flush=True):
    """-> list of argv lists. Flushes only NETLAB-tagged rules? iptables cannot tag cheaply, so flush PRE/POSTROUTING
    like the existing `_nat_cmds` does (documented: replaces the whole nat table of that router)."""
    argv = []
    if table_flush:
        argv += [["iptables", "-t", "nat", "-F", "PREROUTING"], ["iptables", "-t", "nat", "-F", "POSTROUTING"]]
    for r in rules or []:
        t = r.get("type")
        if t not in NAT_CHAINS:
            raise ValueError(f"nat type must be snat|dnat, got {t!r}")
        a = ["iptables", "-t", "nat", "-A", NAT_CHAINS[t]]
        proto = r.get("proto") or "any"
        if proto not in ("any", "tcp", "udp", "icmp"):
            raise ValueError(f"invalid proto {proto!r}")
        if proto != "any":
            a += ["-p", proto]
        for k, flag in (("src", "-s"), ("dst", "-d")):
            if r.get(k):
                a += [flag, str(ipaddress.ip_network(r[k], strict=False))]
        for k, flag in (("in", "-i"), ("out", "-o")):
            if r.get(k):
                if not _IF_RE.match(str(r[k])):
                    raise ValueError(f"invalid interface {r[k]!r}")
                a += [flag, r[k]]
        if r.get("dport") is not None:
            if proto not in ("tcp", "udp"):
                raise ValueError("dport needs proto tcp|udp")
            p = int(r["dport"])
            if not 1 <= p <= 65535:
                raise ValueError("dport 1..65535")
            a += ["--dport", str(p)]
        a += ["-j", "SNAT" if t == "snat" else "DNAT", "--to-source" if t == "snat" else "--to-destination", _to(r)]
        argv.append(a)
    return argv
