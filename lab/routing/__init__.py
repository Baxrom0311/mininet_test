"""NetLab Advanced Routing Engine:
- Segment Routing (SRv6 & SR-MPLS) with TI-LFA Sub-50ms FRR Protection
- BGP Looking Glass & Global Autonomous System (AS) Path Visualizer
"""

from importlib import import_module

_EXPORTS = {
    "SegmentRoutingEngine": "lab.routing.segment_routing",
    "SRv6Header": "lab.routing.segment_routing",
    "SRv6SID": "lab.routing.segment_routing",
    "SRMPLSSegment": "lab.routing.segment_routing",
    "TILFACalculator": "lab.routing.segment_routing",
    "SRPolicy": "lab.routing.segment_routing",
    "BGPLookingGlassEngine": "lab.routing.bgp_looking_glass",
    "BGPNeighbor": "lab.routing.bgp_looking_glass",
    "BGPRoute": "lab.routing.bgp_looking_glass",
    "BGPPathAttribute": "lab.routing.bgp_looking_glass",
    "AutonomousSystem": "lab.routing.bgp_looking_glass",
    "ASPathVisualizer": "lab.routing.bgp_looking_glass",
}

__all__ = [
    "SegmentRoutingEngine",
    "SRv6Header",
    "SRv6SID",
    "SRMPLSSegment",
    "TILFACalculator",
    "SRPolicy",
    "BGPLookingGlassEngine",
    "BGPNeighbor",
    "BGPRoute",
    "BGPPathAttribute",
    "AutonomousSystem",
    "ASPathVisualizer",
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
