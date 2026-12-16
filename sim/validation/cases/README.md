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

## Specifications: cases that do not exist yet

The files below are a different kind of document and are labelled as such in their own first line.
They are **specifications written before any reference data exists**, one per module that had no
OPNET comparison case at all as of 2026-12-17: `bgp`, `eigrp`, `isis`, `mpls`, `multicast`, `arp`,
`atm`, `framerelay`, `wireless`. None of them has a `ValidationCase` in `cases.cpp`, a runner, an
`analytic.ref` or an `opnet.ref`. Each says what topology and configuration is to be run on both
sides, which statistics are to be compared by their exact registered names and at what dimension,
what the acceptance band is and where that number comes from, what would make the case inconclusive
rather than failing, and what the case does **not** test.

They are written down in advance on purpose. `sim/docs/validation.md` section 8 step 5 requires a
seed list and a band to be declared before a capture, so that the history shows the order; these
files extend that discipline to the whole case definition. Several of them conclude that a quantity
a reader would expect to be compared **cannot** be - and say so in writing rather than carrying a
target that could never pass.

| file | module | the comparison, and its honest limit |
|---|---|---|
| `eigrp-line-convergence.md` | `eigrp` | five routers in a line, one AS, a link broken at 60 s: traffic rates, routing-table size and the forwarding table at three instants. Nearly deterministic on both sides - the protocol draws one jitter of at most 1e-5 s - so almost everything is exact. **Convergence duration is not comparable**: neither of our two Duration series is ever written |
| `isis-l1-l2-convergence.md` | `isis` | four routers, one level-1 area, five links, one failure: the forwarding tables at two instants and **nothing else**. The first case whose entire evidence would come through the OT routing-table channel. **No traffic comparison is possible**: the reference registers none of its nine declared statistics, so it writes no sample, and the PDU wire size is unsettled by a factor of up to nine. Corrects two claims of `sim/docs/spec-isis.md` section 18.1 |
| `bgp-two-as-prefix-exchange.md` | `bgp` | four routers, two ASes, one eBGP and two iBGP sessions, ten prefixes each: message counts per type index, and the Loc-RIB read through the OT channel. **Blocked structurally**: the `tcp`/`ip_encap` ICI mismatch means BGP has no real forwarding path, and a case on the relay stub is not a parity claim. **Convergence duration is impossible** - the four names are declared and never registered |
| `mpls-rsvp-te-signalling.md` | `mpls` | four label-switching routers in a line, one RSVP-TE LSP: Path and Resv message rates and the path, reservation and blockade state counts. **The data plane is unreachable** - `ip` never invokes the MPLS manager - so no label operation is observed. Asks for three repairs first, including `LSP.Setup Time (seconds)`, which is registered by a function nothing in `src/` calls |
| `igmp-pim-sparse-join.md` | `multicast` | a source, an RP, two routers and two receivers on two segments: the IGMP exchange, the PIM control and register traffic, and the replication ratio at the IP layer. **The four `IP Interface.*` names are not comparable** - a measured group/name composition mismatch plus the reference's background traffic in the same series - and the two network-wide convergence series are not registered here |
| `arp-resolution-and-ageing.md` | `arp` | four stations and a learning bridge, `eth-switched-lan`'s topology with a real IP stack, the cache timing out repeatedly. **ARP registers no statistic on either side** - not one - so the case is built entirely out of Ethernet and IP statistics, including a station nobody addresses whose received traffic is purely flooded ARP requests. **Blocked structurally**: ARP cannot run next to the real `ip` or `ethernet` modules today |
| `atm-aal5-pvc-switching.md` | `atm` | two hosts, one switch, one CBR PVC, AAL5, at a lossless uncongested point: the cell and AAL5 delays, the per-class delays, the cell-loss ratio and the switch's per-port rates. Our two process models against the reference's twenty-one, of which sixteen have no counterpart. **`ATM Switch.Cell Latency (secs)` is a different quantity under the same name**, the nine `ATM VC.*` names are never written, and the loaded regime is where four structural differences live, so it is named as not writable today |
| `framerelay-pvc-cir-policing.md` | `framerelay` | two FRADs and one switch, offered above Bc and below Bc+Be, so the policer tags and discards nothing: seventeen per-PVC numbers including the discard-eligible fraction recovered as a `mean` over a 0/1 status series. All 35 names attested verbatim, both directions. **The two network-wide series are not comparable** (scope and write trigger), and the reference installs its hops with in-band administrative frames our side does not model |
| `wlan-dcf-two-station.md` | `wireless` | two stations ten metres apart, no AP, clean channel: the load and throughput, one transmission attempt per frame, and the backoff distribution against the standard's own 15.5 slots. **Nine of the fourteen radio pipeline stages are WLAN-specific overrides whose sources are nowhere on this machine**, so the case is designed to make eleven of thirteen stages non-decisive and measures the two that are not. `radio receiver.signal/noise ratio (dB)` is a house name, attested nowhere |

**Clean-room check run on the nine.** `sim/tools/opnet/cleanroom_scan.py` was run over all nine
files against the whole of the reference install (`/home/user/opnet_std/std`, every tree). It
reports **96 overlapping windows and no other overlap**: every one of them is a run of words inside
a registered **statistic name**, except three that are runs of words inside an **attribute** name -
the Frame Relay switch's congestion-ladder thresholds, the ATM switch's ABR allowed-cell-rate
series, and EIGRP's K-value list. Statistic and attribute names are facts and have to be exact,
because the harness compares by name; there is no prose, code or comment overlap of any kind. That
is the same result, and the same explanation, as the check recorded in `sim/docs/atm.md`, whose 54
hits were all runs of words inside its per-class statistic-name tables.

Five of the nine - `eigrp`, `isis`, `atm`, `framerelay` and (bar two naming repairs) `wireless` -
are blocked only by mechanical work: a library on `netlab_validate`'s link line, a runner, a case
entry, a raised `--require-pass` and an EMA generator outside the repository. Four - `bgp`, `mpls`,
`arp`, and `multicast` for part of its compared set - are blocked by a structural gap that each file
names in its second section.

**Clean-room rule**, as everywhere under `sim/`: a note here may describe the reference
simulator's behaviour in our own words and quote numbers we measured, with their provenance. It may
not contain its model files, its project files or its documentation text.
