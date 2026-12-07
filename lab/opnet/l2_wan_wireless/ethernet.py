"""Ethernet half-duplex CSMA/CD collision statistics (`analytic`).

Linux veth/bridges are always full duplex with no collisions; OPNET reports Ethernet.Collision Count
and Transmission Attempts. Closed form (Metcalfe & Boggs 1976; Tanenbaum, 'Ethernet performance'):

  N saturated stations, each transmitting in a contention slot with prob 1/N.
  A = (1-1/N)^(N-1)               P(exactly one station grabs the slot)
  w = (1-A)/A                     expected collisions per delivered frame
  slot = 512 bit times (2*tau)
  efficiency = P / (P + slot/A)   P = frame time on the wire
Source label: "analytic". Does not model the 16-attempt abort of truncated binary exponential backoff.
"""
from . import framing

SLOT_BITS = 512


def csma_cd(rate_bps, n_stations, frame_bytes=1500, duplex="half"):
    if n_stations < 1:
        raise ValueError("n_stations >= 1")
    rate = float(rate_bps)
    wire = framing.wire_bytes("ethernet", frame_bytes)
    p_time = wire * 8 / rate
    out = {"source": "analytic", "model": "metcalfe-boggs/tanenbaum", "duplex": duplex,
           "rate_bps": int(rate), "n_stations": n_stations, "frame_bytes": frame_bytes,
           "frame_time_s": p_time}
    if duplex == "full" or n_stations == 1:
        out.update(collisions_per_frame=0.0, tx_attempts_per_frame=1.0, efficiency=1.0,
                   throughput_bps=rate * frame_bytes / wire,
                   note="full duplex / single station: no collisions")
        return out
    slot = SLOT_BITS / rate
    a = (1 - 1.0 / n_stations) ** (n_stations - 1)
    w = (1 - a) / a
    eff = p_time / (p_time + slot / a)
    out.update(slot_time_s=slot, p_acquire=a, collisions_per_frame=w, tx_attempts_per_frame=1 + w,
               efficiency=eff, throughput_bps=rate * eff * frame_bytes / wire,
               note="saturated stations")
    return out
