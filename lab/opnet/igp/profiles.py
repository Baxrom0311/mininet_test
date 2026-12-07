"""Named timer profiles with OPNET defaults.

OSPF values labelled ``verified: True`` come from the OPNET model sources studied in
docs/opnet-study/02-process-models-and-kernel.md section 4b. RIP, IS-IS and IGRP values are
the documented attribute defaults and are marked ``verified: False`` because the raw model
sources were not re-read in this slice. ``frr-default`` are FRR daemon defaults and
``lab-fast`` are the NetLab fast-convergence values already used by lab/ospf.py, lab/isis.py.
"""

from copy import deepcopy

PROFILES = {
    "ospf": {
        "opnet-default": {
            "description": "OPNET OSPF default attributes",
            "verified": True,
            "hello_interval": 10, "dead_interval": 40, "retransmit_interval": 5,
            "transmit_delay": 1, "priority": 1,
            "spf_throttle": {"delay_ms": 5000, "initial_holdtime_ms": 10000, "max_holdtime_ms": 10000},
            "lsa_min_arrival_ms": 1000, "refresh_timer": 1800,
            "auto_cost_reference_bandwidth": 100,
            "note": "SPF 'LSA Driven' Delay 5 s / Hold 10 s mapped onto FRR 'timers throttle spf' "
                    "(delay, initial=hold, max=hold). OPNET MIN_LS_INTERVAL (5 s) has no FRR knob; "
                    "OPNET 'Periodic' SPF style is not expressible.",
        },
        "frr-default": {
            "description": "FRR ospfd defaults",
            "verified": True,
            "hello_interval": 10, "dead_interval": 40, "retransmit_interval": 5,
            "transmit_delay": 1, "priority": 1,
            "spf_throttle": {"delay_ms": 0, "initial_holdtime_ms": 50, "max_holdtime_ms": 5000},
            "lsa_min_arrival_ms": 1000, "refresh_timer": 10,
            "auto_cost_reference_bandwidth": 100,
        },
        "lab-fast": {
            "description": "NetLab fast convergence (1 s hello / 4 s dead)",
            "verified": True,
            "hello_interval": 1, "dead_interval": 4, "retransmit_interval": 2,
            "transmit_delay": 1, "priority": 1,
            "spf_throttle": {"delay_ms": 50, "initial_holdtime_ms": 200, "max_holdtime_ms": 1000},
            "lsa_min_arrival_ms": 100,
        },
    },
    "isis": {
        "opnet-default": {
            "description": "OPNET IS-IS documented defaults (Cisco-like)",
            "verified": False,
            "hello_interval": 10, "hello_multiplier": 3,
            "lsp_gen_interval": 5, "spf_interval": 5,
            "lsp_refresh_interval": 900, "max_lsp_lifetime": 1200,
            "csnp_interval": 10, "psnp_interval": 2, "metric": 10, "metric_style": "wide",
        },
        "frr-default": {
            "description": "FRR isisd defaults", "verified": True,
            "hello_interval": 3, "hello_multiplier": 10,
            "lsp_gen_interval": 30, "spf_interval": 1,
            "lsp_refresh_interval": 900, "max_lsp_lifetime": 1200,
            "csnp_interval": 10, "psnp_interval": 2, "metric": 10, "metric_style": "wide",
        },
        "lab-fast": {
            "description": "NetLab fast convergence", "verified": True,
            "hello_interval": 1, "hello_multiplier": 3, "lsp_gen_interval": 1, "spf_interval": 1,
            "metric": 10, "metric_style": "wide",
        },
    },
    "rip": {
        "opnet-default": {
            "description": "OPNET RIP defaults (update 30, timeout 180, flush 240 => garbage 60)",
            "verified": False,
            "update": 30, "timeout": 180, "garbage": 60, "version": 2,
            "split_horizon": "poisoned-reverse",
            "note": "OPNET 'Flush Timer' counts from route invalidation start (240 s); FRR 'garbage' "
                    "counts after timeout, so garbage = flush - timeout = 60 s.",
        },
        "frr-default": {
            "description": "FRR ripd defaults (also RFC 2453)", "verified": True,
            "update": 30, "timeout": 180, "garbage": 120, "version": 2, "split_horizon": "simple",
        },
        "lab-fast": {
            "description": "NetLab fast convergence", "verified": True,
            "update": 5, "timeout": 15, "garbage": 10, "version": 2, "split_horizon": "poisoned-reverse",
        },
    },
    "ripng": {
        "opnet-default": {"description": "OPNET RIPng defaults", "verified": False,
                          "update": 30, "timeout": 180, "garbage": 60},
        "frr-default": {"description": "FRR ripngd defaults", "verified": True,
                        "update": 30, "timeout": 180, "garbage": 120},
        "lab-fast": {"description": "NetLab fast convergence", "verified": True,
                     "update": 5, "timeout": 15, "garbage": 10},
    },
    "eigrp": {
        "opnet-default": {
            "description": "OPNET EIGRP defaults (hello 5 s, hold = 3 x hello, K1=K3=1)",
            "verified": True,  # hello period 5.0 / hold time 3 Hello times: 03-network-models doc
            "hello_interval": 5, "hold_time": 15, "k_values": [1, 0, 1, 0, 0],
            "variance": 1, "maximum_paths": 4,
        },
        "frr-default": {
            "description": "FRR eigrpd defaults", "verified": False,
            "hello_interval": 5, "hold_time": 15, "k_values": [1, 0, 1, 0, 0],
            "variance": 1, "maximum_paths": 4,
        },
        "lab-fast": {
            "description": "NetLab fast convergence", "verified": True,
            "hello_interval": 1, "hold_time": 3, "k_values": [1, 0, 1, 0, 0],
            "variance": 1, "maximum_paths": 4,
        },
    },
    "igrp": {
        "opnet-default": {
            "description": "OPNET/Cisco IGRP timers (NOT runnable on FRR; used only by the labelled "
                           "EIGRP emulation and analytic model)",
            "verified": False,
            "update": 90, "invalid": 270, "holddown": 280, "flush": 630, "k_values": [1, 0, 1, 0, 0],
        },
    },
}


def protocols():
    return sorted(PROFILES)


def names(protocol):
    return sorted(PROFILES.get(protocol, {}))


def get(protocol, name):
    """Deep copy of a profile; KeyError listing the available names when unknown."""
    try:
        return deepcopy(PROFILES[protocol][name])
    except KeyError:
        raise KeyError(f"unknown profile {protocol}/{name!r}; available: {names(protocol)}") from None


def listing():
    return {p: {n: deepcopy(v) for n, v in sorted(d.items())} for p, d in sorted(PROFILES.items())}
