"""Cisco Modular QoS CLI (MQC) Engine package."""

from importlib import import_module

_EXPORTS = {
    "ClassMap": "lab.qos.mqc_engine",
    "MatchRule": "lab.qos.mqc_engine",
    "PolicyClass": "lab.qos.mqc_engine",
    "PolicyMap": "lab.qos.mqc_engine",
    "QoSEngine": "lab.qos.mqc_engine",
    "TokenBucket": "lab.qos.mqc_engine",
    "WREDQueue": "lab.qos.mqc_engine",
    "default_qos_engine": "lab.qos.mqc_engine",
    "get_qos_engine": "lab.qos.mqc_engine",
    "parse_dscp": "lab.qos.mqc_engine",
    "parse_precedence": "lab.qos.mqc_engine",
}

__all__ = [
    "ClassMap",
    "MatchRule",
    "PolicyClass",
    "PolicyMap",
    "QoSEngine",
    "TokenBucket",
    "WREDQueue",
    "default_qos_engine",
    "get_qos_engine",
    "parse_dscp",
    "parse_precedence",
]


def __getattr__(name: str):
    module_path = _EXPORTS.get(name)
    if module_path is not None:
        value = getattr(import_module(module_path), name)
        globals()[name] = value
        return value
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


def __dir__():
    return sorted(set(globals()) | set(__all__))
