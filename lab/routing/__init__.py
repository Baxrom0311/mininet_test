"""NetLab Advanced Routing Engine:
- Segment Routing (SRv6 & SR-MPLS) with TI-LFA Sub-50ms FRR Protection
- BGP Looking Glass & Global Autonomous System (AS) Path Visualizer
"""

try:
    from lab.routing.segment_routing import (
        SegmentRoutingEngine,
        SRv6Header,
        SRv6SID,
        SRMPLSSegment,
        TILFACalculator,
        SRPolicy,
    )
except ImportError:
    pass

try:
    from lab.routing.bgp_looking_glass import (
        BGPLookingGlassEngine,
        BGPNeighbor,
        BGPRoute,
        BGPPathAttribute,
        AutonomousSystem,
        ASPathVisualizer,
    )
except ImportError:
    pass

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
