"""Wireshark and libpcap binary file format exporter.

RFC 10218 / Libpcap file format:
- Global 24-byte header:
    magic (4B): 0xa1b2c3d4 (microsecond timestamps)
    version_major (2B): 2
    version_minor (2B): 4
    thiszone (4B): 0
    sigfigs (4B): 0
    snaplen (4B): 65535
    network (4B): 1 (LINKTYPE_ETHERNET)
- Per-packet 16-byte header:
    ts_sec (4B)
    ts_usec (4B)
    incl_len (4B)
    orig_len (4B)
    packet_data (incl_len bytes)

Enables full native packet capture downloads directly viewable in Wireshark,
tcpdump, and TShark.
"""

from __future__ import annotations

import io
import ipaddress
import struct
import time
from typing import Any, Dict, List, Optional, Union


PCAP_MAGIC_MICROSECONDS = 0xA1B2C3D4
PCAP_VERSION_MAJOR = 2
PCAP_VERSION_MINOR = 4
PCAP_SNAPLEN = 65535
LINKTYPE_ETHERNET = 1  # IEEE 802.3 Ethernet


def in_cksum(data: bytes) -> int:
    """Computes standard RFC 1071 Internet Checksum."""
    if len(data) % 2 == 1:
        data += b"\x00"
    checksum = 0
    for i in range(0, len(data), 2):
        w = (data[i] << 8) + data[i + 1]
        checksum += w
    while checksum >> 16:
        checksum = (checksum & 0xFFFF) + (checksum >> 16)
    return ~checksum & 0xFFFF


def mac_str_to_bytes(mac: str) -> bytes:
    """Converts '00:11:22:33:44:55' or '00-11-22-33-44-55' to 6 raw bytes."""
    clean = mac.replace(":", "").replace("-", "").replace(".", "")
    if len(clean) != 12:
        return b"\x00\x00\x00\x00\x00\x00"
    try:
        return bytes.fromhex(clean)
    except ValueError:
        return b"\x00\x00\x00\x00\x00\x00"


