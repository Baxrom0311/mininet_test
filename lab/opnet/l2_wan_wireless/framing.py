"""Per-packet L2 framing overhead of WAN/LAN technologies (analytic, byte-exact where cited).

Each framing is {overhead (bytes/packet), cell_size, cell_overhead}. `wire_bytes(framing, L)` is the
number of bytes that actually occupy the line for an L-byte IP packet; `efficiency` = L / wire_bytes.
The same triple maps 1:1 onto `tc netem rate R packetoverhead cellsize celloverhead`.
"""
import math

FRAMINGS = {
    # Ethernet II: 14 hdr + 4 FCS + 8 preamble/SFD + 12 IFG (IEEE 802.3 cl.4)
    "ethernet": {"overhead": 38, "cell_size": 0, "cell_overhead": 0, "cite": "IEEE 802.3 (14+4+8+12)"},
    # PPP in HDLC-like framing (RFC 1662): flag1 addr1 ctl1 proto2 fcs2 flag1 = 8 (no byte stuffing)
    "ppp_hdlc": {"overhead": 8, "cell_size": 0, "cell_overhead": 0, "cite": "RFC 1661/1662"},
    # SLIP (RFC 1055): one END byte per packet (escaping ignored)
    "slip": {"overhead": 1, "cell_size": 0, "cell_overhead": 0, "cite": "RFC 1055"},
    # Frame Relay Q.922 + RFC 2427 NLPID: flag1 + addr2 + ctl/NLPID2 + fcs2 + flag1 = 8
    "frame_relay": {"overhead": 8, "cell_size": 0, "cell_overhead": 0, "cite": "ITU-T Q.922, RFC 2427"},
    # ATM AAL5 LLC/SNAP (RFC 2684): 8 LLC/SNAP + 8 AAL5 trailer, then 48B payload cells of 53B
    "atm_aal5": {"overhead": 16, "cell_size": 48, "cell_overhead": 5, "cite": "RFC 2684, ITU-T I.363.5"},
    # FDDI MAC: preamble 8 + FC1 + DA6 + SA6 + FCS4 + ED1 + FS1 + LLC/SNAP 8 = 35 (ANSI X3.139)
    "fddi": {"overhead": 35, "cell_size": 0, "cell_overhead": 0, "cite": "ANSI X3.139 + RFC 1042"},
    # Token Ring 802.5: SD1 AC1 FC1 DA6 SA6 FCS4 ED1 FS1 + LLC/SNAP 8 = 29 (token overhead not counted)
    "token_ring": {"overhead": 29, "cell_size": 0, "cell_overhead": 0, "cite": "IEEE 802.5 + RFC 1042"},
    # raw bit pipe (already-framed payload, no extra header)
    "none": {"overhead": 0, "cell_size": 0, "cell_overhead": 0, "cite": "n/a"},
}


def sonet_payload_factor(n):
    """SONET payload fraction of line rate (ITU-T G.707 / GR-253): STS-1 49.536/51.84; OC-3c+ 260/270."""
    return 49.536 / 51.84 if n == 1 else 260.0 / 270.0


def wire_bytes(framing, length):
    f = FRAMINGS[framing]
    n = length + f["overhead"]
    if f["cell_size"]:
        return math.ceil(n / f["cell_size"]) * (f["cell_size"] + f["cell_overhead"])
    return n


def efficiency(framing, length=1500):
    """IP-bytes / line-bytes for an L-byte IP packet (0 < e <= 1)."""
    if length <= 0:
        raise ValueError("length must be > 0")
    return length / wire_bytes(framing, length)
