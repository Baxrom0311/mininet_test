"""OPNET-named IGP statistics computed from REAL packets and REAL vtysh output.

Everything is ``source: "measured"``: packets are counted from a tcpdump/pcap capture taken on
the Mininet interfaces (classic pcap, Ethernet or Linux-cooked), and per-type breakdowns follow
the protocol headers (OSPF type byte, EIGRP opcode, RIP command, IS-IS PDU type).  Nothing is
estimated or randomised.

Size basis (what "bits" means): the routing protocol's own PDU -- IP payload for OSPF/EIGRP/IGRP,
UDP payload for RIP/RIPng, 802.3 payload after LLC for IS-IS.  Directions use ``local_ips`` /
``local_macs`` (sent when the source is local); with neither the frames are reported as
``observed`` under the "Sent" name only when ``direction="sent"`` is forced.

``opnet_name_verified`` is True where the exact statistic name was read in the OPNET sources
(OSPF.*, OSPF Advanced.*, RIP.Traffic Sent (packets/sec)); other protocols use the same naming
scheme but their strings were not confirmed in this study.
"""

import json
import re
import struct
from collections import defaultdict

OSPF_KINDS = {1: "Hello", 2: "Database Description", 3: "Link State Request",
              4: "Link State Update", 5: "Link State Acknowledgement"}
EIGRP_KINDS = {1: "Update", 3: "Query", 4: "Reply", 5: "Hello", 10: "SIA Query", 11: "SIA Reply"}
RIP_KINDS = {1: "Request", 2: "Response"}
ISIS_KINDS = {15: "LAN Hello", 16: "LAN Hello", 17: "P2P Hello", 18: "Link State PDU",
              20: "Link State PDU", 24: "CSNP", 25: "CSNP", 26: "PSNP", 27: "PSNP"}
PROTOCOLS = ("OSPF", "RIP", "RIPng", "EIGRP", "ISIS", "IGRP")

BPF_FILTER = ("ip proto 89 or ip6 proto 89 or ip proto 88 or ip proto 9 or "
              "udp port 520 or udp port 521 or isis")


def tcpdump_cmd(ifname, seconds, path):
    """Shell command (run inside the router namespace) producing a pcap of IGP packets."""
    return f"timeout {int(seconds)} tcpdump -i {ifname} -nn -s 0 -U -w {path} '{BPF_FILTER}' 2>&1"


def capture(run, ifname, seconds, path):
    """Run tcpdump through ``run(cmd)->str`` and return the pcap bytes (real capture)."""
    run(tcpdump_cmd(ifname, seconds, path))
    with open(path, "rb") as fh:
        return fh.read()


# ───────────────────────── pcap / frame parsing ─────────────────────────

def read_pcap(data):
    """Yield (timestamp_seconds, linktype, frame_bytes) from a classic pcap byte string."""
    if len(data) < 24:
        raise ValueError("pcap too short")
    magic = data[:4]
    if magic in (b"\xd4\xc3\xb2\xa1", b"\x4d\x3c\xb2\xa1"):
        end, nano = "<", magic == b"\x4d\x3c\xb2\xa1"
    elif magic in (b"\xa1\xb2\xc3\xd4", b"\xa1\xb2\x3c\x4d"):
        end, nano = ">", magic == b"\xa1\xb2\x3c\x4d"
    else:
        raise ValueError("not a classic pcap file")
    linktype = struct.unpack(end + "I", data[20:24])[0]
    pos = 24
    while pos + 16 <= len(data):
        sec, frac, incl, _orig = struct.unpack(end + "IIII", data[pos:pos + 16])
        pos += 16
        frame = data[pos:pos + incl]
        pos += incl
        if len(frame) < incl:
            break
        yield sec + frac / (1e9 if nano else 1e6), linktype, frame


def _ip_str(raw):
    if len(raw) == 4:
        return ".".join(map(str, raw))
    return ":".join(f"{raw[i]:02x}{raw[i + 1]:02x}" for i in range(0, 16, 2))


def classify(frame, linktype=1):
    """Return {proto, kind, bits, src, dst, multicast} for an IGP frame, else None."""
    if linktype == 1:
        if len(frame) < 14:
            return None
        src_mac, ethertype, l3 = frame[6:12].hex(), struct.unpack("!H", frame[12:14])[0], 14
        if ethertype == 0x8100 and len(frame) >= 18:
            ethertype, l3 = struct.unpack("!H", frame[16:18])[0], 18
    elif linktype == 113:
        if len(frame) < 16:
            return None
        src_mac, ethertype, l3 = "", struct.unpack("!H", frame[14:16])[0], 16
        if ethertype == 0x0004:
            return _isis(frame[l3:], src_mac)
    else:
        return None
    if linktype == 1 and ethertype <= 1500:  # 802.3 length -> LLC (IS-IS)
        return _isis(frame[l3:l3 + ethertype], src_mac, ethertype)
    if ethertype == 0x0800:
        return _ipv4(frame[l3:])
    if ethertype == 0x86DD:
        return _ipv6(frame[l3:])
    return None


