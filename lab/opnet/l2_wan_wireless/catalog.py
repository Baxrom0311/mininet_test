"""OPNET link-model catalog (names as in OPNET `links/` + `ethernet/` palettes) with exact rates.

Sources: OPNET std models `ppp_adv`, `PPP_DS0..` `.lk.d` derived links, `10BaseT_adv`,
`100BaseT_adv`, `1000BaseX_adv`, `10Gbps_Ethernet_adv` (docs/opnet-study/03-*.md); line rates are
the standard telecom rates (DS0 64 kbit/s, DS1 1.544, DS3 44.736, E1 2.048, E3 34.368, STS-1 51.84).

`mode`:
  native                - Linux/OVS does it natively; veth + tc rate (+ netem) is the real thing.
  emulated-technology   - Linux has no such L2; rate/delay/loss/framing emulated with tc/netem.
  parameterised-profile - wireless/access tech reduced to nominal rate/delay; NOT a PHY model.
"""


def _L(family, rate_bps, framing, mode="emulated-technology", duplex="full", note="", **kw):
    d = {"family": family, "rate_bps": int(rate_bps), "framing": framing, "mode": mode,
         "duplex": duplex, "note": note, "sonet_n": 0, "ber": 0.0, "delay_ms": 0.0}
    d.update(kw)
    return d


_P = "parameterised-profile"

LINK_TYPES = {
    # ---- Ethernet (native) ----
    "10BaseT": _L("ethernet", 10_000_000, "ethernet", "native", note="duplex=half gives analytic CSMA/CD stats"),
    "100BaseT": _L("ethernet", 100_000_000, "ethernet", "native"),
    "1000BaseX": _L("ethernet", 1_000_000_000, "ethernet", "native"),
    "10Gbps_Ethernet": _L("ethernet", 10_000_000_000, "ethernet", "native"),
    # ---- PPP serial / PDH ----
    "PPP_DS0": _L("ppp", 64_000, "ppp_hdlc"),
    "PPP_DS1": _L("ppp", 1_544_000, "ppp_hdlc"),
    "PPP_DS3": _L("ppp", 44_736_000, "ppp_hdlc"),
    "PPP_E1": _L("ppp", 2_048_000, "ppp_hdlc"),
    "PPP_E3": _L("ppp", 34_368_000, "ppp_hdlc"),
    "PPP_28K": _L("ppp", 28_800, "ppp_hdlc", note="V.34 modem nominal"),
    "PPP_33K": _L("ppp", 33_600, "ppp_hdlc", note="V.34bis modem nominal"),
    "PPP_56K": _L("ppp", 56_000, "ppp_hdlc", note="V.90 modem nominal (downstream)"),
    "T1": _L("pdh", 1_544_000, "ppp_hdlc"),
    "T3": _L("pdh", 44_736_000, "ppp_hdlc"),
    # ---- PPP over SONET (POS, RFC 2615) ----
    "PPP_SONET_OC1": _L("sonet", 51_840_000, "ppp_hdlc", sonet_n=1),
    "PPP_SONET_OC3": _L("sonet", 155_520_000, "ppp_hdlc", sonet_n=3),
    "PPP_SONET_OC12": _L("sonet", 622_080_000, "ppp_hdlc", sonet_n=12),
    "PPP_SONET_OC24": _L("sonet", 1_244_160_000, "ppp_hdlc", sonet_n=24),
    "PPP_SONET_OC48": _L("sonet", 2_488_320_000, "ppp_hdlc", sonet_n=48),
    "PPP_SONET_OC192": _L("sonet", 9_953_280_000, "ppp_hdlc", sonet_n=192),
    # ---- other WAN / legacy LAN ----
    "SLIP_28K": _L("slip", 28_800, "slip"),
    "ISDN_BRI": _L("isdn", 128_000, "ppp_hdlc", note="2B channels, D channel excluded"),
    "ISDN_PRI_T1": _L("isdn", 1_536_000, "ppp_hdlc", note="23B+D"),
    "ISDN_PRI_E1": _L("isdn", 1_920_000, "ppp_hdlc", note="30B+D"),
    "FrameRelay_DS0": _L("frame_relay", 64_000, "frame_relay", note="access rate; CIR/DE/FECN not enforced"),
    "FrameRelay_DS1": _L("frame_relay", 1_544_000, "frame_relay", note="access rate; CIR/DE/FECN not enforced"),
    "FrameRelay_DS3": _L("frame_relay", 44_736_000, "frame_relay", note="access rate; CIR/DE/FECN not enforced"),
    "ATM_DS3": _L("atm", 44_736_000, "atm_aal5", note="PLCP payload not modelled"),
    "ATM_OC3": _L("atm", 155_520_000, "atm_aal5", sonet_n=3),
    "ATM_OC12": _L("atm", 622_080_000, "atm_aal5", sonet_n=12),
    "FDDI": _L("fddi", 100_000_000, "fddi", note="ring/token access not modelled (point-to-point emulation)"),
    "TokenRing_4": _L("token_ring", 4_000_000, "token_ring", note="ring access not modelled"),
    "TokenRing_16": _L("token_ring", 16_000_000, "token_ring", note="ring access not modelled"),
    # ---- access / wireless profiles (nominal figures, user-editable, NOT PHY models) ----
    "ADSL_down": _L("xdsl", 8_000_000, "atm_aal5", _P, note="ADSL downstream 8 Mbit/s; upstream 1 Mbit/s not enforced (single bw); ITU-T G.992.1", delay_ms=10.0),
    "DOCSIS30_1ch": _L("docsis", 38_000_000, "none", _P, note="1 bonded 6 MHz 256-QAM channel: 42.88 Mbit/s raw, ~38 payload (CableLabs PHYv3.0)", delay_ms=5.0),
    "DOCSIS30_4ch": _L("docsis", 152_000_000, "none", _P, note="4 bonded channels", delay_ms=5.0),
    "LTE_Cat3": _L("lte", 100_000_000, "none", _P, note="DL 100 Mbit/s peak (3GPP TS 36.306 Cat3); UL 50 not enforced", delay_ms=15.0),
    "LTE_Cat4": _L("lte", 150_000_000, "none", _P, note="DL 150 Mbit/s peak (Cat4)", delay_ms=15.0),
    "WiMAX_10MHz": _L("wimax", 30_000_000, "none", _P, note="IEEE 802.16e 10 MHz TDD nominal DL; order-of-magnitude, edit as needed", delay_ms=20.0),
    "Sat_GEO": _L("satellite", 10_000_000, "none", _P, note="default; exact delay from satellite_link()", delay_ms=270.0),
}


def list_link_types():
    return [dict(name=n, **v) for n, v in LINK_TYPES.items()]


def get(name):
    try:
        return LINK_TYPES[name]
    except KeyError:
        raise ValueError(f"link_type: unknown '{name}' (see /api/opnet/l2wan/link-types)") from None
