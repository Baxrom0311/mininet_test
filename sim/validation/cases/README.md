# Case notes

A validation case *is* `sim/modules/validate/src/cases.cpp`: the harness reads a `ValidationCase`
value and nothing else, and `tests/test_cases.cpp` recomputes every checked-in analytic number from
the case's own parameters. Nothing here is read by any program.

This directory holds the long form of a case's justification, for cases whose argument does not fit
in a comment: why each parameter has the value it has, why the operating point was chosen, how to
reach a different one, and the recipe for building the matching scenario inside the reference
simulator. One file per case, named after its id.

| file | case |
|---|---|
| `aloha-bus-collisions.md` | 120 transmit-only stations and one monitor on a shared bus, at three offered loads: which ALOHA the scenario realises and how that was established, the bands re-derived from the measured spread on both sides, and the second reading on collision behaviour - the one that found E-V6 confined to deference |
| `eth-coax-bus-csmacd.md` | shared coaxial Ethernet segment, four stations, collision-free operating point |
| `mm1-queue.md` | the textbook single-server queue: closed form, reference simulator and us on the same six numbers, and why the queue is M/G/1 rather than M/M/1 |
| `udp-app-throughput.md` | one application's traffic over UDP over IP across a router: the whole stack above the link |
| `rip-convergence.md` | RIP on a line of five routers: converged tables, a mid-run link break read while the poisoned routes are still held, update traffic |
| `ospf-convergence.md` | four routers in one OSPF area over five point-to-point links; one link fails at 120 s and the network re-converges |
| `ptp-link-throughput-delay.md` | one periodic source over one point-to-point link: the smallest case in the suite, and the one that settled how a duplex link statistic is named |

The other cases' arguments live in their `description`, `comment` and `opnet_note` fields and in
the `meta` lines of their reference file, which is enough for them; a case only needs a file here
once its justification is longer than that.

**Clean-room rule**, as everywhere under `sim/`: a note here may describe the reference
simulator's behaviour in our own words and quote numbers we measured, with their provenance. It may
not contain its model files, its project files or its documentation text.