def _isis(llc, src_mac, length=None):
    if len(llc) < 8 or llc[:3] != b"\xfe\xfe\x03" or llc[3] != 0x83:
        return None
    pdu = llc[7] & 0x1F
    kind = ISIS_KINDS.get(pdu)
    if not kind:
        return None
    size = (length - 3) if length else len(llc) - 3
    return {"proto": "ISIS", "kind": kind, "bits": size * 8, "src": src_mac, "dst": "", "multicast": True}


def _ipv4(pkt):
    if len(pkt) < 20 or pkt[0] >> 4 != 4:
        return None
    ihl = (pkt[0] & 0x0F) * 4
    total = struct.unpack("!H", pkt[2:4])[0]
    proto, src, dst = pkt[9], _ip_str(pkt[12:16]), _ip_str(pkt[16:20])
    payload = pkt[ihl:total] if total >= ihl else pkt[ihl:]
    mc = 224 <= pkt[16] <= 239
    return _l4(proto, payload, src, dst, mc, v6=False)


def _ipv6(pkt):
    if len(pkt) < 40 or pkt[0] >> 4 != 6:
        return None
    plen, nh = struct.unpack("!H", pkt[4:6])[0], pkt[6]
    payload = pkt[40:40 + plen]
    return _l4(nh, payload, _ip_str(pkt[8:24]), _ip_str(pkt[24:40]), pkt[24] == 0xFF, v6=True)


def _l4(proto, payload, src, dst, mc, v6):
    base = {"src": src, "dst": dst, "multicast": mc}
    if proto == 89 and len(payload) >= 2:
        kind = OSPF_KINDS.get(payload[1])
        if kind:
            return {**base, "proto": "OSPF", "kind": kind, "bits": len(payload) * 8}
    elif proto == 88 and len(payload) >= 20:
        opcode = payload[1]
        kind = EIGRP_KINDS.get(opcode)
        if opcode == 5 and len(payload) == 20 and payload[12:16] != b"\0\0\0\0":
            kind = "Acknowledgement"
        if kind:
            return {**base, "proto": "EIGRP", "kind": kind, "bits": len(payload) * 8}
    elif proto == 9:
        return {**base, "proto": "IGRP", "kind": "Update", "bits": len(payload) * 8}
    elif proto == 17 and len(payload) >= 8:
        sport, dport = struct.unpack("!HH", payload[:4])
        body = payload[8:]
        port = {520: "RIP", 521: "RIPng"}.get(dport) or {520: "RIP", 521: "RIPng"}.get(sport)
        if port and body and (port == "RIPng") == v6:
            kind = RIP_KINDS.get(body[0])
            if kind:
                return {**base, "proto": port, "kind": kind, "bits": len(body) * 8}
    return None


# ───────────────────────── aggregation ─────────────────────────

def summarize(pcap_bytes, local_ips=(), local_macs=()):
    """Count packets/bits per (protocol, kind, direction, multicast)."""
    local_ips, local_macs = set(local_ips), {m.lower().replace(":", "") for m in local_macs}
    counts = defaultdict(lambda: [0, 0])
    first = last = None
    for ts, lt, frame in read_pcap(pcap_bytes):
        info = classify(frame, lt)
        if not info:
            continue
        first = ts if first is None else min(first, ts)
        last = ts if last is None else max(last, ts)
        sent = info["src"] in local_ips or info["src"] in local_macs
        direction = "sent" if sent else ("received" if (local_ips or local_macs) else "observed")
        key = (info["proto"], info["kind"], direction, info["multicast"])
        counts[key][0] += 1
        counts[key][1] += info["bits"]
    window = (last - first) if first is not None else 0.0
    return {"counts": {k: tuple(v) for k, v in counts.items()}, "capture_window_s": window}


_VERIFIED_PREFIX = ("OSPF.", "OSPF Advanced.", "RIP.Traffic Sent (packets/sec)")


def _stat(name, value, unit, basis):
    return {"name": name, "value": value, "unit": unit, "source": "measured",
            "opnet_name_verified": name.startswith(_VERIFIED_PREFIX), "basis": basis}


