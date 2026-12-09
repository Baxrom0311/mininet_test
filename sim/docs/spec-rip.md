# spec-rip — OPNET Modeler 14.5 RIP (`rip_v3` / `rip_udp_v3` / `rip_ng`)

Behaviour specification for a from-scratch NetLab `rip` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/rip/`,
`~/opnet_std/std/include/`). Everything below is a paraphrase in our own words; no OPNET text,
code, comment or model file is reproduced. Identifier names (states, events, attributes,
statistics, packet fields, constants) are kept verbatim, because our implementation must expose
the same names — that is a fact about the interface we have to reproduce, not copied prose.

The reader is an engineer who will implement RIP in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

> STATUS: draft in progress. Sections marked `<!-- UNWRITTEN -->` are not yet filled.

## Table of contents

1. Source tags
2. Model hierarchy: what runs where
3. Constants and data structures
4. `rip_v3` — root process state table
5. `rip_udp_v3` — UDP-binding child process state table
6. Packet format: `rip_message2` (RIPv1 and RIPv2)
7. ICIs and the UDP interface
8. Route table, metric handling and route selection
9. Timers: update, timeout, garbage collection, triggered-update holddown
10. Output processing: split horizon, poison reverse, triggered updates
11. Input processing: Response and Request handling
12. Redistribution in and out
13. Failure recovery: node and link
14. Attributes: exact names, types, symbols and defaults
15. Statistics
16. Simulation log / notification messages
17. RIPng (`rip_ng`) — scope note
18. Deliberate simplifications versus RFC 1058 / RFC 2453
19. How this plugs into existing NetLab modules; missing `op_*` KPs
20. Acceptance tests
21. What I could not verify, and why

<!-- UNWRITTEN: all sections -->
