"""ITU-T G.107 E-model (voice QoE) -- ANALYTIC, not a listening test.

Every number returned here carries ``source: "analytic"``.  Inputs (delay, jitter,
loss) should come from real measurements (iperf3 UDP, ping); the R-factor / MOS that
follows is a *model prediction* from ITU-T G.107 (2011) with default parameters.

Formulas (G.107 sections 7 and Annex B, default parameter set):

    R      = 93.2 - Idd - Ie_eff
    Idd    = 0                                        Ta <= 100 ms
           = 25*((1+X^6)^(1/6) - 3*(1+(X/3)^6)^(1/6) + 2),  X = log2(Ta/100)   Ta > 100 ms
    Ie_eff = Ie + (95 - Ie) * Ppl / (Ppl/BurstR + Bpl)
    MOS    = 1 (R<0) | 1 + 0.035R + R(R-60)(100-R)7e-6 | 4.5 (R>100)

Ta (mouth-to-ear) = network one-way delay + packetisation (frames/packet * frame)
                    + codec look-ahead + de-jitter buffer.
The de-jitter buffer is ASSUMED to be a static 2 x measured jitter (documented
assumption, same as the pre-existing ``lab.apps.mos_from``).

Codec Ie / Bpl values are the ITU-T G.113 Appendix I figures as commonly tabulated.
Rows flagged ``confidence: "approx"`` were not re-verified against the Recommendation;
G.711 and G.729A are the well-known ones.  OPNET's voice encoder list (G.711, G.723.1,
G.726, G.728, G.729, GSM) is covered.
"""
from __future__ import annotations

import math
from typing import Any, Dict, Optional

SOURCE = "analytic"
MODEL = "ITU-T G.107 (default parameters)"
R0_DEFAULT = 93.2
HDR_BYTES = 12            # RTP header carried inside the UDP payload (UDP/IP added by the kernel)

# frame_ms: codec frame, frame_bytes: bytes per frame, lookahead_ms: algorithmic look-ahead
CODECS: Dict[str, Dict[str, Any]] = {
    "g711": {"label": "G.711 (PCM, 64 kbit/s)", "frame_ms": 10.0, "frame_bytes": 80, "lookahead_ms": 0.0,
             "ie": 0.0, "bpl": 25.1, "bpl_no_plc": 4.3, "fpp": 2, "confidence": "g113"},
    "g729": {"label": "G.729A (CS-ACELP, 8 kbit/s)", "frame_ms": 10.0, "frame_bytes": 10, "lookahead_ms": 5.0,
             "ie": 11.0, "bpl": 19.0, "bpl_no_plc": 19.0, "fpp": 2, "confidence": "g113"},
    "g723": {"label": "G.723.1 (6.3 kbit/s)", "frame_ms": 30.0, "frame_bytes": 24, "lookahead_ms": 7.5,
             "ie": 15.0, "bpl": 16.1, "bpl_no_plc": 16.1, "fpp": 1, "confidence": "approx"},
    "gsm": {"label": "GSM-FR (13 kbit/s)", "frame_ms": 20.0, "frame_bytes": 33, "lookahead_ms": 0.0,
            "ie": 20.0, "bpl": 10.0, "bpl_no_plc": 10.0, "fpp": 1, "confidence": "approx"},
    "g726": {"label": "G.726 (ADPCM, 32 kbit/s)", "frame_ms": 10.0, "frame_bytes": 40, "lookahead_ms": 0.0,
             "ie": 7.0, "bpl": 4.3, "bpl_no_plc": 4.3, "fpp": 2, "confidence": "approx"},
    "g728": {"label": "G.728 (LD-CELP, 16 kbit/s)", "frame_ms": 10.0, "frame_bytes": 20, "lookahead_ms": 0.0,
             "ie": 7.0, "bpl": 17.0, "bpl_no_plc": 17.0, "fpp": 2, "confidence": "approx"},
}
ALIASES = {"g.711": "g711", "pcm": "g711", "g.729": "g729", "g729a": "g729", "g.723": "g723", "g.723.1": "g723",
           "g723.1": "g723", "gsm-fr": "gsm", "g.726": "g726", "g.728": "g728"}


