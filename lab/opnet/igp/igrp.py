"""IGRP: not runnable on FRR.

FRRouting has no IGRP daemon (IGRP, IP protocol 9, was withdrawn by Cisco in 12.3). NetLab
therefore offers exactly two things, both labelled:

* ``igrp_metric`` -- ``source: "analytic"`` composite-metric calculator (Cisco IGRP formula).
* ``emulate_with_eigrp`` -- an *emulation*, ``source: "emulated-by-eigrp"``: an EIGRP
  configuration whose K-values follow the IGRP ones. Packets on the wire are EIGRP, not IGRP, so
  IGRP.* OPNET statistics are NOT produced; EIGRP.* ones are. EIGRP's metric is 256 x the IGRP
  composite metric (Cisco documentation), which ``eigrp_metric`` reproduces analytically.
"""

from . import profiles

SUPPORT = {
    "protocol": "igrp",
    "status": "not-possible",
    "reason": "FRR ships no IGRP daemon; IGRP (IP proto 9) is obsolete. Only analytic metric and "
              "an EIGRP-based emulation are provided.",
    "alternatives": ["analytic", "emulated-by-eigrp"],
}


def _check(bw_kbps, delay_usec, reliability, load):
    if bw_kbps <= 0 or delay_usec < 0:
        raise ValueError("bandwidth must be >0 kbps and delay >=0 us")
    if not 0 <= load <= 255 or not 0 <= reliability <= 255:
        raise ValueError("load and reliability must be 0..255")


def igrp_metric(min_bandwidth_kbps, total_delay_usec, reliability=255, load=1,
                k=(1, 0, 1, 0, 0)):
    """IGRP composite metric. Bandwidth term = 10^7 / min bandwidth(kbps); delay in 10 us units.

    metric = (K1*BW + K2*BW/(256-load) + K3*DLY) * (K5/(rel+K4)) when K5 != 0.
    """
    _check(min_bandwidth_kbps, total_delay_usec, reliability, load)
    k1, k2, k3, k4, k5 = k
    bw = 10_000_000 / min_bandwidth_kbps
    dly = total_delay_usec / 10
    metric = k1 * bw + k2 * bw / (256 - load) + k3 * dly
    if k5:
        metric *= k5 / (reliability + k4)
    return {"value": round(metric), "source": "analytic",
            "formula": "Cisco IGRP composite metric", "inputs": {
                "min_bandwidth_kbps": min_bandwidth_kbps, "total_delay_usec": total_delay_usec,
                "reliability": reliability, "load": load, "k": list(k)}}


def eigrp_metric(min_bandwidth_kbps, total_delay_usec, reliability=255, load=1, k=(1, 0, 1, 0, 0)):
    """EIGRP classic metric = 256 * IGRP composite (RFC 7868 / Cisco)."""
    base = igrp_metric(min_bandwidth_kbps, total_delay_usec, reliability, load, k)
    base["value"] = 256 * base["value"]
    base["formula"] = "EIGRP classic metric = 256 x IGRP composite (RFC 7868)"
    return base


def emulate_with_eigrp(igrp, asn=100):
    """Translate an IGRP attribute set into an EIGRP config dict (for eigrp_cfg), labelled emulation.

    IGRP timers (update 90 / invalid 270 / holddown 280 / flush 630) have no EIGRP equivalent
    (EIGRP is event driven); hello 5 s / hold 15 s is used and the mismatch is reported.
    """
    prof = profiles.get("igrp", "opnet-default")
    igrp = {**prof, **(igrp or {})}
    eigrp = {"asn": asn, "k_values": list(igrp["k_values"]), "hello_interval": 5, "hold_time": 15,
             "networks": igrp.get("networks")}
    if eigrp["networks"] is None:
        del eigrp["networks"]
    return {
        "source": "emulated-by-eigrp",
        "eigrp": eigrp,
        "mapping_notes": [
            "IGRP periodic updates (90 s) are replaced by EIGRP hello/hold (5/15 s) and event-driven updates.",
            "IGRP invalid/holddown/flush timers have no EIGRP counterpart and are ignored.",
            "Metric values differ by the constant factor 256 (see eigrp_metric).",
            "No IGRP.* statistics are produced; use EIGRP.* names from the emulation.",
        ],
    }