def synthesize_ethernet_frame(
    src_mac: str = "00:00:00:00:00:01",
    dst_mac: str = "00:00:00:00:00:02",
    ethertype: int = 0x0800,
    src_ip: str = "10.0.0.1",
    dst_ip: str = "10.0.0.2",
    proto: int = 6,  # 6 = TCP, 17 = UDP, 1 = ICMP
    sport: int = 12345,
    dport: int = 80,
    tcp_flags: int = 0x018,  # ACK + PSH
    seq: int = 1000,
    ack: int = 2000,
    payload: bytes = b"NetLab Telemetry Payload",
) -> bytes:
    """Synthesizes a valid, standards-compliant Ethernet + IPv4 + L4 packet frame."""
    smac = mac_str_to_bytes(src_mac)
    dmac = mac_str_to_bytes(dst_mac)
    eth_hdr = dmac + smac + struct.pack("!H", ethertype)

    # L4 payload synthesis
    if proto == 6:  # TCP
        tcp_hdr_len = 20
        win_size = 65535
        # TCP Header without checksum
        tcp_raw = struct.pack(
            "!HHIIBBHHH",
            sport,
            dport,
            seq,
            ack,
            (tcp_hdr_len // 4) << 4,
            tcp_flags,
            win_size,
            0,  # checksum placeholder
            0,  # urgent pointer
        )
        # TCP Pseudo Header for checksum
        try:
            s_ip_b = socket_inet_aton(src_ip)
            d_ip_b = socket_inet_aton(dst_ip)
        except Exception:
            s_ip_b = b"\x0a\x00\x00\x01"
            d_ip_b = b"\x0a\x00\x00\x02"
        pseudo = s_ip_b + d_ip_b + struct.pack("!BBH", 0, proto, tcp_hdr_len + len(payload))
        tcp_cksum = in_cksum(pseudo + tcp_raw + payload)
        l4_bytes = (
            tcp_raw[:16]
            + struct.pack("!H", tcp_cksum)
            + tcp_raw[18:]
            + payload
        )

    elif proto == 17:  # UDP
        udp_len = 8 + len(payload)
        udp_raw = struct.pack("!HHHH", sport, dport, udp_len, 0)
        try:
            s_ip_b = socket_inet_aton(src_ip)
            d_ip_b = socket_inet_aton(dst_ip)
        except Exception:
            s_ip_b = b"\x0a\x00\x00\x01"
            d_ip_b = b"\x0a\x00\x00\x02"
        pseudo = s_ip_b + d_ip_b + struct.pack("!BBH", 0, proto, udp_len)
        udp_cksum = in_cksum(pseudo + udp_raw + payload)
        if udp_cksum == 0:
            udp_cksum = 0xFFFF
        l4_bytes = struct.pack("!HHHH", sport, dport, udp_len, udp_cksum) + payload

    elif proto == 1:  # ICMP
        # Echo Request (type 8, code 0)
        icmp_type, icmp_code = 8, 0
        ident, icmp_seq = sport, dport
        icmp_raw = struct.pack("!BBHHH", icmp_type, icmp_code, 0, ident, icmp_seq) + payload
        cksum = in_cksum(icmp_raw)
        l4_bytes = struct.pack("!BBHHH", icmp_type, icmp_code, cksum, ident, icmp_seq) + payload

    else:
        l4_bytes = payload

    # IPv4 Header
    ip_ver_ihl = (4 << 4) | 5
    tos = 0
    total_len = 20 + len(l4_bytes)
    ident = 0x1234
    flags_frag = 0x4000  # Don't fragment
    ttl = 64
    try:
        s_ip_b = socket_inet_aton(src_ip)
        d_ip_b = socket_inet_aton(dst_ip)
    except Exception:
        s_ip_b = b"\x0a\x00\x00\x01"
        d_ip_b = b"\x0a\x00\x00\x02"

    ip_hdr_no_ck = struct.pack(
        "!BBHHHBBH4s4s",
        ip_ver_ihl,
        tos,
        total_len,
        ident,
        flags_frag,
        ttl,
        proto,
        0,
        s_ip_b,
        d_ip_b,
    )
    ip_cksum = in_cksum(ip_hdr_no_ck)
    ip_hdr = (
        ip_hdr_no_ck[:10]
        + struct.pack("!H", ip_cksum)
        + ip_hdr_no_ck[12:]
    )

    return eth_hdr + ip_hdr + l4_bytes


def socket_inet_aton(ip: str) -> bytes:
    """Safe pure Python IP to 4-byte packed conversion."""
    parts = [int(p) for p in ip.split(".")]
    if len(parts) != 4:
        raise ValueError(f"Invalid IPv4: {ip}")
    return bytes(parts)


class PCAPWriter:
    """Pure Python Libpcap writer with streaming and in-memory export support."""

    def __init__(self, output: Optional[Union[io.BytesIO, str]] = None, snaplen: int = PCAP_SNAPLEN):
        self.snaplen = snaplen
        if isinstance(output, str):
            self.file = open(output, "wb")
            self._close_needed = True
            self.buffer = None
        elif isinstance(output, io.BytesIO):
            self.file = output
            self._close_needed = False
            self.buffer = output
        else:
            self.buffer = io.BytesIO()
            self.file = self.buffer
            self._close_needed = False

        self._write_global_header()

    def _write_global_header(self) -> None:
        """Writes 24-byte PCAP file header."""
        hdr = struct.pack(
            "!IHHiIII",
            PCAP_MAGIC_MICROSECONDS,
            PCAP_VERSION_MAJOR,
            PCAP_VERSION_MINOR,
            0,  # thiszone
            0,  # sigfigs
            self.snaplen,
            LINKTYPE_ETHERNET,
        )
        self.file.write(hdr)

    def write_packet(self, packet_bytes: bytes, timestamp: Optional[float] = None) -> None:
        """Appends a single packet record."""
        ts = timestamp if timestamp is not None else time.time()
        ts_sec = int(ts)
        ts_usec = int((ts - ts_sec) * 1_000_000)

        orig_len = len(packet_bytes)
        incl_data = packet_bytes[: self.snaplen]
        incl_len = len(incl_data)

        record_hdr = struct.pack("!IIII", ts_sec, ts_usec, incl_len, orig_len)
        self.file.write(record_hdr)
        self.file.write(incl_data)

    def to_bytes(self) -> bytes:
        """Returns the serialized PCAP file bytes."""
        if self.buffer is not None:
            return self.buffer.getvalue()
        return b""

    def close(self) -> None:
        if self._close_needed and self.file:
            self.file.close()


def packet_dict_to_bytes(pkt: Dict[str, Any]) -> bytes:
    """Converts a NetLab packet dictionary or PDU object into raw Ethernet frame bytes."""
    # 1. If explicit raw_bytes exists
    if "raw_bytes" in pkt and isinstance(pkt["raw_bytes"], (bytes, bytearray)):
        return bytes(pkt["raw_bytes"])
    if "raw_hex" in pkt and isinstance(pkt["raw_hex"], str):
        try:
            return bytes.fromhex(pkt["raw_hex"].replace(" ", "").replace("\n", ""))
        except Exception:
            pass

    # 2. Extract layer metadata
    l2 = pkt.get("l2") or pkt.get("layers", {}).get("l2_ethernet", {})
    l3 = pkt.get("l3") or pkt.get("layers", {}).get("l3", {})
    l4 = pkt.get("l4") or pkt.get("layers", {}).get("l4", {})

    smac = l2.get("src_mac") or pkt.get("src_mac", "00:00:00:00:00:01")
    dmac = l2.get("dst_mac") or pkt.get("dst_mac", "00:00:00:00:00:02")
    sip = l3.get("src_ip") or pkt.get("src_ip", "10.0.0.1")
    dip = l3.get("dst_ip") or pkt.get("dst_ip", "10.0.0.2")
    proto_str = str(l4.get("proto") or pkt.get("proto", "TCP")).upper()

    proto_num = 6
    if "UDP" in proto_str or proto_str == "17":
        proto_num = 17
    elif "ICMP" in proto_str or proto_str == "1":
        proto_num = 1

    sport = int(l4.get("src_port") or pkt.get("sport", 10000))
    dport = int(l4.get("dst_port") or pkt.get("dport", 80))
    seq = int(l4.get("seq") or pkt.get("seq", 100))
    ack = int(l4.get("ack") or pkt.get("ack", 200))

    payload_text = pkt.get("payload") or pkt.get("summary") or "NetLab Captured Frame"
    if isinstance(payload_text, str):
        payload = payload_text.encode("utf-8")
    elif isinstance(payload_text, bytes):
        payload = payload_text
    else:
        payload = b""

    return synthesize_ethernet_frame(
        src_mac=smac,
        dst_mac=dmac,
        src_ip=sip,
        dst_ip=dip,
        proto=proto_num,
        sport=sport,
        dport=dport,
        seq=seq,
        ack=ack,
        payload=payload,
    )


def export_packets_to_pcap(packets: List[Any], filepath: Optional[str] = None) -> bytes:
    """Convenience helper: serializes a list of packets/dicts to PCAP format."""
    writer = PCAPWriter(filepath)
    for p in packets:
        ts = time.time()
        if isinstance(p, dict):
            ts = p.get("ts") or p.get("timestamp") or ts
            b = packet_dict_to_bytes(p)
        elif isinstance(p, bytes):
            b = p
        elif hasattr(p, "to_dict"):
            d = p.to_dict()
            ts = d.get("timestamp", ts)
            b = packet_dict_to_bytes(d)
        else:
            b = str(p).encode("utf-8")
        writer.write_packet(b, timestamp=ts)

    res = writer.to_bytes()
    writer.close()
    return res


def create_pcap_bytes(packets: List[Any]) -> bytes:
    """Creates binary PCAP bytes from a list of packets/dicts."""
    from lab.pcap_exporter import create_pcap_bytes as _cpb
    return _cpb(packets)


def export_link_pcap(project: Dict[str, Any], driver: Any = None, lid: str = "") -> bytes:
    """Exports a PCAP file containing frames for a specific topology link."""
    from lab.pcap_exporter import export_link_pcap as _elp
    return _elp(project, driver=driver, lid=lid)

