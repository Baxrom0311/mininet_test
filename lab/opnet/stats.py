"""Statistic registry (OPNET "<Group>.<Name> (unit)" vocabulary) shared by all OPNET-port slices.

Tiny API (documented in docs/opnet-study/port-framework.md):

    from lab.opnet.stats import register, get, all_stats

    register("OSPF", "Hello Packets Sent", "packets", "node",
             source="measured", prom_name="netlab_ospf_hello_tx_total",
             result_key="nodes.ospf_hello_tx", description="...")   # -> Stat, idempotent

`id` is "<group>.<name>". Scopes: global | network | node | interface | link | flow.
`source` is "measured" | "analytic" | "simulated" (never fabricate numbers).
Registering the same id twice with identical fields is a no-op; with different fields it raises.
"""

from dataclasses import asdict, dataclass
import threading

SCOPES = ("global", "network", "node", "interface", "link", "flow")
SOURCES = ("measured", "analytic", "simulated")

_LOCK = threading.RLock()
_STATS = {}
_LOADED = False


@dataclass(frozen=True)
class Stat:
    id: str
    group: str
    name: str
    unit: str
    scope: str
    source: str = "measured"
    prom_name: str | None = None
    result_key: str | None = None      # "<section>.<field>" in run results, e.g. "links.util"
    description: str = ""

    def to_dict(self):
        d = asdict(self)
        d["label"] = f"{self.id} ({self.unit})"
        return d


def register(group, name, unit, scope, *, source="measured", prom_name=None, result_key=None, description=""):
    if not (isinstance(group, str) and group and isinstance(name, str) and name and isinstance(unit, str)):
        raise ValueError("statistic group/name must be non-empty strings and unit a string")
    if scope not in SCOPES:
        raise ValueError(f"statistic scope must be one of {SCOPES}")
    if source not in SOURCES:
        raise ValueError(f"statistic source must be one of {SOURCES}")
    stat = Stat(f"{group}.{name}", group, name, unit, scope, source, prom_name, result_key, description)
    with _LOCK:
        old = _STATS.get(stat.id)
        if old is not None:
            if old != stat:
                raise ValueError(f"statistic {stat.id!r} already registered with different fields")
            return old
        for other in _STATS.values():
            if prom_name and other.prom_name == prom_name:
                raise ValueError(f"prom_name {prom_name!r} already used by {other.id!r}")
            if result_key and other.result_key == result_key:
                raise ValueError(f"result_key {result_key!r} already used by {other.id!r}")
        _STATS[stat.id] = stat
    return stat


def _builtin():
    global _LOADED
    if not _LOADED:
        _LOADED = True
        from lab.opnet import builtin_stats  # noqa: F401  (registers on import)


def get(stat_id):
    _builtin()
    return _STATS.get(stat_id)


def all_stats():
    _builtin()
    with _LOCK:
        return [_STATS[k] for k in sorted(_STATS)]


def by_prom_name(prom_name):
    return next((s for s in all_stats() if s.prom_name == prom_name), None)


def by_result_key(result_key):
    return next((s for s in all_stats() if s.result_key == result_key), None)
