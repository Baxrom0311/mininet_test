"""OPNET link-layer / WAN / wireless port (slice l2-wan-wireless).

Everything here is either `native` (real Linux/OVS/Mininet behaviour), `emulated-technology`
(Linux has no such L2; rate/delay/loss/framing emulated with tc/netem) or `analytic`
(closed-form model, never random). See docs/opnet-study/port-l2-wan-wireless.md.
"""