def opnet_statistics(summary, protocol, window_s=None):
    """OPNET-named statistic rows for ``protocol`` (see PROTOCOLS).

    Rates need a window: ``window_s`` or, if None, the capture span; with a zero window only
    counters ("... (packets)", "... (bits)") are returned -- never a made-up rate.
    """
    if protocol not in PROTOCOLS:
        raise ValueError(f"unknown protocol {protocol!r}; known: {PROTOCOLS}")
    window = window_s if window_s is not None else summary["capture_window_s"]
    rows = []
    tot = defaultdict(lambda: [0, 0])  # direction -> pkts, bits
    per = defaultdict(lambda: [0, 0])  # (name, direction) -> pkts,bits
    for (proto, kind, direction, mc), (pk, bits) in summary["counts"].items():
        if proto != protocol:
            continue
        tot[direction][0] += pk
        tot[direction][1] += bits
        label = kind
        if protocol == "OSPF" and kind in ("Link State Update", "Link State Acknowledgement"):
            label = f"{kind} ({'Multicast' if mc else 'Unicast'})"
        per[(label, direction)][0] += pk
        per[(label, direction)][1] += bits
    has = {d for d in tot} | {"sent", "received"}

    def emit(name, pk, bits):
        basis = {"packets": pk, "bits": bits, "window_s": window}
        rows.append(_stat(f"{name} (packets)", pk, "packets", basis))
        rows.append(_stat(f"{name} (bits)", bits, "bits", basis))
        if window and window > 0:
            rows.append(_stat(f"{name} (bits/sec)", bits / window, "bits/sec", basis))
            rows.append(_stat(f"{name} (packets/sec)", pk / window, "packets/sec", basis))

    for d in sorted(has):
        word = {"sent": "Sent", "received": "Received", "observed": "Observed"}[d]
        pk, bits = tot.get(d, (0, 0))
        emit(f"{protocol}.Traffic {word}", pk, bits)
    if protocol == "OSPF":
        pk, bits = tot.get("sent", (0, 0))
        emit("OSPF.Total OSPF Protocol Traffic Sent", pk, bits)
    adv = "OSPF Advanced" if protocol == "OSPF" else f"{protocol} Advanced"
    for (label, d), (pk, bits) in sorted(per.items()):
        word = {"sent": "Sent", "received": "Received", "observed": "Observed"}[d]
        emit(f"{adv}.{label} Traffic {word}", pk, bits)
    return rows


# ───────────────────────── vtysh output parsers ─────────────────────────

def _loads(text):
    if isinstance(text, (dict, list)):
        return text
    start = min([i for i in (text.find("{"), text.find("[")) if i >= 0] or [0])
    return json.loads(text[start:])


def ospf_neighbors(text):
    """`show ip ospf neighbor json` -> [{router_id, state, interface, address}]."""
    data = _loads(text)
    out = []
    for rid, entries in (data.get("neighbors") or {}).items():
        for e in entries if isinstance(entries, list) else [entries]:
            state = str(e.get("nbrState") or e.get("converged") or "")
            out.append({"router_id": rid, "state": state.split("/")[0],
                        "role": state.split("/")[1] if "/" in state else "",
                        "interface": e.get("ifaceName", ""), "address": e.get("ifaceAddress", e.get("address", ""))})
    return out


def ospf_interface_timers(text):
    """`show ip ospf interface json` -> {ifname: {...effective attributes...}} (seconds)."""
    data = _loads(text)
    out = {}
    for ifn, e in (data.get("interfaces") or data).items():
        if not isinstance(e, dict):
            continue
        row = {}
        hello = e.get("timerMsecs")
        for key, val in (("hello_interval", None if hello is None else hello / 1000),
                         ("dead_interval", e.get("timerDeadSecs", None if e.get("timerDeadMsecs") is None
                                                  else e["timerDeadMsecs"] / 1000)),
                         ("retransmit_interval", e.get("timerRetransmitSecs")),
                         ("transmit_delay", e.get("transmitDelaySecs")),
                         ("cost", e.get("cost")), ("priority", e.get("priority"))):
            if val is not None:
                row[key] = val
        out[ifn] = row
    return out


def verify_applied(expected, actual):
    """Compare configured vs reported attributes -> list of mismatch strings (empty = applied)."""
    bad = []
    for ifn, exp in expected.items():
        got = actual.get(ifn)
        if got is None:
            bad.append(f"{ifn}: interface not reported")
            continue
        for key, val in exp.items():
            if key in got and float(got[key]) != float(val):
                bad.append(f"{ifn}.{key}: configured {val}, FRR reports {got[key]}")
    return bad


def isis_neighbors(text):
    """`show isis neighbor json` -> [{system, interface, level, state}]."""
    data = _loads(text)
    out = []
    for area in data.get("areas") or []:
        for circ in area.get("circuits") or []:
            out.append({"system": circ.get("adj", ""), "interface": circ.get("interface", ""),
                        "level": circ.get("level"), "state": circ.get("state", "")})
    return out


_RIP_RE = {"update": r"Sending updates every (\d+) seconds",
           "timeout": r"Timeout after (\d+) seconds",
           "garbage": r"garbage collect after (\d+) seconds"}


def rip_timers(text):
    """`show ip rip status` -> {update, timeout, garbage} (only keys found)."""
    out = {}
    for key, rx in _RIP_RE.items():
        m = re.search(rx, text)
        if m:
            out[key] = int(m.group(1))
    return out


def eigrp_neighbors(text):
    """`show ip eigrp neighbors` -> [{address, interface}] (rows starting with an index)."""
    out = []
    for line in text.splitlines():
        m = re.match(r"\s*\d+\s+(\d+\.\d+\.\d+\.\d+)\s+(\S+)", line)
        if m:
            out.append({"address": m.group(1), "interface": m.group(2)})
    return out
