"""Wireless / mobility analytic models (all results carry `source: "analytic"`; no randomness).

* wlan_dcf()         - Bianchi (IEEE JSAC 2000) saturation throughput of 802.11 DCF, basic access.
* satellite_link()   - geometric slant-range propagation delay (GEO/MEO/LEO bent pipe).
* mobile_ip()        - RFC 5944 registration/handoff latency, RFC 2003 tunnel overhead, triangle routing.
* manet_daemons()    - probes which MANET routing daemons actually exist on this host (no fakery).
"""
import math
import shutil

from lab import wifi

C_M_S = 299_792_458.0
EARTH_R_KM = 6371.0

# ---------------------------------------------------------------- 802.11 DCF (Bianchi)
SLOT_US, SIFS_US = 9.0, 10.0
DIFS_US = SIFS_US + 2 * SLOT_US
CW_MIN, M_STAGES = 15, 6            # CWmax = 2^6 * (CWmin+1) - 1 = 1023
MAC_HDR = 28                        # 24 header + 4 FCS
ACK_BYTES = 14


def _tx_us(nbytes, rate_mbps, preamble_us):
    ndbps = rate_mbps * 4.0
    return preamble_us + math.ceil((16 + 8 * nbytes + 6) / ndbps) * 4.0


def _solve_tau(n, w=CW_MIN + 1, m=M_STAGES):
    """Fixed point of Bianchi eq. (7)-(9) by bisection on the collision probability p."""
    if n == 1:
        return 2.0 / (w + 1), 0.0

    def f(p):
        tau = 2 * (1 - 2 * p) / ((1 - 2 * p) * (w + 1) + p * w * (1 - (2 * p) ** m))
        return p - (1 - (1 - tau) ** (n - 1)), tau
    lo, hi = 1e-12, 0.5 - 1e-9
    for _ in range(200):
        mid = (lo + hi) / 2
        if f(mid)[0] > 0:
            hi = mid
        else:
            lo = mid
    p = (lo + hi) / 2
    return f(p)[1], p


def wlan_dcf(n_stations, phy_mbps=54.0, payload_bytes=1500, standard="80211g"):
    """Aggregate saturation throughput (Mbit/s) of n contending stations sharing one channel.

    Exact for 802.11a/g OFDM timing (20 us preamble). For n/ac/ax the same MAC timing is used with a
    40 us preamble and NO aggregation (A-MPDU), so it underestimates real HT/VHT/HE throughput;
    wifi.estimate() (calibrated to ns-3) stays the single-station figure of record.
    """
    if n_stations < 1:
        raise ValueError("n_stations >= 1")
    if phy_mbps <= 0:
        raise ValueError("phy_mbps > 0")
    pre = 20.0 if standard in ("80211g", "80211a") else 40.0
    basic = 24.0 if phy_mbps >= 24 else (12.0 if phy_mbps >= 12 else 6.0)
    t_data = _tx_us(payload_bytes + MAC_HDR, phy_mbps, pre)
    t_ack = _tx_us(ACK_BYTES, basic, pre)
    ts = t_data + SIFS_US + t_ack + DIFS_US
    tc = t_data + DIFS_US
    tau, p = _solve_tau(n_stations)
    ptr = 1 - (1 - tau) ** n_stations
    ps = n_stations * tau * (1 - tau) ** (n_stations - 1) / ptr
    denom = (1 - ptr) * SLOT_US + ptr * ps * ts + ptr * (1 - ps) * tc
    s = ptr * ps * payload_bytes * 8 / denom           # bits per us == Mbit/s
    return {"source": "analytic", "model": "bianchi-2000-basic-access", "n_stations": n_stations,
            "phy_mbps": phy_mbps, "payload_bytes": payload_bytes, "tau": tau, "collision_prob": p,
            "aggregate_mbps": s, "per_station_mbps": s / n_stations,
            "mac_efficiency": s / phy_mbps,
            "caveat": "saturated, ideal channel, no hidden nodes, no rate adaptation, no A-MPDU"
                      if standard in ("80211g", "80211a") else
                      "saturated, ideal channel, no hidden nodes, no A-MPDU (underestimates HT/VHT/HE)"}


def wlan_range(cfg=None):
    """Link range (m) from the existing log-distance model in lab/wifi.py."""
    c = wifi.ap_config({"config": cfg or {}})
    return {"source": "analytic", "model": "lab.wifi log-distance n=3", "range_m": wifi.max_range_m(c),
            "cfg": c}


