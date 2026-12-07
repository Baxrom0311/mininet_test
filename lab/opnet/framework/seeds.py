"""Seed / reproducibility record and the per-entity RNG helper (OPNET per-object random streams).

NetLab's seeds control failure schedules and campaign replications only; daemon-internal timing
(FRR, kernel timers, netem) is NOT seeded, so emulation runs are repeatable in their inputs but not
bit-identical. `seed_record` states exactly that, so a result never over-claims determinism.
"""

import random

SEED_SCHEME_VERSION = 1


def entity_rng(seed, scope, entity):
    """Independent stream per (seed, scope, entity): adding or removing other entities does not
    change this one. Same construction as failures.down_intervals (string-seeded random.Random)."""
    return random.Random(f"netlab-{scope}:{seed}:{entity}")


def seed_record(scenario, engine):
    sc = scenario or {}
    f = sc.get("failures") if isinstance(sc.get("failures"), dict) else {}
    deterministic = engine in ("analytic", "ns3")
    return {
        "scheme_version": SEED_SCHEME_VERSION,
        "scenario_seed": sc.get("seed"),
        "rng_run": sc.get("rng_run"),
        "failures_seed": f.get("seed", 1) if f else None,
        "failures_stream": "random.Random('netlab-failure:{seed}:{group}:{target}') per target" if f else None,
        "scope": "failure schedules and campaign replications are seeded; daemon timing is not",
        "bit_identical_expected": deterministic,
        "note": ("analytic/ns-3 engines are repeatable given the same inputs" if deterministic
                 else "emulation uses real FRR/kernel timers: repeat with replications, expect jitter"),
    }
