# spec-eigrp — OPNET Modeler 14.5 EIGRP (`eigrp` / `eigrp_as`) and the shared IGRP metric

OUTLINE ONLY — sections below are being filled in order. Marked **UNWRITTEN** where not yet done.

1. Model hierarchy: what runs where
2. Constants, enumerations and architectural values
3. `eigrp` — root process state table
4. `eigrp_as` — per-AS process state table and event dispatch
5. Interface table, neighbour discovery, hello/hold timers
6. Reliable transport (RTP) as OPNET actually models it
7. The composite metric: K1..K5, bandwidth/delay/load/reliability, scaling
8. Topology table, route table, DUAL
9. Active/passive state machine, queries, replies, SIA
10. Variance and unequal-cost load balancing
11. Split horizon, summarisation, auto-summary
12. Redistribution and external route data
13. Packet formats field by field
14. ICIs
15. Attributes and defaults
16. Statistics
17. Log messages and traces
18. Deliberate simplifications versus the RFC / Cisco EIGRP
19. How this plugs into existing NetLab modules; missing `op_*` KPs
20. Acceptance tests
21. What I could not verify, and why