# ---------------------------------------------------------------- satellite
ORBITS_KM = {"GEO": 35786.0, "MEO": 8062.0, "LEO": 550.0}   # GEO; O3b MEO; Starlink-class LEO


def satellite_link(orbit="GEO", elevation_deg=90.0, altitude_km=None):
    """Bent-pipe user->satellite->gateway. Slant range d = sqrt((R+h)^2-(R cos e)^2) - R sin e.
    One-way latency = 2d/c (both legs at the same elevation; processing/queueing excluded)."""
    if altitude_km is None:
        if orbit not in ORBITS_KM:
            raise ValueError(f"orbit: {' | '.join(ORBITS_KM)}")
        altitude_km = ORBITS_KM[orbit]
    if not 5.0 <= elevation_deg <= 90.0:
        raise ValueError("elevation_deg: 5..90")
    if altitude_km <= 0:
        raise ValueError("altitude_km > 0")
    e = math.radians(elevation_deg)
    r, h = EARTH_R_KM, float(altitude_km)
    d = math.sqrt((r + h) ** 2 - (r * math.cos(e)) ** 2) - r * math.sin(e)
    one_way_ms = 2 * d * 1000.0 / C_M_S * 1000.0
    return {"source": "analytic", "model": "slant-range/c", "orbit": orbit, "altitude_km": h,
            "elevation_deg": elevation_deg, "slant_range_km": d, "one_way_ms": one_way_ms,
            "rtt_ms": 2 * one_way_ms, "link_params": {"delay": f"{one_way_ms:.3f}ms"},
            "label": "emulated-technology (propagation delay only; no PEP/DAMA/rain fade)"}


# ---------------------------------------------------------------- Mobile IP
def mobile_ip(*, rtt_mn_fa_ms, rtt_fa_ha_ms, adv_interval_s=1.0, l2_handoff_ms=50.0,
              path_cn_ha_ms=0.0, path_ha_fa_ms=0.0, path_fa_mn_ms=0.0, path_cn_mn_direct_ms=None,
              mtu=1500, reverse_tunnel=False):
    """RFC 5944 foreign-agent-care-of-address model.

    handoff = L2 handoff + E[wait for agent advertisement] (= interval/2, uniform arrival)
              + registration (MN<->FA + FA<->HA round trips).
    Tunnel: IP-in-IP (RFC 2003) +20 bytes -> inner MTU = mtu-20.
    Triangle routing: CN->HA->(tunnel)->FA->MN vs direct CN->MN (if given).
    """
    for k, v in (("rtt_mn_fa_ms", rtt_mn_fa_ms), ("rtt_fa_ha_ms", rtt_fa_ha_ms)):
        if v < 0:
            raise ValueError(f"{k} >= 0")
    handoff = l2_handoff_ms + adv_interval_s * 1000.0 / 2 + rtt_mn_fa_ms + rtt_fa_ha_ms
    tri = path_cn_ha_ms + path_ha_fa_ms + path_fa_mn_ms
    out = {"source": "analytic", "model": "rfc5944-registration", "handoff_ms": handoff,
           "tunnel_overhead_bytes": 20, "inner_mtu": mtu - 20, "triangle_path_ms": tri,
           "reverse_tunnel": reverse_tunnel}
    if path_cn_mn_direct_ms is not None:
        out["direct_path_ms"] = path_cn_mn_direct_ms
        out["triangle_penalty_ms"] = tri - path_cn_mn_direct_ms
    return out


# ---------------------------------------------------------------- MANET
MANET_DAEMONS = {"OLSR": ["olsrd", "olsrd2", "olsrd2_static"], "AODV": ["aodvv2d", "aodvv2", "aodvd", "aodv-uu"],
                 "DSR": ["dsr-uu", "dsrd"], "Babel": ["babeld"], "BATMAN": ["batmand", "batctl"]}


def manet_daemons():
    """Which MANET routing daemons are installed here (shutil.which). Nothing is simulated."""
    found = {p: [b for b in bins if shutil.which(b)] for p, bins in MANET_DAEMONS.items()}
    return {"source": "measured", "available": {p: b for p, b in found.items() if b},
            "missing": [p for p, b in found.items() if not b],
            "note": "NetLab ships no MANET daemon; FRR has babeld (Babel, usable on ad-hoc links)."}
