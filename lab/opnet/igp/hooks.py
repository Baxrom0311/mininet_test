"""Hooks for the convergence-measurement slice (not implemented here).

This module only (1) lists which real FRR/kernel probes expose each protocol's events and (2)
offers a tiny publish/subscribe registry so a convergence collector can be notified when the
IGP layer applies configuration or observes a state change.  Nothing here measures anything.
"""

from collections import defaultdict

ROUTE_MONITOR_CMD = "ip -ts monitor route"
EVENTS = ("config_applied", "neighbor_state", "spf_run", "stats_sample")

# protocol -> vtysh commands returning machine-readable state (FRR 8.x and 10.x)
PROBES = {
    "ospf": {"neighbors": "show ip ospf neighbor json", "summary": "show ip ospf json",
             "interfaces": "show ip ospf interface json", "database": "show ip ospf database"},
    "isis": {"neighbors": "show isis neighbor json", "summary": "show isis summary json",
             "interfaces": "show isis interface detail"},
    "rip": {"status": "show ip rip status", "routes": "show ip rip"},
    "ripng": {"status": "show ipv6 ripng status", "routes": "show ipv6 ripng"},
    "eigrp": {"neighbors": "show ip eigrp neighbors", "topology": "show ip eigrp topology"},
}

_subs = defaultdict(list)


def subscribe(event, fn):
    if event not in EVENTS:
        raise ValueError(f"unknown event {event!r}; known: {EVENTS}")
    _subs[event].append(fn)
    return fn


def unsubscribe(event, fn):
    if fn in _subs[event]:
        _subs[event].remove(fn)


def emit(event, **payload):
    """Deliver to subscribers; a failing subscriber never breaks the emitter."""
    delivered = 0
    for fn in list(_subs[event]):
        try:
            fn(event, payload)
            delivered += 1
        except Exception:  # noqa: BLE001 - observer isolation
            pass
    return delivered


def snapshot(run, node, protocol):
    """Raw vtysh text for every probe of ``protocol``; ``run(cmd)->str`` executes inside ``node``."""
    out = {name: run(f"vtysh -N {node} -c '{cmd}' 2>&1") for name, cmd in PROBES[protocol].items()}
    emit("stats_sample", node=node, protocol=protocol, snapshot=out)
    return out