def codec_key(name: Optional[str]) -> str:
    k = str(name or "g711").strip().lower().replace(" ", "")
    k = ALIASES.get(k, k)
    if k not in CODECS:
        raise ValueError(f"codec {tuple(CODECS)} dan biri bo'lsin")
    return k


def packetization(codec: str = "g711", frames_per_packet: Optional[int] = None) -> Dict[str, Any]:
    """OPNET 'Voice Frames per Packet' -> UDP payload size, packet rate, bit rate (exact arithmetic)."""
    c = CODECS[codec_key(codec)]
    fpp = int(frames_per_packet or c["fpp"])
    if not 1 <= fpp <= 20:
        raise ValueError("frames_per_packet 1..20 bo'lsin")
    payload = fpp * c["frame_bytes"]
    interval_ms = fpp * c["frame_ms"]
    size = payload + HDR_BYTES                     # UDP payload (RTP header + voice frames)
    pps = 1000.0 / interval_ms
    return {"payload_bytes": payload, "udp_payload_bytes": size, "interval_ms": interval_ms, "pps": pps,
            "udp_payload_bps": size * 8 * pps, "ip_bps": (size + 28) * 8 * pps, "fpp": fpp}


def delay_impairment(ta_ms: float) -> float:
    """Idd (G.107 sec 7.6): delay impairment for absolute delay Ta."""
    if ta_ms <= 100.0:
        return 0.0
    x = math.log(ta_ms / 100.0, 2)
    return 25.0 * ((1 + x ** 6) ** (1 / 6) - 3 * (1 + (x / 3) ** 6) ** (1 / 6) + 2)


def mos_from_r(r: float) -> float:
    if r < 0:
        return 1.0
    if r > 100:
        return 4.5
    return 1 + 0.035 * r + r * (r - 60) * (100 - r) * 7e-6


def rating(mos: float) -> str:
    return ("excellent" if mos >= 4.3 else "good" if mos >= 4.0 else "fair" if mos >= 3.6
            else "poor" if mos >= 3.1 else "bad")


def evaluate(delay_ms: Optional[float], jitter_ms: Optional[float] = 0.0, loss_pct: Optional[float] = 0.0,
             codec: str = "g711", frames_per_packet: Optional[int] = None, plc: bool = True,
             burst_r: float = 1.0) -> Optional[Dict[str, Any]]:
    """R-factor and MOS from measured one-way network delay/jitter/loss.  None if delay unknown."""
    if delay_ms is None:
        return None
    key = codec_key(codec)
    c = CODECS[key]
    pk = packetization(key, frames_per_packet)
    jb = 2.0 * max(float(jitter_ms or 0.0), 0.0)
    ta = max(float(delay_ms), 0.0) + pk["interval_ms"] + c["lookahead_ms"] + jb
    ppl = min(max(float(loss_pct or 0.0), 0.0), 100.0)
    bpl = c["bpl"] if plc else c["bpl_no_plc"]
    ie_eff = c["ie"] + (95.0 - c["ie"]) * ppl / (ppl / max(burst_r, 1e-9) + bpl) if ppl > 0 else c["ie"]
    idd = delay_impairment(ta)
    r = max(0.0, min(100.0, R0_DEFAULT - idd - ie_eff))
    mos = max(1.0, min(4.5, mos_from_r(r)))
    return {"source": SOURCE, "model": MODEL, "codec": key, "r_factor": round(r, 1), "mos": round(mos, 2),
            "rating": rating(mos), "mouth_to_ear_ms": round(ta, 2), "idd": round(idd, 2), "ie_eff": round(ie_eff, 2),
            "dejitter_buffer_ms": round(jb, 2), "packetization_ms": pk["interval_ms"],
            "codec_confidence": c["confidence"]}
