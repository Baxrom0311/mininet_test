"""OPNET `cpu` module / router resource model -- ANALYTIC VIEW ONLY.

OPNET models the router CPU as a server processing IP datagrams at `forwarding rate` (pkts/s, shared across
interfaces) with a finite memory; utilisation = lambda / mu (M/M/1, as in the OPNET `ip_rte_v4` forwarding
processor, `IP Processing Information`). NetLab runs the real Linux kernel, so this is NOT a measurement of the
emulated CPU: it is a what-if view of how a router with the given forwarding capacity would behave under the
offered packet rate. Every result carries source="analytic" and the formula.

  rho = lambda/mu ; mean packets in system L = rho/(1-rho) ; mean sojourn W = 1/(mu-lambda)   (M/M/1, rho<1)
  M/M/1/K blocking (finite memory of K packets): P_b = (1-rho) rho^K / (1-rho^(K+1)) ; rho==1 -> 1/(K+1)
"""


def mm1k(lam_pps, mu_pps, k_packets=None):
    lam, mu = float(lam_pps), float(mu_pps)
    if lam < 0 or mu <= 0:
        raise ValueError("lambda must be >= 0 and mu > 0")
    rho = lam / mu
    out = {"source": "analytic", "model": "M/M/1" if k_packets is None else "M/M/1/K",
           "reference": "OPNET ip_rte forwarding processor; Kleinrock, Queueing Systems vol.1",
           "cpu_utilization": min(rho, 1.0), "offered_load_rho": rho, "stable": rho < 1.0}
    if k_packets is None:
        if rho < 1.0:
            out["mean_packets_in_system"] = rho / (1 - rho)
            out["mean_delay_s"] = 1.0 / (mu - lam)
        else:
            out["mean_packets_in_system"] = None
            out["mean_delay_s"] = None
        return out
    k = int(k_packets)
    if k < 1:
        raise ValueError("k_packets >= 1")
    if abs(rho - 1.0) < 1e-12:
        pb = 1.0 / (k + 1)
        mean_n = k / 2.0
    else:
        pb = (1 - rho) * rho ** k / (1 - rho ** (k + 1))
        mean_n = rho / (1 - rho) - (k + 1) * rho ** (k + 1) / (1 - rho ** (k + 1))
    thr = lam * (1 - pb)
    out.update({"blocking_probability": pb, "mean_packets_in_system": mean_n,
                "throughput_pps": thr, "mean_delay_s": (mean_n / thr) if thr > 0 else None,
                "memory_packets": k})
    return out


def router_view(offered_pps, forwarding_rate_pps, memory_bytes=None, avg_pkt_bytes=1000):
    """Memory K = memory_bytes / avg packet size. Returns the labelled analytic view."""
    k = None
    if memory_bytes is not None:
        k = max(int(memory_bytes // max(int(avg_pkt_bytes), 1)), 1)
    r = mm1k(offered_pps, forwarding_rate_pps, k)
    r["name"] = "Router CPU/memory (analytic what-if, not the emulated kernel's CPU)"
    return r
