"""Tests for PCAP binary exporter and frame synthesizer."""

import io
import struct
import time
from lab.telemetry.pcap_exporter import (
    PCAPWriter,
    PCAP_MAGIC_MICROSECONDS,
    PCAP_VERSION_MAJOR,
    PCAP_VERSION_MINOR,
    LINKTYPE_ETHERNET,
    synthesize_ethernet_frame,
    export_packets_to_pcap,
    in_cksum,
    mac_str_to_bytes,
)


def test_mac_str_to_bytes():
    b = mac_str_to_bytes("00:11:22:33:44:55")
    assert b == b"\x00\x11\x22\x33\x44\x55"

    b_dash = mac_str_to_bytes("00-11-22-33-44-55")
    assert b_dash == b"\x00\x11\x22\x33\x44\x55"

    b_invalid = mac_str_to_bytes("invalid")
    assert b_invalid == b"\x00\x00\x00\x00\x00\x00"


def test_in_cksum():
    data = b"\x45\x00\x00\x3c\x1c\x46\x40\x00\x40\x06\x00\x00\xac\x10\x0a\x63\xac\x10\x0a\x0c"
    cksum = in_cksum(data)
    assert 0 <= cksum <= 0xFFFF


def test_synthesize_tcp_frame():
    frame = synthesize_ethernet_frame(
        src_mac="00:00:00:00:00:01",
        dst_mac="00:00:00:00:00:02",
        src_ip="192.168.1.10",
        dst_ip="192.168.1.1",
        proto=6,
        sport=45678,
        dport=80,
        seq=1000,
        ack=2000,
        payload=b"GET / HTTP/1.1\r\n\r\n",
    )
    # 14 (Ethernet) + 20 (IP) + 20 (TCP) + 18 (payload) = 72 bytes
    assert len(frame) == 72
    # Verify Ethernet Header
    dst_mac = frame[:6]
    src_mac = frame[6:12]
    ethertype = struct.unpack("!H", frame[12:14])[0]
    assert dst_mac == b"\x00\x00\x00\x00\x00\x02"
    assert src_mac == b"\x00\x00\x00\x00\x00\x01"
    assert ethertype == 0x0800  # IPv4

    # Verify IP Version/IHL
    assert frame[14] == 0x45
    # Verify Protocol is TCP (6)
    assert frame[23] == 6


def test_synthesize_udp_frame():
    frame = synthesize_ethernet_frame(
        src_ip="10.0.0.1",
        dst_ip="10.0.0.2",
        proto=17,
        sport=5004,
        dport=5004,
        payload=b"RTP Voice Data",
    )
    # 14 + 20 + 8 + 14 = 56 bytes
    assert len(frame) == 56
    # Protocol is UDP (17)
    assert frame[23] == 17


def test_synthesize_icmp_frame():
    frame = synthesize_ethernet_frame(
        proto=1,
        sport=1,
        dport=1,
        payload=b"ping data",
    )
    assert len(frame) >= 34
    assert frame[23] == 1  # ICMP


def test_pcap_writer_header_and_records():
    buf = io.BytesIO()
    writer = PCAPWriter(output=buf)

    f1 = synthesize_ethernet_frame(sport=1000, dport=80, payload=b"pkt1")
    f2 = synthesize_ethernet_frame(sport=2000, dport=80, payload=b"pkt2")

    writer.write_packet(f1, timestamp=1700000000.123456)
    writer.write_packet(f2, timestamp=1700000001.654321)

    raw_pcap = writer.to_bytes()
    writer.close()

    # Global header is 24 bytes
    assert len(raw_pcap) > 24
    magic, v_maj, v_min, tz, sig, snaplen, net = struct.unpack("!IHHiIII", raw_pcap[:24])
    assert magic == PCAP_MAGIC_MICROSECONDS
    assert v_maj == PCAP_VERSION_MAJOR
    assert v_min == PCAP_VERSION_MINOR
    assert snaplen == 65535
    assert net == LINKTYPE_ETHERNET

    # Packet 1 record header is 16 bytes at offset 24
    sec1, usec1, incl1, orig1 = struct.unpack("!IIII", raw_pcap[24:40])
    assert sec1 == 1700000000
    assert usec1 == 123456
    assert incl1 == len(f1)
    assert orig1 == len(f1)
    assert raw_pcap[40 : 40 + incl1] == f1


def test_export_packets_to_pcap():
    pkts = [
        {
            "ts": 1700000000.0,
            "src_ip": "10.1.1.1",
            "dst_ip": "10.2.2.2",
            "sport": 12345,
            "dport": 443,
            "proto": "TCP",
            "summary": "TLS ClientHello",
        },
        {
            "ts": 1700000000.1,
            "src_ip": "10.2.2.2",
            "dst_ip": "10.1.1.1",
            "sport": 443,
            "dport": 12345,
            "proto": "TCP",
            "summary": "TLS ServerHello",
        },
    ]
    pcap_bytes = export_packets_to_pcap(pkts)
    assert len(pcap_bytes) > 24
    # Check magic
    assert pcap_bytes[:4] == b"\xa1\xb2\xc3\xd4"


def test_pcap_api_endpoints():
    from fastapi.testclient import TestClient
    from lab.server import create_app

    app = create_app("demo", token="")
    client = TestClient(app)

    # 1. GET /api/telemetry/pcap/download
    res = client.get("/api/telemetry/pcap/download")
    assert res.status_code == 200
    assert res.headers["content-type"] == "application/vnd.tcpdump.pcap"
    assert "attachment" in res.headers["content-disposition"]
    data = res.content
    assert len(data) == 24  # No stream means an empty capture, not a fabricated HTTP frame.
    assert data[:4] == b"\xa1\xb2\xc3\xd4"

    # Simulate active telemetry stream
    from lab.telemetry import TCPInfoSample
    telemetry_manager = app.state.telemetry
    sample = TCPInfoSample(
        timestamp=time.time(),
        src_ip="10.0.1.1",
        src_port=10001,
        dst_ip="10.0.2.2",
        dst_port=80,
        snd_cwnd=32,
        snd_ssthresh=64,
        rtt_ms=15.2,
        rttvar_ms=2.1,
        retrans=0,
        bytes_acked=14600,
        delivery_rate_bps=10000000,
    )
    telemetry_manager.ingest_tcp_sample(sample)

    # Download with active stream
    res_stream = client.get("/api/telemetry/pcap/download")
    assert res_stream.status_code == 200
    assert len(res_stream.content) > 24
    assert res_stream.content[:4] == b"\xa1\xb2\xc3\xd4"

    # 2. POST /api/telemetry/pcap/export
    res2 = client.post(
        "/api/telemetry/pcap/export",
        json={
            "filename": "my_trace.pcap",
            "packets": [
                {
                    "src_ip": "172.16.0.1",
                    "dst_ip": "172.16.0.2",
                    "sport": 1234,
                    "dport": 80,
                    "proto": "TCP",
                    "payload": "Custom payload",
                }
            ],
        },
    )
    assert res2.status_code == 200
    assert "my_trace.pcap" in res2.headers["content-disposition"]
    data2 = res2.content
    assert len(data2) > 24
    assert data2[:4] == b"\xa1\xb2\xc3\xd4"

