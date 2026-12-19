# spec-mpls — OPNET Modeler 14.5 MPLS with LDP and RSVP-TE

Behaviour specification for a future NetLab `mpls` module (MPLS forwarding plane, LDP, CR-LDP and
RSVP-TE signalling), written from a study of the real OPNET 14.5 standard model library installed
read-only on this machine (`/home/user/opnet_std/std/`). Everything below is a paraphrase in our
own words; no OPNET text, code or model file is reproduced. Names of states, attributes,
statistics, ICI fields, packet fields, constants and log messages are kept verbatim because our
implementation must expose the same names.

The reader is assumed to be an engineer implementing this on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

Clean-room note: the only strings reproduced verbatim are **identifiers** our implementation has to
expose for a results comparison to mean anything — state, attribute, statistic, field, ICI and
constant names, the short discard-reason labels that appear in IP's drop accounting
(`"Dropped by MPLS (no NHLFE for FEC)"`, `"Null0 next hop"`, `"Routing Loop"`), and the error label
`"Unknown LDP message type"`. Every log-message *body*, every code comment and every attribute
description is summarised in our own words: where this document says what a message says, it is a
paraphrase, and an implementer should write their own wording.

## Honesty convention

Every claim carries one of:

- **VERIFIED** — read directly out of the named file; the tag says which file and what was seen.
- **UNVERIFIED** — inferred, or read from a representation whose decoding is not certain. Every
  such claim is also listed in section 26.

This document has since been through an independent fact-check against the same installation by a
second reader who did not write it. Everything structural — the seven state tables, their
transition conditions and source/destination states, the constants, the packet and ICI field
tables, the message-size arithmetic and the acceptance-test numbers — was re-derived from the
sources rather than taken on trust. The claims that turned out to be wrong have been corrected in
place: the label free list is FIFO and not LIFO (section 4.2), the LDP session timers default to
-1.0 rather than 0.0 (section 18.4), `MPLS Parameters.Interface Information.Status` defaults to
Disabled (section 18.3), `Maximum Reservable BW` defaults to `100%` (section 18.5), the active LDP
peer reaches `operational` before the passive one (section 9.2), the CSPF-graph error message names
OSPF correctly (section 7.4), `LSP.Setup Time (seconds)` belongs to the RSVP process
(section 19.1), and the `Maximum Reservable BW` warning compares a bit rate against 75
(section 15.6). Five questions the first draft left open were settled from the sources and dropped
from section 26.

Source tags (all paths relative to `/home/user/opnet_std/std/`):

| tag | file and how it was read |
|---|---|
| `[mgr.c]` | `mpls/mpls_mgr.pr.c` (5002 lines, generated C of the root MPLS process; FSM block and forwarding functions read) |
| `[ldpmgr.c]` | `mpls/mpls_ldp_mgr.pr.c` (4000 lines) |
| `[ldptopo.c]` | `mpls/mpls_ldp_topo.pr.c` (1832 lines) |
| `[disc.c]` | `mpls/mpls_discovery_mgr.pr.c` (593 lines) |
| `[sess.c]` | `mpls/mpls_session_mgr.pr.c` (1053 lines) |
| `[lspmgr.c]` | `mpls/mpls_lsp_mgr.pr.c` (2256 lines) |
| `[lib.c]` | `mpls/mpls_lib_support.ex.c` (2182 lines; label information base) |
| `[sup.c]` | `mpls/mpls_support.ex.c` (2145 lines) |
| `[path.c]` | `mpls/mpls_path_support.ex.c` (1995 lines; CSPF and explicit routes) |
| `[notif.c]` | `mpls/mpls_notif_log_support.ex.c` (583 lines; log messages) |
| `[rsvp.c]` | `rsvp/rsvp.pr.c` (12620 lines) |
| `[rmsg.c]` | `rsvp/rsvp_msg_support.ex.c` (1906 lines) |
| `[rstate.c]` | `rsvp/rsvp_state_support.ex.c` (2693 lines) |
| `[rsup.c]` | `rsvp/rsvp_support.ex.c` (1297 lines) |
| `[rmem.c]` | `rsvp/rsvp_mem_support.ex.c` (1293 lines) |
| `[rlog.c]` | `rsvp/rsvp_log_support.ex.c` (1790 lines) |
| `[h.mpls]` | `include/mpls_support.h` (849 lines, read fully) |
| `[h.ldp]` | `include/mpls_ldp_support.h` (450 lines, read fully) |
| `[h.path]` | `include/mpls_path_support.h` (177 lines) |
| `[h.rsvp]` | `include/rsvp.h` (712 lines) |
| `[pk.ldp]` | `mpls/ldp_pdu.pk.m` (binary; field names, types, bit widths and the stored default decoded with a length-prefixed string tokenizer) |
| `[pk.rsvp]` | `rsvp/rsvp.pk.m` (same method) |
| `[ici]` | `mpls/mpls_dyn_lsps.ic.m`, `rsvp/rsvp_req.ic.m` (field lists readable as plain `name@type@default@` records) |
| `[prm]` | the binary `.pr.m` process-model files: attribute trees, enumeration symbol lists and defaults decoded with the same tokenizer |
| `[nd]` | `mpls/mpls_config.nd.m` (the `MPLS_Config` utility node model) |
| `[h.ip4]` | `include/ip_addr_v4.h` (the `IpT_Address` representation and its component macros) |
| `[te.c]` | `ip/ip_te_support.ex.c` (the shared traffic-engineering bandwidth resolver) |
| `[tpal.c]` | `tpal/tpal_api.ex.c` (`tpal_name_get` and the session primitives) |
| `inferred` | not directly visible; derived from behaviour. Always also marked UNVERIFIED. |

Table of contents

1. Model hierarchy: what runs where
2. Constants, enumerations and architectural values
3. `mpls_mgr` — the root MPLS process
4. The label information base and the label-stack operations
5. FEC classification and the TE FEC attributes
6. Static and dynamic LSPs
7. `mpls_ldp_mgr` — the LDP manager
8. `mpls_discovery_mgr` — LDP discovery
9. `mpls_session_mgr` — the LDP session
10. `mpls_lsp_mgr` — per-LSP label distribution
11. `mpls_ldp_topo` — topology-driven LDP
12. The LDP PDU and its TLVs
13. `rsvp` — the RSVP-TE process
14. RSVP messages and objects
15. RSVP-TE algorithms
16. CSPF and the constraint attributes
17. Timers
18. Attributes and defaults
19. Statistics
20. Log messages
21. The IP forwarding path and the QoS/EXP mapping
22. LSP protection and rerouting
23. Deliberate OPNET simplifications versus the RFCs
24. How this plugs into our modules, and the `op_*` KPs we still need
25. Acceptance tests
26. What could not be verified
27. Implementation notes (wave 4, the `mpls` module)

---

## 1. Model hierarchy: what runs where

### 1.1 Process models

VERIFIED `[mgr.c] [ldpmgr.c] [disc.c] [sess.c] [lspmgr.c] [ldptopo.c] [rsvp.c]` — the generated C
of each of these process models exists and each contains exactly one FSM block, so each is a
distinct process model.

| process model | kind | role |
|---|---|---|
| `mpls_mgr` | root process of the node's `mpls` processor module, one per MPLS node | owns the label information base (one label space per interface, or one global one), performs push/pop/swap, writes the LSP and flow statistics, parses the static LSP configuration, and starts the dynamic-LSP signalling protocol. `[mgr.c]` |
| `mpls_ldp_mgr` | root process of the node's `ldp` processor module | LDP/CR-LDP manager: opens the UDP and TCP service, spawns and dispatches to the discovery, session, per-LSP and topology children, holds the hello-adjacency and session tables. `[ldpmgr.c]` |
| `mpls_discovery_mgr` | dynamic child of `mpls_ldp_mgr` | sends link and targeted LDP hellos and maintains hello adjacencies. `[disc.c]` |
| `mpls_session_mgr` | dynamic child of `mpls_ldp_mgr`, one per peer | the LDP session state machine over TCP (Initialization, KeepAlive). `[sess.c]` |
| `mpls_lsp_mgr` | dynamic child of `mpls_ldp_mgr`, one per LSP being signalled | the downstream-on-demand label-distribution state machine for one CR-LSP. `[lspmgr.c]` |
| `mpls_ldp_topo` | dynamic child of `mpls_ldp_mgr`, one per node | topology-driven (unsolicited downstream) LDP: label mappings for IGP prefixes. `[ldptopo.c]` |
| `rsvp` | root process of the node's `rsvp` processor module | RSVP and RSVP-TE: Path/Resv state blocks, admission control, refresh and cleanup timers, label distribution for TE tunnels. `[rsvp.c]` |
| `mpls_config` | the single processor module of the `MPLS_Config` utility node | holds the network-wide FEC specifications, traffic-trunk profiles, EXP maps and the LSP specification file. `[nd] [prm]` |

VERIFIED `[nd]` — the `MPLS_Config` node model declares exactly one processor module named
`mpls_config` running the process model `mpls_config`, with `machine type` = `Utilities`, and
promotes five node attributes (section 18.1).

### 1.2 Invocation model: MPLS is *called*, not interrupted

This is the single most important structural fact for our port.

VERIFIED `[mgr.c]` — `mpls_mgr`'s `wait` state exit executive does **not** read a packet from a
stream. It calls `op_intrpt_code ()` for the interrupt code and `op_pro_argmem_access ()` to pick
up an argument-memory block of type `MplsT_Invoke_Info`, whose two members are an
`MplsT_Invoke_Type` and a `void*`:

- `MplsC_Invoke_Packet_Arrival` (= 1) — the `void*` is a `Packet*`; MPLS is being asked to forward
  that packet.
- `MplsC_Invoke_Fail_Rec` (= 2) — the `void*` is an `IpT_Observer_Client_Info*`; a failure or
  recovery notification.

VERIFIED `[h.mpls]` — `MplsT_Invoke_Type` has exactly three enumerators, `MplsC_Invoke_Invalid`
= 0, `MplsC_Invoke_Packet_Arrival` = 1, `MplsC_Invoke_Fail_Rec` = 2.

So the IP forwarding process (`ip_dispatch`) invokes `mpls_mgr` synchronously, inside IP's own
event, through the equivalent of our `Process::invoke`. MPLS hands a packet back to IP by
*delivering* it to its own module's input stream (`op_pk_deliver (pkptr, my_objid, instrm)`), i.e. a
self-delivery on the stream the packet came in on, so IP picks it up as an ordinary arrival.
VERIFIED `[mgr.c]`, function `mpls_mgr_deliver_pkt_to_ip`.

### 1.3 The LDP/RSVP transport attachment

VERIFIED `[h.ldp]` — LDP uses port `MPLSC_LDP_PORT_NUMBER` = 646 for both its UDP (discovery) and
TCP (session) connections. The discovery, session and LSP children each carry an `out_strm` and an
`in_strm` in their invocation structures (`MplsT_LDP_Discovery_Info`, `MplsT_LDP_Session_Info`,
`MplsT_LSP_Manager_Info`, `MplsT_LDP_Topo_Info`), documented in the header as the outgoing stream
from LDP to TPAL and the incoming stream from TPAL to LDP. So LDP speaks to TPAL (the
transport-adaptation layer described in `sim/docs/spec-tcp.md` section 12), not directly to UDP or
TCP.

VERIFIED `[mgr.c]` — `mpls_mgr` finds the LDP module with
`mpls_support_process_module_id_get (node_objid, "ldp")` and wakes it with a remote interrupt at
the current time whose code is `MplsC_LDP_Invoke_Intrpt` (= 102).

VERIFIED `[h.mpls]` — the three interrupt codes `mpls_mgr` uses towards the signalling protocols:
`MplsC_Ingress_Ler_Intrpt` = 100, `MplsC_Rsvp_TE_Intrpt` = 101, `MplsC_LDP_Invoke_Intrpt` = 102.

---

## 2. Constants, enumerations and architectural values

### 2.1 Label values and the shim header

All VERIFIED `[h.mpls]` unless noted:

| name | value | meaning |
|---|---|---|
| `MPLSC_MAX_RESERVED_LABEL` | 15 | labels 0..15 are reserved (RFC 3032) |
| `MPLSC_NULL_LABEL` | 3 | the label an egress advertises so that the penultimate hop pops |
| `MPLSC_FRR_DUMMY_LABEL` | 3 | same numeric value, used as a placeholder in fast reroute |
| `MPLSC_IPV6_LABEL` | 2 | bottom label for 6PE |
| `MPLSC_Label_Invalid` `[h.ldp]` | -1 | |
| `MplsC_Label_Not_Used` | -1 | |
| `MplsC_New_NHLFE` | -1 | |
| `NHLFE_INDEX_NOT_SET` `[mgr.c]` | -1 | |
| `MplsC_Shim_Header_Size` | **32** | bits *per label stack entry* |
| `MPLSC_VPN_LABEL_SPACE_INDEX` | 0 | |
| `VPNs_LSP` | -100 | |

### 2.2 FEC "unspecified" sentinels

VERIFIED `[h.mpls]`: `Unspecified_Int` = -1, `Unspecified_Address` = 0, `No_Match_Int` = -2,
`MplsC_Default_Tos` = -1, `MplsC_Default_Protocol` = -1, `MplsC_Default_Src_Port` = -1,
`MplsC_Default_Dest_Port` = -1, `MplsC_Default_Remark_Value` = -1,
`MplsC_Uninitialized_FEC` = null pointer.

### 2.3 Traffic-trunk defaults

VERIFIED `[h.mpls]`: `MplsC_Default_Traffic_Class` = **184** (the DSCP byte of EF, i.e. DSCP 46
shifted left by 2), `MplsC_Default_MBR` = `MplsC_Default_ABR` = `MplsC_Default_MBS` = **32000**
(max bit rate and average bit rate in bit/s, max burst size in bits).

### 2.4 LSP weights

VERIFIED `[h.mpls]`: `Backup_LSP_Weight` = -1, `Failed_LSP_Weight` = -2. The sign convention is the
load-balancing selector's contract: weight >= 0 means an operational primary LSP that takes that
fraction of the traffic, -1 means an operational backup, -2 means the LSP has failed.

### 2.5 Enumerations

VERIFIED `[h.mpls]`:

```
MplsT_Node_Type      : MplsC_Node_Type_Ingress, MplsC_Node_Type_Egress, MplsC_Node_Type_Transit   (0,1,2)
MplsT_Label_Operation: Label_Operation_Push, Label_Operation_Pop, Label_Operation_Swap            (0,1,2)
MplsT_Object_Type    : MplsC_FEC, MplsC_Trunk, MplsC_LSP                                          (0,1,2)
MplsT_TC_Action      : MplsC_TC_Action_Discard, _Shape, _Transmit, _Transmit_Remarked             (0..3)
MplsT_Tunnel_Type    : MplsC_Lsp_Tunnel, MplsC_Bypass_Tunnel, MplsC_VPN_Tunnel                    (0,1,2)
MplsT_Mem_Category   : MplsC_Mem_Category_Traffic_Trunk, _Traffic_Profile, _Policy_Action         (0,1,2)
MplsT_Bypass_Tunnel_Err_Code:
        MplsC_Not_Nhop_Nnhop = 0, MplsC_Not_Nnhop = 1, MplsC_Not_Enough_BW = 2,
        MplsC_Egress_Not_GLA = 3, MplsC_Bypass_Does_Not_Exist = 4
```

`MplsT_Lsp_Type` is a **bit field**, not a dense enum (VERIFIED `[h.mpls]`):

| name | value |
|---|---|
| `MplsC_Lsp_Type_Unspec` | 0 |
| `MplsC_Lsp_Type_Elsp` | 0x0001 |
| `MplsC_Lsp_Type_Llsp` | 0x0002 |
| `MplsC_Lsp_Type_Static` | 0x0003 |
| `MplsC_Lsp_Type_Dyn_Elsp` | 0x0010 |
| `MplsC_Lsp_Type_Dyn_Llsp` | 0x0020 |
| `MplsC_Lsp_Type_Dynamic` | 0x0030 |

with the two predicates `MPLS_IS_STATIC_LSP(t) = (t & 0x000F)` and
`MPLS_IS_DYNAMIC_LSP(t) = (t & 0x00F0)`. Note the consequence our implementation must reproduce:
`MplsC_Lsp_Type_Static` (0x0003) tests true for *both* static masks, and `MplsC_Lsp_Type_Dynamic`
(0x0030) for both dynamic masks.

### 2.6 Signalling protocol selector and failure codes

VERIFIED `[h.mpls]`: `MPLSC_LSP_SIGNALING_PROTOCOL_CR_LDP` = 0,
`MPLSC_LSP_SIGNALING_PROTOCOL_RSVP` = 1; `MPLSC_LSP_FAILURE` = 0, `MPLSC_LSP_RECOVERY` = 1.
VERIFIED `[mgr.c]`: inside `mpls_mgr` two *local* codes `LSP_FAILURE` = -1 and `LSP_RECOVERY` = -2
are used as object-index markers in the failure/recovery path — a different numbering from the two
header constants, so our port must keep the two name spaces apart.

VERIFIED `[mgr.c]`: the node-role constants `LER` = 0, `LSR` = 1, `Not_Mpls_Node` = 2, and the
hop-position constants `First_Node` = 0, `Last_Node` = 1, `Intermediate_Node` = 2.

### 2.7 Binding types

VERIFIED `[h.mpls]`: `Bind_NHLFE_To_FEC` = 0, `Bind_NHLFE_To_Label` = 1; link direction
`One_Directional` = 0, `Dual` = 1.

---

## 3. `mpls_mgr` — the root MPLS process

### 3.1 State table

VERIFIED `[mgr.c]` — exactly four states, two of which are pure one-event delays. State indices are
the ones in the generated FSM table.

| # | state | kind | enter executive |
|---|---|---|---|
| 1 | `init` | forced | initialise state variables; initialise the notification log; parse the static LSPs that pass through this node from the LSP specification file; decide once whether this run has routed background utilisation and, if so, register an end-of-simulation callback that writes the background-utilisation statistics |
| 3 | `pre_init_wait` | unforced | schedule a self interrupt at the current time (zero delay) |
| 2 | `init_wait` | unforced | schedule a self interrupt at the current time (zero delay) |
| 0 | `wait` | unforced | (empty) |

| from | to | condition | action |
|---|---|---|---|
| `init` | `pre_init_wait` | default (forced) | — |
| `pre_init_wait` | `init_wait` | default | — (exit executive empty) |
| `init_wait` | `wait` | default | see section 3.2 |
| `wait` | `wait` | `FAIL_REC` | `LSP_FAIL_REC` |
| `wait` | `wait` | default | `mpls_mgr_packet_process ()` |

VERIFIED `[mgr.c]` — the two macros: `FAIL_REC` is `(intrpt_code < IPC_OBSERVER_INTRPT_LIMIT)` and
`LSP_FAIL_REC` is `mpls_mgr_lsp_failure_recovery (intrpt_code)`. The conditions are evaluated in
the order (`FAIL_REC`, default), so any interrupt code at or above the IP-observer limit falls
through to the forwarding path.

So the whole model is: two zero-delay self interrupts to let IP and the IGPs finish their own
initialisation, then one absorbing state re-entered on every invocation.

### 3.2 `init_wait` exit executive (the ordering our port must copy)

VERIFIED `[mgr.c]`, in this exact order:

1. Call `mpls_dynamic_lsps_signaling_protocol_invoke ()`; it returns whether CR-LDP was started.
2. If CR-LDP was **not** started and the node's `ldp_topo_enabled` flag is set, look up the `ldp`
   module and send it a remote interrupt at the current time with code
   `MplsC_LDP_Invoke_Intrpt`. So topology-driven LDP is only started when CR-LDP signalling did not
   already claim the LDP process.
3. Count the LSP path objects that *start* at this node
   (`op_topo_assoc_count (node, OUT, PATH)`). If that count is greater than zero, parse this node's
   traffic-engineering configuration (`mpls_mgr_lsps_parse ()`) — that is what makes the node an
   ingress LER.
4. Register with the IP observer for *all* failure/recovery interrupts
   (`IPC_INTRPT_TYPE_FAILREC_ALL`).

### 3.3 `mpls_mgr_packet_process` — the forwarding decision

VERIFIED `[mgr.c]` (function at line 850). Pseudocode in our own words:

```
process(invocation):
    pkt = the packet from the invocation argument; if none, return
    ici = packet's ICI                                   # format ip_rte_ind_v4
    f   = ici."rte_info_fields"                          # IpT_Rte_Ind_Ici_Fields
    in_iface    = f.intf_recvd_index
    space_index = in_iface                               # label space selector
    instrm      = f.instrm
    fec_name    = f.mpls_fec_name                        # IP already classified
    vrf_name    = f.pe_vrf_name

    if NOT pkt has field "MPLS Shim Header":             # ---- unlabelled arrival
        ls = label_space(space_index)
        if fec_name != null and ls != null:
            # (a) background-utilisation tracer packets with more than one primary LSP:
            #     split the tracer by LSP weight, one copy per primary NHLFE, each copy
            #     forced to label operation PUSH, then destroy the original
            # (b) normal case:
            nhlfe, trunk = lookup_FEC(ls, fec_name)
            if nhlfe == null:
                drop with reason "Dropped by MPLS (no NHLFE for FEC)"; return
            action = trunk ? traffic_conformance_check(pkt, trunk) : TRANSMIT
            if action == DISCARD: drop; return
            # SHAPE falls through to TRANSMIT (section 23 — shaping is not implemented)
            nhlfe.label_operation = (nhlfe.outgoing_label != MPLSC_NULL_LABEL) ? PUSH : POP
            traffic_class = trunk ? trunk.pkt_traffic_class : pkt.fields.tos
            forward(nhlfe, pkt, shim = null, traffic_class)
        else if this node is a PE and vrf_name != null:
            vpn_packet_process(vrf_name)                 # BGP/MPLS VPN, out of scope here
        else:
            deliver pkt back to IP on instrm
    else:                                                # ---- labelled arrival
        shim = pkt."MPLS Shim Header"                    # list; head = top of stack
        ls   = label_space(in_iface)
        top  = shim.head; label = top.label
        nhlfe = (label == MPLSC_NULL_LABEL or label == MPLSC_IPV6_LABEL)
                ? null : lookup_label(ls, label)
        while nhlfe == null and |shim| > 1:              # pop through labels we do not know
            shim.remove_head()
            top = shim.head; label = top.label
            nhlfe = (label == MPLSC_NULL_LABEL) ? null : lookup_label(ls, label)
        traffic_class = phb_from_exp(nhlfe && nhlfe.exp_to_phb ? nhlfe.exp_to_phb
                                                               : node_exp_to_phb_map, top.exp)
        bypass_used = false
        if nhlfe != null and nhlfe.lsp_status == false:  # LSP dead beyond this hop
            nhlfe = bypass_tunnel_nhlfe(nhlfe)           # may be null
            bypass_used = (nhlfe != null)
        if nhlfe != null:
            if   nhlfe.outgoing_label == MPLSC_NULL_LABEL: nhlfe.label_operation = POP
            elif bypass_used:                             nhlfe.label_operation = PUSH
            else:                                         nhlfe.label_operation = SWAP
        forward(nhlfe, pkt, shim, traffic_class)
```

Four behaviours here are worth stating explicitly because they are easy to get wrong.

- **The FEC classification is done by IP, not by MPLS.** MPLS receives the FEC *name* already
  computed, in the `mpls_fec_name` field of the IP routing-indication ICI. VERIFIED `[mgr.c]`.
- **Penultimate hop popping is expressed as "the NHLFE's outgoing label is 3".** There is no
  separate PHP flag: an egress LSR advertises `MPLSC_NULL_LABEL` = 3 upstream, so the penultimate
  hop stores an NHLFE whose outgoing label is 3, which both lookups turn into a POP. VERIFIED
  `[mgr.c]`.
- **An unknown top label is popped, not dropped**, as long as at least two entries remain on the
  stack. VERIFIED `[mgr.c]`. If the search ends with no NHLFE, the packet goes back to IP
  (section 3.4).
- **An ingress FEC whose NHLFE already carries label 3 produces a POP on an unlabelled packet.**
  VERIFIED `[mgr.c]`. That is the single-hop-LSP case: the ingress is also the penultimate hop, so
  it pushes nothing.

Note also, VERIFIED `[mgr.c]`: the label operation is written **into the shared NHLFE record**
before forwarding, not carried beside the packet. That is a mutable-shared-state shortcut we must
*not* copy literally; our port stores the operation in the per-packet forwarding state. The
observable behaviour is the same because the invocation is synchronous and non-reentrant.

### 3.4 `mpls_mgr_packet_forward` — push / pop / swap

VERIFIED `[mgr.c]` (function at line 1455). `state` is
`{ pkt, nhlfe, shim, traffic_class, in_iface, instrm }`.

```
forward(state):
    bottom_label = MPLSC_NULL_LABEL               # the value the egress-PE lookup gets when
                                                  # a POP runs on an already-empty stack
    if state.nhlfe == null:
        deliver the packet back to IP on state.instrm; return

    if background utilisation is active in this run:
        if nhlfe has no bgutil routed state and the packet is a tracer:
            create a bgutil routed state for the NHLFE (units bit/s, no scaling)
        if nhlfe.lsp_name not yet in the used-NHLFE table:
            nhlfe.ref_count += 1; append to the used list and the hash table

    ipf = pkt."fields"                            # IpT_Dgram_Fields

    switch nhlfe.label_operation:

      PUSH:
        if state.shim == null:
            shim = new empty stack
            if pkt has the 6PE flag set:
                push { label = MPLSC_IPV6_LABEL (2), ttl = ipf.ttl }      # bottom label
        else:
            shim = state.shim                     # pushing onto an existing stack
        e.label = nhlfe.outgoing_label
        e.exp   = exp_from_phb(nhlfe.exp_to_phb ?: node_map, state.traffic_class)
        e.ttl   = (shim non-empty) ? shim.head.ttl : ipf.ttl
        e.ttl  -= 1
        if e.ttl <= 0: drop (see the TTL rules below)
        shim.push_front(e)
        set the shim header field on the packet          # this is what resizes it, section 4.4
        set the packet's "MPLS Info" field to { tx_time = now }
        write the ingress ("in") statistics (section 19)
        forward_to_iface = true

      POP:
        n = |state.shim|
        if n > 0:
            e = state.shim.pop_front()
            bottom_label = e.label                # remembered for the egress-PE lookup
            temp_ttl = e.ttl
            e.ttl -= 1
            if e.ttl <= 0: drop
            n -= 1
            pkt_delay = now - pkt."MPLS Info".tx_time
            write the egress ("out") statistics with pkt_delay (section 19)
        if n == 0:                                # stack is now empty
            if temp_ttl > -1: ipf.ttl = temp_ttl  # TTL comes back out of the label
            free the stack and remove the shim header field from the packet
            if nhlfe.outgoing_interface == -1:
                deliver the packet back to IP; forward_to_iface = false
            else:
                try the egress-PE/VRF lookup with bottom_label;
                if that fails, forward_to_iface = true
        else:                                     # more labels below
            new_top = state.shim.head
            new_top.ttl = temp_ttl
            new_top.ttl -= 1
            if new_top.ttl <= 0: drop
            set the shim header field again (resizes the packet)
            forward_to_iface = true

      SWAP:
        e = state.shim.head
        e.label = nhlfe.outgoing_label
        e.exp   = exp_from_phb(nhlfe.exp_to_phb ?: node_map, state.traffic_class)
        e.ttl  -= 1
        if e.ttl <= 0: drop
        set the shim header field again
        forward_to_iface = true

    # one TTL check for all three paths
    if ipf.ttl <= 0 or (a top entry exists and its ttl <= 0):
        drop with the TTL-expiry notification; return
    if forward_to_iface:
        forward on nhlfe.outgoing_interface towards nhlfe.next_hop_address
```

TTL rules, all VERIFIED `[mgr.c]`:

1. On a **push onto an existing stack** the new entry inherits the TTL of the entry that was on top
   (not the IP TTL), then decrements. On a push onto an empty stack it inherits the IP TTL, then
   decrements.
2. On a **pop** the popped entry's TTL is captured *before* its own decrement (`temp_ttl`), the
   popped entry is then decremented and tested, and `temp_ttl` — the **un**decremented value — is
   what propagates:
   - labels remain below: the new top entry is set to `temp_ttl` and then decremented once, so the
     observable label TTL falls by exactly 1 per pop;
   - the stack empties: the IP TTL is set to `temp_ttl` with **no** decrement at all, so a packet
     leaving the MPLS domain keeps the TTL the last label carried.

   The popped entry's own decrement therefore never reaches the packet; it only feeds the drop
   test, which means the same value is tested twice (once as `temp_ttl - 1` on the discarded entry
   and once as `temp_ttl - 1` on the new top). The consequence our port must reproduce: a pop that
   empties the stack **does not decrement anything**, and a packet whose last label had TTL 1 is
   dropped even though the stack is about to empty. Section 23 records this as a deviation.
3. On a **swap** only the top entry's TTL is decremented; the IP TTL is untouched.
4. The IP TTL is restored from the label only on the pop that empties the stack.
5. The drop test is `<= 0`, not `== 0`, and it is applied to both the IP TTL and the top label TTL
   after the operation.
6. **The drop paths leak the label-stack entry pointer.** VERIFIED `[mgr.c]`: on a push or a pop
   whose decremented entry reaches zero, OPNET frees that entry and breaks out of the switch without
   clearing the local pointer, so the common post-switch test re-reads freed memory. In practice the
   freed bytes still hold the zero and the packet is dropped, which is the intended outcome. Our
   port must set the pointer to null on those paths and reach the same drop decision by construction
   rather than by luck.

### 3.5 Forwarding onto the outgoing interface

VERIFIED `[mgr.c]`, `mpls_mgr_forward_packet_on_interface`:

- Outgoing interface index `IPC_INTF_TBL_INDEX_NULL0` means discard with reason
  `"Null0 next hop"`. The value is **-10**, and `IPC_INTF_TBL_INDEX_LDP_BIND` (section 11.7) is
  **-30**; both are IP's own interface-table sentinels, declared in `ip_rte_support.h`. Our port
  must not keep private copies of them — an earlier version of this module declared -2 and -3, so
  the discard could never fire on a next hop IP had really marked, and the test that covered it
  built its NHLFE with the module's own wrong value. The constants live in the ip module
  (`netlab::ip::kIfaceNull0`, `kIfaceLdpBind`), which is what writes them.
- The IP routing-indication ICI fields are filled from the outgoing interface record:
  `output_intf_index`, `interface_type`, `outstrm`, `outslot`, `output_mtu`, `iface_speed`,
  `output_subintf_index`, and `next_addr` = the NHLFE's next hop.
- If the IP record-route option is present on the packet, MPLS appends a record-route entry that
  carries **the interface address plus the label and EXP value it just wrote** (or two "undefined"
  markers if there is no label entry). This is how OPNET's traceroute can show the label stack.
- If the outgoing interface has a QoS output process, MPLS builds an `ip_qos_info` ICI with
  `incoming_iface`, `pkt_txtype` = 1 (unicast), `traffic_class`, `next_addr`, `minor_port` and
  `outstrm`, and invokes that process. Otherwise it calls IP's direct interface-forward helper.

---

## 4. The label information base and the label-stack operations

### 4.1 The three tables of one label space

VERIFIED `[h.mpls]` (`MplsT_Label_Space`) and `[lib.c]` (`mpls_label_space_create`):

| member | representation | indexed by | holds |
|---|---|---|---|
| `flm_table_ptr` | string hash table, created with 20 buckets / 1000 expected items | FEC name string | `MplsT_Label_Info*` — the **FTN** (FEC-to-NHLFE map), used at an ingress LER |
| `ilm_table_ptr` | dense vector | incoming label value | `MplsT_Label_Info*` — the **ILM**, used at transit and egress |
| `nhlfe_table_ptr` | dense vector | NHLFE index | `MplsT_NHLFE*` |
| `freed_labels_lptr` | list | — | labels available for reuse |
| `next_available_max_label` | integer | — | next never-used label |
| `bypass_tunnels_hash_table_ptr` | string hash table | LSP name | the NHLFE of a bypass tunnel |

`MplsT_Label_Info` is `{ label, fec, traffic_trunk_instance_ptr, nhlfe_lptr }` — one label or FEC
maps to a *list* of NHLFEs, which is what makes load balancing and backup LSPs possible. VERIFIED
`[h.mpls]`. The list elements are not NHLFEs but `MplsT_NHLFE_Info` =
`{ nhlfe_index, weight, original_weight, lsp_objid, lsp_name[256] }`. VERIFIED `[h.mpls]`.

Whether a node has one label space per interface or one global one is an IP-module property
(`ip_mpls_label_space_is_global`), and `mpls_label_space_handle_get (ip_module_data, in_iface)`
resolves it. VERIFIED `[lib.c]`.

### 4.2 Label allocation

VERIFIED `[lib.c]`:

```
label_space_create():
    flm = string_hash(20, 1000); ilm = empty vector; nhlfe = empty vector; freed = empty list
    for L in 0 .. MPLSC_MAX_RESERVED_LABEL (= 15):
        allocate_static(L)                       # pre-creates ILM entries 0..15
    next_available_max_label = MPLSC_MAX_RESERVED_LABEL + 1      # = 16

allocate_new():
    if freed is not empty:
        L = freed.pop_front(); reuse the existing ILM entry at index L
    else:
        L = next_available_max_label; next_available_max_label += 1
    if there is no ILM entry for L:
        create { label = L, fec = uninitialised, nhlfe_lptr = empty list }
        and append it to the ILM vector
    return L
```

So **the first dynamically allocated label in any label space is 16**, labels are handed out
strictly increasing while the freed list is empty, and freed labels are reused **FIFO**: `mpls_label_free`
appends the freed label at the *tail* of the free list and `mpls_new_label_allocate` takes it from the
*head*, so the oldest freed label comes back first. VERIFIED `[lib.c]`.

VERIFIED `[lib.c]`. One detail of reuse is worth stating, because an earlier draft of this
specification had it wrong and called it a reference defect: `mpls_label_free` does free the ILM
entry's NHLFE-binding list and leave the pointer null, and the reuse branch of
`mpls_new_label_allocate` does skip entry creation — but the bind itself recreates the list when it
finds it null (`mpls_nhlfe_bind`, `[lib.c]`), so a reused label comes back usable. Our port keeps
the same property: a label taken off the free list has an ILM entry with an empty binding list, and
the next bind fills it. The free list is effectively never exercised in the shipped models.

`allocate_static(L)`, used for configured static labels, increments `next_available_max_label` on
every call and, if `L` is beyond the current end of the ILM vector, appends a *null* placeholder
entry and recurses until the vector is long enough. UNVERIFIED consequence: configuring a large
static label both pads the ILM with null entries and pushes `next_available_max_label` up by one
per recursion step, so the first dynamic label after static configuration is not simply
`max(static) + 1`. Listed in section 26.

### 4.3 NHLFE selection: load balancing

VERIFIED `[lib.c]`. Two selectors exist, and **which one runs depends on the table, not on
configuration**: the FTN lookup (`mpls_nhlfe_from_fec_find`, used for an unlabelled arrival at an
ingress LER) calls the weighted selector, while the ILM lookup (`mpls_nhlfe_from_label_find`, used
for a labelled arrival) calls the simple one — the weighted call there is present but commented out,
with a note doubting the renormalisation code. So load balancing happens only at the ingress; a
transit LSR always takes the tail of its NHLFE list. Both selectors take the NHLFE-info list of one
FEC or label.

```
simple_selection_function(list):
    if list is empty: return -1
    return list.tail.nhlfe_index                 # the TAIL, i.e. the most recently added

weighted_selection_function(list):
    r = uniform(0,1)                             # one draw from the uniform distribution
    total = 0
    for each entry in list order:
        if entry.weight >= 0:
            total += entry.weight
            if total >= r: return entry.nhlfe_index
    for each entry in list order:                # no primary matched: first operational backup
        if entry.weight == Backup_LSP_Weight (-1): return entry.nhlfe_index
    return -1
```

Two consequences for our port. First, the selector reads the weights as a probability split that
sums to 1.0, but the *configured* weights are a **ratio**: the model renormalises them, so two
primaries configured 1.0 and 1.0 each take half the traffic rather than the first taking everything.
The renormalisation runs in three places, and our port runs it in the same three (VERIFIED
`[lib.c]`, `[sup.c]`, `[mgr.c]`):

| when | divisor | written to |
|---|---|---|
| an NHLFE is bound to a FEC or to a label | the sum of `original_weight` over the entries with `weight >= 0` | `weight` of each such entry |
| an NHLFE binding is released | the same | the same |
| an LSP of the FEC fails or recovers (`mpls_mgr_lsp_weight_set`) | the sum of the **current** `weight` over the entries with `weight >= 0`, after the matched entries have been flipped | the same |

So after one of three primaries weighted 0.5 / 0.3 / 0.2 fails, the survivors are renormalised to
0.6 / 0.4 and the backup still takes nothing; the backup is reached only when no primary is left.
Second, a failed LSP (weight -2) is skipped by both loops, so when every primary is gone traffic
falls to the backup. The single uniform draw per packet is a determinism hazard — section 24 says
which RNG stream it must come from.

### 4.4 How the label stack changes the packet size

VERIFIED `[mgr.c]`, `mpls_dgram_shim_header_set`: whenever the stack is written back to the packet,
the field's size is set to `MplsC_Shim_Header_Size * |stack|` = **32 bits per entry**, and the field
is a structure field with copy and free callbacks. So a packet carrying three labels is 96 bits
larger than the bare IP datagram, and the size is recomputed (not incrementally adjusted) on every
push, pop and swap. The field is identified by the cached index `ip_dgram_shim_header_index`, i.e.
it is a field of the **IP datagram** packet format, not of a separate MPLS packet type; it is set
with the by-index field setter on the IP packet. VERIFIED `[mgr.c]`.

A label stack entry is `MplsT_Label_Stack_Entry` = `{ label, exp, selector, ttl }`, four integers.
VERIFIED `[h.mpls]`. Only `label`, `exp` and `ttl` are ever written in any file read; `selector` is
never written. UNVERIFIED: `selector` is presumably the RFC 3032 S (bottom-of-stack) bit, which
OPNET does not use because it derives "bottom of stack" from the list length. Listed in section 26.

### 4.5 The NHLFE record

VERIFIED `[h.mpls]`. The fields our implementation needs (the remainder are statistic handles):

| field | meaning |
|---|---|
| `next_hop_address` | IPv4 next hop |
| `outgoing_label` | label to push or swap in; the value 3 means "pop" |
| `outgoing_interface` | IP interface-table index; -1 means "hand the packet back to IP" |
| `label_operation` | push / pop / swap |
| `fec_lptr` | the incoming FECs mapped onto this NHLFE |
| `exp_to_phb_ptr` | per-LSP EXP-to-PHB map, or null to use the node map |
| `nhlfe_table_index` | its own index in the NHLFE vector |
| `lsp_objid`, `lsp_name[256]`, `lsp_dest_address` | identity of the LSP |
| `lsp_type` | the `MplsT_Lsp_Type` bit field |
| `bw` | bandwidth allocated to the LSP |
| `lsp_status` | **false means the LSP is dead beyond this hop**; the point of local repair uses this to switch to the bypass tunnel |
| `bypass_tunnel_name`, `bypass_nhlfe_ptr` | the bypass tunnel protecting this hop |
| `ref_count` | how many LSPs or FECs share this NHLFE |
| `link_flow_stat_index`, `in_flow_stat_index`, `out_flow_stat_index` | statistic indices |
| `last_in_stat_update_time`, `last_out_stat_update_time` | for the rate statistics |

---

## 5. FEC classification and the TE FEC attributes

### 5.1 The FEC name is a string

VERIFIED `[sup.c]`, `mpls_fec_compute`: a FEC is identified by a 512-byte string formatted as

```
"<tos>#<protocol>#<src_address>#<dest_address>#<src_port>#<dest_port>#<in_iface>"
```

with `tos`, `protocol`, `src_port`, `dest_port` and `in_iface` printed as signed decimals and the
two addresses as **unsigned 32-bit integers** (the raw IPv4 address value, not a dotted quad). A
null source or destination address range becomes `0.0.0.0` before formatting, i.e. the literal `0`.
Unspecified integer components are -1 (section 2.2) and an unspecified interface is -1.

VERIFIED `[h.ip4]`: `IpT_Address` is a plain `unsigned int` holding the address as
`(c0 << 24) | (c1 << 16) | (c2 << 8) | c3` — most significant octet first, as the accessor macro
`IP_ADDRESS_COMPONENT_GET(addr, i) = (addr >> (24 - 8*i)) & 255` shows. So 10.0.0.1 formats as
`167772161` and 10.0.1.1 as `167772417`. This settles the only open question acceptance test 4 had.

FEC identity in OPNET is therefore a seven-tuple matched by exact string equality in the FTN hash
table — there is no longest-prefix match and no mask. That is a large simplification versus
RFC 5036, where a FEC element is an address prefix; section 23 records it.

VERIFIED `[h.mpls]`: `MplsT_Fec_Info` is the configured form of the same seven-tuple,
`{ tos, protocol, src_addr_range_ptr, dest_addr_range_ptr, src_port, dest_port, in_iface, fec_name }`.
The ranges are `IpT_Address_Range`, so the configuration accepts a range but `mpls_fec_compute`
uses only the range's base `address` member. UNVERIFIED: whether any other code path uses the range
width; nothing in the files read does. Listed in section 26.

VERIFIED `[sup.c]`: `mpls_support_fec_info_create (tos, protocol, src_str_addr_range,
dest_str_addr_range, src_port, dest_port)` builds the record and immediately fills `fec_name` with
`mpls_fec_compute`, so the name is derived once at configuration time and then used as the key.

### 5.2 Traffic trunks and conformance

VERIFIED `[h.mpls]`:

```
MplsT_Traffic_Profile = { max_bit_rate, avg_bit_rate, max_burst_size, peak_burst_size }
                        # bit/s, bit/s, bits, bits
MplsT_Policy_Action   = { action: MplsT_TC_Action, remark_value }
MplsT_Traffic_Trunk   = { trunk_name, traffic_class, traffic_profile_ptr, policy_action_ptr }
MplsT_TT_Instance     = { traffic_trunk_ptr, last_packet_time, last_update_time,
                          bucket_size, peak_bucket_size, pkt_traffic_class }
```

Conformance is a **dual token bucket** (a committed bucket sized by `max_burst_size` and a peak
bucket sized by `peak_burst_size`), with `last_update_time` kept separately from `last_packet_time`
— the header states explicitly that the bucket update time need not equal the last successful send
time. The per-packet verdict is written into `pkt_traffic_class`, which is then what the forwarding
path uses as the packet's traffic class, so an out-of-profile packet can be *remarked* simply by
changing that value. `mpls_support_traffic_trunk_info_create (trunk_name, traffic_class, mbr, abr,
mbs, action, remark_value)` is the constructor, and `mpls_support_traffic_trunk_activate` turns a
trunk definition into a running instance. VERIFIED `[h.mpls]`.

VERIFIED `[sup.c]`, `mpls_support_traffic_conformance_check` — the exact arithmetic, which our port
must reproduce sample for sample:

```
conformance_check(pkt, inst) -> MplsT_TC_Action:
    now  = current time
    prof = inst.trunk.traffic_profile
    pol  = inst.trunk.policy_action
    size = total packet size in bits                       # op_pk_total_size_get
    dt   = now - inst.last_update_time
    inst.bucket_size      += prof.avg_bit_rate * dt        # committed bucket
    inst.peak_bucket_size += prof.max_bit_rate * dt        # peak bucket
    if inst.bucket_size      > prof.max_burst_size:  inst.bucket_size      = prof.max_burst_size
    if inst.peak_bucket_size > prof.peak_burst_size: inst.peak_bucket_size = prof.peak_burst_size
    inst.last_update_time = now                            # advanced on EVERY packet, conforming or not
    if size <= inst.peak_bucket_size and size <= inst.bucket_size:
        inst.bucket_size      -= size
        inst.peak_bucket_size -= size
        inst.last_packet_time = now
        inst.pkt_traffic_class = inst.trunk.traffic_class
        return TRANSMIT
    else:
        if pol.action == TRANSMIT_REMARKED and pol.remark_value != -1:
            inst.pkt_traffic_class = pol.remark_value
        else:
            inst.pkt_traffic_class = inst.trunk.traffic_class
        return pol.action
```

Five details that are easy to get wrong, all VERIFIED `[sup.c]`: the committed bucket fills at
`avg_bit_rate` and is capped by `max_burst_size` while the peak bucket fills at `max_bit_rate` and is
capped by `peak_burst_size`; both buckets must have room for the whole packet, so the verdict is the
**conjunction** of the two tests; a non-conforming packet consumes no tokens from either bucket;
`last_update_time` advances on every packet while `last_packet_time` advances only on a conforming
one, and `last_packet_time` is never read by this function; and the remark value is applied only
when the action is exactly `MplsC_TC_Action_Transmit_Remarked` *and* the remark value is not the
`MplsC_Default_Remark_Value` sentinel -1, otherwise the trunk's own traffic class is used and the
configured action is still returned.

### 5.3 TE bindings

VERIFIED `[h.mpls]`:

```
MplsT_TE_Binding = { binded_ifaces_lptr, binded_fecs_lptr, binded_trunk_name[256] }
```

A TE binding is the ingress LER's statement "traffic matching these FECs, arriving on these
interfaces, with this traffic trunk, goes onto this LSP". `mpls_support_ftn_build` takes exactly
that binding plus an NHLFE, a list of IP FECs, an LSP weight, the interface count and a
global-label-space flag, and writes the FTN entries. VERIFIED `[h.mpls]` (prototype) and `[lib.c]`
(definition).

VERIFIED `[lib.c]`, `mpls_support_ftn_build`: the function loops over the binding's **bound
interfaces** and builds one mapping per interface in both label-space modes. The label-space choice
decides only which *space* the mapping goes into — space 0 when the node allocates globally (with a
comment that the incoming interface is irrelevant to the space), the interface's own space
otherwise. The FEC **name**, on the other hand, always carries the bound interface in its seventh
field: the function copies the configured FEC record, writes the bound interface into `in_iface`
and recomputes the name with `mpls_fec_compute` before binding, because that is the name the
forwarding path computes for a packet arriving on that interface (section 5.1). Both signalling
protocols call it once per bound interface as well.

Three consequences for our port, all of them observable: with three bound interfaces there are
three FTN entries under three distinct names in either mode; a binding with no bound interface
installs nothing; and the FEC name the configuration happens to hold (whose seventh field is
whatever was configured, often -1) is never itself a key. An earlier draft of this section
described `mpls_support_new_ftn_add` — a different function, the IGP-shortcut path — and claimed
that a global label space builds exactly one mapping for the whole node. That was wrong and the
code written from it could not be reached by any arriving packet.

The coupling this leaves with the ip module: whatever IP puts in `mpls_fec_name` for an arriving
packet must carry the arrival interface in the seventh field, or no FTN entry will ever match.
Listed in `sim/docs/mpls.md`.

VERIFIED `[h.mpls]`: `mpls_support_registered_lsp_create (lsp_name, te_binding)` and
`mpls_support_registered_lsp_destroy (lsp_name)` keep a name-to-binding registry, and
`mpls_support_lsp_mappings_reset (label_space_table, lsp_name, lsp_status, ip_module_data)` is what
failure and recovery call to flip every mapping of one LSP.

---

## 6. Static and dynamic LSPs

### 6.1 Where LSPs come from

VERIFIED `[mgr.c]` — an LSP is an OPNET *path object* (`OPC_OBJTYPE_PATH`) of path type
"MPLS LSP". Each path object carries:

- an ordered hop list (`path_details_lptr`) of `MplsT_Static_Hop_Info` records, each naming a node;
- a `MplsT_Path_Attrs` attribute block whose members used here are `lsp_type`
  (`MplsT_Lsp_Type`), `tunnel_type` (`MplsT_Tunnel_Type`) and `lsp_active`.

A node discovers the LSPs that touch it by asking the path-support layer for the paths associated
with its own hierarchical name, and it discovers the LSPs that *start* at it by counting outgoing
path associations (section 3.2 step 3). VERIFIED `[mgr.c]`.

### 6.2 Static LSP parsing (`mpls_lsps_from_file_parse`)

VERIFIED `[mgr.c]` (function at line 413). Pseudocode:

```
parse_static_lsps():
    paths = paths of type "MPLS LSP" associated with this node's name
    if paths == null: return false
    for each path:
        attrs = path.path_attrs
        if attrs.lsp_type is neither MplsC_Lsp_Type_Elsp nor MplsC_Lsp_Type_Llsp:
            continue                     # only static E-LSPs and L-LSPs are parsed here
        found_any = true
        name_found = false
        hops = path.path_details
        for j, hop in enumerate(hops):
            if hop.node_name != this node's name: continue
            name_found = true
            # unidirectional case (directionality is hard-coded One_Directional)
            if   j == 0:              build NHLFE as MplsC_Node_Type_Ingress
            elif j == |hops| - 1:     build NHLFE as MplsC_Node_Type_Egress, then build the ILM
            else:                     build NHLFE as MplsC_Node_Type_Transit, then build the ILM
        if not name_found:
            end the simulation with a fatal configuration error whose first line names this node
            and the LSP it could not find itself in, and whose second line tells the user to check
            the static MPLS configuration
    return found_any
```

VERIFIED `[mgr.c]`: the local variable that selects uni- versus bidirectional parsing is
initialised to `One_Directional` and never assigned, so the bidirectional branch (which treats
`j == |hops|/2` as a second ingress and `j == |hops|/2 - 1` as a second egress) is **dead code** in
14.5. Our port should implement only the unidirectional walk and keep the bidirectional rule in
reserve. Listed in section 23.

VERIFIED `[mgr.c]`: a node that appears in an LSP's hop list but cannot find its own name ends the
simulation. Our port must raise a configuration error, not silently continue.

### 6.3 Which signalling protocol starts (`mpls_dynamic_lsps_signaling_protocol_invoke`)

VERIFIED `[mgr.c]` (function at line 3466):

```
invoke_signalling():
    if no path in the scenario has a dynamic lsp_type: return false
    for each path in the scenario-wide path list:
        if MPLS_IS_DYNAMIC_LSP(path.attrs.lsp_type) and not already invoked:
            proto = simulation-wide "LSP Signaling Protocol" attribute
            if proto == RSVP and this node's IP module has gateway_status == true:
                module = module of process "rsvp" in this node
                if module valid: remote interrupt now, code MplsC_Rsvp_TE_Intrpt (101)
            else if proto == CR-LDP:
                module = module of process "ldp" in this node
                if module valid: remote interrupt now, code MplsC_LDP_Invoke_Intrpt (102)
                                 and remember cr_ldp_invoked = true
            invoked = true; break                  # only the first dynamic LSP is examined
    return cr_ldp_invoked
```

Three behaviours to copy exactly, all VERIFIED `[mgr.c]`:

- The protocol choice is **scenario-wide**, read once, not per LSP.
- RSVP is only started on a node whose IP module is a **gateway** (router). A workstation or server
  never starts RSVP-TE for dynamic LSPs. CR-LDP has no such test.
- The loop breaks after the first dynamic LSP found, so the decision is made once per node.

### 6.4 Static LSP configuration attributes

VERIFIED `[prm]` (`mpls_mgr`) and `[mgr.c]` (the attribute names it reads): a static LSP's hop list
is configured through the LSP path object's `Path Details` compound, whose per-row attributes are
`Node Name`, `Interface In`, `Interface Out`, `Label In`, `Label Out` and `Label Operation`. The
LSP itself carries `LSP Type`, `LSP Tag`, `LSP Metric`, `Start Time`, `End Time`, `Traffic Mapping
Configuration`, `Primary LSPs`, `Backup LSPs`, `Configured Paths`, `Explicit Routes`, `Setup
Parameters`, `Recovery Parameters`, `Traffic Information`, `Traffic Trunk`, `Bandwidth`,
`Min Bandwidth`, `Max Delay`, `Hop Limit`, `Priority`, `Weight` and `Resource Class Strings`.
Full table with defaults in section 18.

---

## 7. `mpls_ldp_mgr` — the LDP manager

### 7.1 State table

VERIFIED `[ldpmgr.c]` — four states.

| # | state | kind | enter executive |
|---|---|---|---|
| 3 | `init` | forced | initialise state variables |
| 0 | `init1` | unforced | while fewer than `MPLSC_LOWER_LAYER_INIT_INTRPT_COUNT` = **6** lower-layer-init interrupts have been seen, schedule another self interrupt at **absolute simulation time `0.0`** (not a delay — the call is `op_intrpt_schedule_self (0.0, …)`, which only works because all of this happens at time 0) with code `MPLSC_LOWER_LAYER_INIT_WAIT` = -1, and count it (error-exit if the event cannot be scheduled); the registry registration happens on the activation *after* the sixth, i.e. the seventh run of this executive, and registers LDP in the process registry (once). Then initialise the memory handles, register the record-route callback for the `ldp_pdu` format (once), and **disable** both `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER` |
| 2 | `init2` | unforced | log a warning if fast reroute is configured with LDP; decide whether this node is an ingress LER; read the scenario's dynamic-LSP signalling protocol; **if the node is not an ingress LER, or the protocol is not CR-LDP, schedule a self interrupt now with code `MPLSC_SELF_INIT2_START` = -3** (otherwise wait for the remote interrupt from `mpls_mgr`) |
| 1 | `wait` | unforced | (empty) |

| from | to | condition | action |
|---|---|---|---|
| `init` | `init1` | default (forced) | — |
| `init1` | `init2` | `INIT_COMPLETE` | — |
| `init1` | `init1` | default | — |
| `init2` | `wait` | `MPLS_MGR_COMPLETE` | — |
| `init2` | `init2` | default | — |
| `wait` | `wait` | `OPEN_IND` | `OPEN_PASSIVE` |
| `wait` | `wait` | `SIM_END` | `END_PROCESS` |
| `wait` | `wait` | `FAIL_REC` | `CHECK_SOURCE` |
| `wait` | `wait` | default | — |

Conditions, VERIFIED `[ldpmgr.c]`:

| macro | definition |
|---|---|
| `INIT_COMPLETE` | remote interrupt with code `MplsC_LDP_Invoke_Intrpt` (102) |
| `OPEN_IND` | remote interrupt with code `TPALC_EV_IND_OPEN` |
| `SIM_END` | interrupt type `OPC_INTRPT_ENDSIM` |
| `MPLS_MGR_COMPLETE` | remote interrupt with code `MplsC_Ingress_Ler_Intrpt` (100) **or** self interrupt with code `MPLSC_SELF_INIT2_START` (-3) |
| `FAIL_REC` | interrupt type `OPC_INTRPT_FAIL` or `OPC_INTRPT_RECOVER` |
| actions | `OPEN_PASSIVE` = `mpls_ldp_mgr_passive_open (session->protocol)`, `END_PROCESS` = `mpls_ldp_mgr_end_of_sim_process ()`, `CHECK_SOURCE` = `mpls_ldp_mgr_failure_recovery (type, code)` |

Other local codes VERIFIED `[ldpmgr.c]`: `MPLSC_SELF_INIT_START` = -2, `MPLSC_LSP_END` = -4,
`Detect_Immediately` = 0.

### 7.2 `wait` exit executive: the dispatcher

VERIFIED `[ldpmgr.c]`:

```
on interrupt in wait:
    refresh the two ODB trace flags ("mpls_lsp", "mpls_hello")
    switch interrupt type:
      REMOTE:   session = interrupt ICI."Application ID"
                if session != null and this is not an OPEN indication:
                    if session.prohandle is still alive: invoke it with no argument
      STREAM:   mpls_ldp_mgr_incoming_packet_process ()
      default:  nothing
```

So every packet from TPAL arrives as a stream interrupt on `strm_from_tpal`, and every TPAL event
other than an open indication is relayed to the child process named by the session pointer that
TPAL echoes back in its `Application ID` ICI field. That ICI field is the LDP manager's handle
back to its own children — our port needs an equivalent opaque cookie on the transport session.

### 7.3 `init2` exit executive: what the manager sets up, in order

VERIFIED `[ldpmgr.c]`:

1. Initialise state (section 7.4).
2. If the interrupt was remote (i.e. from `mpls_mgr`), read the `dynamic_lsps` field out of the
   accompanying ICI — it is the list of `MplsT_LSP_Detail` for every dynamic LSP that starts at
   this node — destroy that ICI, and start all of those LSPs (`mpls_ldp_mgr_start_lsps`).
3. Register the LDP service with TPAL twice: once for `"udp"` and once for `"tcp"`, both on port
   646, with service name `"ldp"` and one instance.
4. Run LDP discovery initialisation (section 8.1).
5. Start **one passive session manager** with a null local and remote LDP identifier.
6. If topology LDP is enabled, the per-interface LDP status array exists and `MPLS_MGR_COMPLETE`
   holds, spawn the `mpls_ldp_topo` child.
7. Re-**enable** `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER`.

### 7.4 State the manager owns

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_stat_vars_init2`:

| state | content |
|---|---|
| `mpls_ldp_session_hash_table` | string hash table (256 buckets / 50 items) of hello adjacencies, keyed four or five ways (section 8.3) |
| `mpls_lsp_hash_table` | string hash table (256 / 50) of `MplsT_LSP_Info`, keyed `"<router>:<lsp_id>"` |
| `local_lsp_id`, `lsp_id_counter` | both initialised to 0 |
| `node_fail_status` | false |
| `strm_from_tpal`, `strm_to_tpal` | discovered by looking up the neighbour streams between this module and the TPAL module |
| `hello_start_time`, `hello_end_time` | from the scenario-wide MPLS discovery start/end time |
| `lsp_start_time` | from the scenario-wide LSP start time |
| `retry_timer_value` | from the scenario-wide LSP retry timer |
| `ip_route_table`, `ip_module_data_ptr` | from the local `ip` process's registry record (fatal error unless **exactly one** IP module is found) |
| `loc_addr_map` | the TPAL name-to-address map from the local `tpal_map` registry record (fatal error if none) |
| `cspf_graph_ptr` | the `CSPF Graph` pointer from the local **`ospf`** process's registry record (fatal error unless exactly one is found) |
| `my_dynamic_lsps_lptr`, `my_dynamic_lsps_details_lptr` | empty lists |
| `per_iface_ldp_enabled_array` | per-interface LDP status (section 7.5) |

VERIFIED `[ldpmgr.c]` and worth flagging: the manager also *writes* the node attributes
`failure intrpts` and `recovery intrpts` to `OPC_INTRPT_NETWORK_WIDE`, i.e. LDP opts the whole node
into network-wide failure notification.

VERIFIED `[ldpmgr.c]`: the error text emitted when the CSPF-graph lookup fails does name OSPF (it
says no OSPF process was found on this node); only the *comment* above the test mentions the MPLS
manager, a copy-paste leftover with no effect. The hard dependency is real, though: **CR-LDP with
CSPF requires OSPF on the node**, there is no IS-IS branch in this file, and the test is
`exactly one` OSPF process record, not `at least one`. The IP lookup is likewise `exactly one`
while the TPAL-map lookup is `at least one`.

### 7.5 Per-interface LDP status

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_get_iface_status`: read the node's `LDP Parameters` compound,
take its row 0, build a per-interface attribute lookup table from it, and for each active IP
interface read that interface's `Status` into a boolean array indexed by IP interface-table index.
If **no** interface has LDP enabled, the array is freed and set to null — which is exactly the test
`init2` uses to decide whether to spawn `mpls_ldp_topo` (section 7.3 step 6).

### 7.6 Incoming packet dispatch

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_incoming_packet_process`: take the packet from
`strm_from_tpal`, read its `Message Type` field, and dispatch:

| message type | handling |
|---|---|
| `MplsC_Ldp_Hello` (0x0100) | `mpls_ldp_mgr_hello_packet_process` (section 8.3) |
| `MplsC_Ldp_Initialization` (0x0200) | relay to the session manager named by the ICI's `Application ID` |
| `MplsC_Ldp_KeepAlive` (0x0201) | restart the adjacency keepalive timer, then relay to the session manager |
| `MplsC_Ldp_Label_Request` (0x0401) | CR-LDP: start a new `mpls_lsp_mgr` if this LSP is unknown; plain LDP: hand to `mpls_ldp_topo` |
| `MplsC_Ldp_Label_Mapping` (0x0400) | CR-LDP: invoke the LSP's `mpls_lsp_mgr`; plain LDP: hand to `mpls_ldp_topo` |
| `MplsC_Ldp_Label_Release` (0x0403) | invoke the LSP's `mpls_lsp_mgr` with the release command |
| `MplsC_Ldp_Notification` (0x0001) | `mpls_ldp_mgr_notification_packet_process` |
| `MplsC_Ldp_Label_Withdraw` (0x0402) | **packet destroyed, nothing done** |
| `MplsC_Ldp_Label_Abort_Request` (0x0404) | **packet destroyed, nothing done** |
| anything else | fatal error `"Unknown LDP message type"` |

VERIFIED `[ldpmgr.c]`: Label Withdraw and Label Abort Request are received and silently discarded.
Section 23 records this.

### 7.7 CR-LDP versus plain LDP on the wire

VERIFIED `[sup.c]`: every LDP PDU carries an extra `LDP Type` field, `MPLSC_LDP_TYPE_LDP` = **1** or
`MPLSC_LDP_TYPE_CR_LDP` = **2**, and `mpls_support_ldp_packet_is_cr_ldp` tests it. The two
flavours share one packet format and one port; the receiving manager routes on this field. This
field is an OPNET invention with no RFC counterpart (section 23).

### 7.8 Label request arriving at a transit LSR (CR-LDP)

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_label_request_packet_process`:

```
on Label Request, CR-LDP:
    ldp_id  = pkt."LDP Identifier"
    lsp_id  = pkt."Mandatory Parameters"             # MplsT_LSP_Identifier
    key     = "<lsp_id.router_name>:<lsp_id.lsp_id>"
    if key already in mpls_lsp_hash_table: do nothing (duplicate request)
    else:
        opt = pkt."Optional Parameters"              # { FEC TLV, ER TLV }
        request_type = |opt.er_tlv.routes| > 0 ? MPLSC_NON_EGRESS_ROUTER_REQUEST (1)
                                               : MPLSC_EGRESS_ROUTER_REQUEST (2)
        state = { er_tlv = opt.er_tlv, lsp_id, ldp_id, request_type,
                  weight = 0, lsp_objid = lsp_id.lsp_objid, end_time = -1,
                  lsp_name = copy of lsp_id.lsp_name }
        if the LSP's path attributes say tunnel_type == MplsC_VPN_Tunnel:
            state.weight = VPNs_LSP (-100)
        start an mpls_lsp_mgr child with that state, flagged "start from core LSR"
    destroy the packet
```

**An empty explicit-route TLV is the signal "you are the egress".** That is how CR-LDP terminates
in OPNET: each hop pops itself off the ER list before forwarding the request (section 10.3), so the
last router receives an empty list. VERIFIED `[ldpmgr.c] [lspmgr.c]`.

### 7.9 Active/passive role

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_session_role_determine`: the roles are decided by a plain
**string comparison of two node names**. If the peer's name sorts strictly after ours we are
*passive*, otherwise we are *active*. (The comment in the file says this ought to be based on IP
addresses.) Section 23 records the deviation from RFC 5036, which compares transport addresses
numerically.

```
role(peer_name) = (strcmp(peer_name, my_name) > 0) ? Passive : Active
```

Two details our port must not lose, both VERIFIED `[ldpmgr.c] [tpal.c]`:

- The two strings come from **different sources**. `peer_name` is the `router_name` the peer put in
  its LDP identifier, which the peer took from `tpal_name_get`, i.e. from its TPAL module's
  `Address` attribute; `my_name` is this node's hierarchical name from `oms_tan_hname_get`. The two
  coincide whenever the TPAL address is left at the node name, which is the shipped default, but the
  comparison is not symmetric if a node's TPAL address is set by hand or if nodes sit at different
  depths in the subnet hierarchy. Our port should compare the two advertised LDP router names and
  record this asymmetry as a deliberate difference.
- The tie case: identical names give `Active` for both, which cannot occur with unique node names.

### 7.10 Starting a session

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_session_start`: build an `MplsT_LDP_Session_Info` with the
role, the hello-adjacency hash table, the keepalive interval and hold time, the two TPAL streams
and command `MplsC_LDP_Mgr_Internal_Init`; create an `mpls_session_mgr` child; then

- **active**: copy the local and remote LDP identifiers into the info block (the child opens the TCP
  connection itself);
- **passive**: leave both identifiers null and open a *passive* TCP session on port 646 with a
  session cookie whose `protocol` is `"tcp"` and whose `prohandle` is the new child, saving the ICI
  TPAL returns into `request_ici_ptr`.

Finally invoke the child with the info block.

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_passive_open`: when TPAL reports an open indication, the
manager re-arms the listener — `"udp"` means open another passive UDP session on 646, `"tcp"` means
start another passive session manager; any other protocol string is a fatal error. So there is
always exactly one spare passive listener per transport.

### 7.11 Commands the manager sends to its children

VERIFIED `[h.ldp]`, `MplsT_LDP_Mgr_Command`:

| name | value |
|---|---|
| `MplsC_LDP_Mgr_Operational` | 0 |
| `MplsC_LDP_Mgr_Internal_Destroy` | 1 |
| `MplsC_LDP_Mgr_Incoming_Packet` | 2 |
| `MplsC_LDP_Mgr_Internal_Init` | 3 |
| `MplsC_LDP_Mgr_Label_Request` | 4 |
| `MplsC_LDP_Mgr_Label_Request_Switchover` | 5 |
| `MplsC_LDP_Mgr_Label_Mapping` | 6 |
| `MplsC_LDP_Mgr_Label_Release` | 7 |
| `MplsC_LDP_Mgr_Start_Label_Release` | 8 |
| `MplsC_LDP_Mgr_Ingress_Notification` | 9 |

and two interrupt codes it uses towards itself or `mpls_mgr`:
`MPLSC_LDP_SESSION_ESTABLISHED` = -1, `MPLSC_LDP_START_LSPS` = -2.

---

## 8. `mpls_discovery_mgr` — LDP discovery

### 8.1 How many discovery children are created

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_discovery_init`:

```
discovery_init():
    if node's "MPLS Parameters" row 0 "Status" is Disabled: return      # nothing at all
    open a passive UDP session on port 646 with a cookie whose protocol is "udp"
    row = node's "LDP Parameters" row 0

    # session parameters
    sess_keepalive_hold_time = row."Session Configuration"[0]."Hold Time/Timeout"
    if it is exactly 0.0: force it to -1.0                 # see the note under the table
    sess_keepalive_interval  = row."Session Configuration"[0]."Keepalive Interval"
    if it is exactly 0.0: force it to -1.0                 # same

    # recovery parameters
    link_failure_detection = row."Recovery Configuration"[0]."Link Failure Detection"
    node_failure_detection = row."Recovery Configuration"[0]."Node Failure Detection"

    # discovery parameters
    local_hello_hold_time = row."Discovery Configuration"[0]."Link Hello Hold Time"
    if it is <= 0: force it to 1000000.0
    inter_hello_interval  = row."Discovery Configuration"[0]."Link Hello Message Interval"
    if it is <= 0: force it to 20.0

    if hello_start_time >= 0:
        if row."Discovery Configuration"[0]."Link Hellos" is enabled:
            start one discovery child towards the MPLS broadcast address,
            mode = MplsC_LDP_No_Targeted_Hellos (-1)
        for each row of row."Discovery Configuration"[0]."Targeted Hellos":
            start one discovery child towards that row's "Target LSR Name"
            with mode = that row's "Hello Mode"
```

Four clamped values our port must reproduce exactly, all VERIFIED `[ldpmgr.c]`:
hold time `== 0 -> -1.0`, keepalive interval `== 0 -> -1.0`, hello hold time `<= 0 -> 1000000.0`,
hello interval `<= 0 -> 20.0`. Note the asymmetry: the session values are only corrected for an
exact zero, the discovery values for anything non-positive. All four clamps exist because a zero
there would leave a timer that either never fires or fires without advancing time; OPNET's own
comments say as much. With the shipped defaults only the two discovery clamps can ever matter, and
even those only if a user types a zero: section 18.4 shows that the two session values already
arrive as -1.0.

VERIFIED `[h.ldp]`, targeted-hello modes: `MplsC_LDP_No_Targeted_Hellos` = -1,
`MplsC_LDP_Send_Targeted_Hellos` = 0, `MplsC_LDP_Send_And_Rcv_Targeted_Hellos` = 1.

### 8.2 State table

VERIFIED `[disc.c]` — three states.

| # | state | kind | enter executive |
|---|---|---|---|
| 0 | `init` | unforced | learn own module and node id and TPAL name; set `common_tlv_index = -1`; read the `MplsT_LDP_Discovery_Info` argument block (interval, hold time, start/end time, mode, both streams, remote address), free it, and schedule a self interrupt at `now + hello_start_time` |
| 2 | `open` | unforced | build a session cookie whose `prohandle` is this process and whose `protocol` is `"udp"`, and open an **active** UDP session to the remote address on port 646, keeping the ICI TPAL returns |
| 1 | `wait` | unforced | (empty) |

| from | to | condition | action |
|---|---|---|---|
| `init` | `open` | default | — (taken when the start interrupt arrives) |
| `open` | `wait` | `ESTAB` (`session_status == TpalC_Session_Estab`) | — (the `open` exit executive first reads the session status and schedules a self interrupt now with code `Send_Hello_Message` = -1) |
| `wait` | `wait` | `HELLO_SEND` | `mpls_discovery_mgr_hello_send ()` |
| `wait` | `wait` | default | — |

`HELLO_SEND` is `self interrupt with code Send_Hello_Message (-1)`. VERIFIED `[disc.c]`.

All three states of this model are **unforced** — the generated code enters them with
`FSM_STATE_ENTER_UNFORCED` (`init` with the no-label variant), and this is the one of the seven
models whose single state is not forced; in every other model exactly one state is forced and it is
the one named in that model's own table. An earlier draft of this section recorded `init` as forced
and derived the timing from it; the flag is not undecodable, it is written literally in the
generated process code, and section 26 item 23 no longer claims otherwise.

The timing of the first hello follows from the split of work between the three executives:

1. `init`'s enter executive runs at process-creation time, schedules the start interrupt at
   `now + hello_start_time` and the process then **blocks in `init`**, because the state is
   unforced. A negative start time schedules nothing and the process never leaves `init`, which is
   how the shipped default of -1.0 sends no hello at all.
2. At `now + hello_start_time` the start interrupt arrives and takes the default arc into `open`,
   whose **enter** executive performs the active UDP open on port 646. So the session is opened at
   the discovery start time, not at creation time. The open completes one event later.
3. That event runs `open`'s **exit** executive, which reads the session status and schedules the
   `Send_Hello_Message` interrupt at the current time; `ESTAB` then holds and the process moves to
   `wait`.
4. The zero-delay `Send_Hello_Message` interrupt arrives in `wait` and fires `HELLO_SEND`.

So the first hello goes out at **`hello_start_time`** (in the same simulated instant, two events
later), and every later one at `+ inter_hello_interval`. Note the consequence of step 3: `open` has
only the `ESTAB` arc, so if TPAL ever reported anything other than an established session the FSM
would have no transition to take.

### 8.3 Hello send

VERIFIED `[disc.c]`, `mpls_discovery_mgr_hello_send`:

```
hello_send():
    pkt = create an "ldp_pdu" with Message Type = MplsC_Ldp_Hello, LDP Type = CR-LDP (2)
    tlv = new Common Hello Parameters
    if remote_dest != the MPLS broadcast address:          # targeted hello
        tlv.T = 1
        tlv.R = (hello_mode == MplsC_LDP_Send_And_Rcv_Targeted_Hellos) ? 1 : 0
        set pkt."LDP Identifier" = { router_name = my TPAL name, label_space_id = 0 }
    else:                                                  # link hello
        tlv.T = 1
        tlv.R = 0
    tlv.hello_hold_time = hold_time
    set pkt."Mandatory Parameters" = tlv, size 32 bits
    send pkt on strm_to_tpal
    t = now + interval_time
    if t < hello_end_time: schedule a self interrupt at t with code Send_Hello_Message
```

Three things to note, all VERIFIED `[disc.c]`:

- **`T` is set to 1 for a link hello as well**, although RFC 5036 defines `T = 1` to mean "targeted
  hello". Our port must either copy this (for bit-level fidelity with OPNET traces) or document the
  difference; section 23 records it.
- A targeted hello always advertises `label_space_id = 0` (the code carries a comment that the
  outgoing interface is not known at this point). Link hellos set no LDP identifier at all in the
  discovery child — the receiver derives the peer identity from the PDU's LDP Identifier field,
  which `mpls_support_ldp_packet_create` only fills when a local identifier is passed, and the
  discovery child passes null for link hellos. UNVERIFIED consequence: a link hello's LDP
  Identifier field is left unset; listed in section 26.
- Hellos stop when the *next* send time would be at or after `hello_end_time`, so the last hello is
  sent strictly before the end time.

### 8.4 Hello reception and the adjacency table

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_hello_packet_process`:

```
on Hello:
    rid = pkt."LDP Identifier"
    session_identifier = "<rid.router_name>:<rid.label_space_id>"
    tlv = pkt."Mandatory Parameters"
    resolved_hold = min(local_hello_hold_time, tlv.hello_hold_time)
    adj = find adjacency by LDP ID (rid)
    if adj == null:                                        # new adjacency
        adj = new MplsT_LDP_Hello_Adjacency
        adj.upstream_lsps = empty list
        adj.remote_ldp_identifier = copy of rid
        intf_addr = interrupt ICI."interface received"
        iface_index = IP interface index of intf_addr
        adj.local_ldp_identifier = { router_name = my TPAL name,
                                     label_space_id = iface_index }
        link_name = name of the link on that interface
        if link_name == null:                              # /32 address misconfiguration
            free everything, destroy the packet, return
        adj.link_name = link_name
        adj.session_identifier = session_identifier
        adj.session_ici_ptr = null
        adj.hello_timer = call mpls_ldp_mgr_timer_expires at now + resolved_hold
        adj.iface_index = iface_index
        store adj in the hash table under FIVE keys:
            by LDP ID            : the identifier record
            by interface         : iface_index
            by link name         : link_name
            by address           : rid.router_name
            by node and interface: "<rid.router_name>-<iface_index>"
        if tlv.T == 1 and tlv.R == 1:                      # peer asked us to answer
            start a discovery child towards rid.router_name,
            mode = MplsC_LDP_Send_Targeted_Hellos
        role = role(rid.router_name)                       # section 7.9
        if role == Active:
            adj.session_mgr_prohandle = start a session manager (active)
    else:                                                  # refresh
        cancel adj.hello_timer if valid
        adj.hello_timer = call mpls_ldp_mgr_timer_expires at now + resolved_hold
    destroy the packet
```

VERIFIED `[h.ldp]`, the five search types: `MplsC_LDP_Search_By_Iface` = 0,
`MplsC_LDP_Search_By_Address` = 1, `MplsC_LDP_Search_By_LDP_ID` = 2,
`MplsC_LDP_Search_By_Link_Name` = 3, `MplsC_LDP_Search_By_LDP_ID_String` = 4,
`MplsC_LDP_Search_By_Node_And_Iface` = 5 — six enumerators; the "by LDP ID string" key is the same
`"<name>:<space>"` string the LDP ID key is built from, and the "by node and interface" key uses a
hyphen deliberately so the two key spaces cannot collide.

VERIFIED `[h.ldp]`, the adjacency record:

```
MplsT_LDP_Hello_Adjacency = { local_ldp_identifier, remote_ldp_identifier,
                              upstream_lsps_lptr, session_identifier[256],
                              hello_timer_evhandle, keepalive_timer_evhandle,
                              session_ici_ptr, session_mgr_prohandle,
                              link_name[256], iface_index }
```

VERIFIED `[h.ldp]`: `MplsT_LDP_Identifier` is `{ router_name[256], label_space_id }` — i.e. OPNET's
LDP identifier is a **node name string plus an integer**, not the RFC's 4-byte router id plus
2-byte label space id. The label space id is the receiving IP interface index. Section 23.

### 8.5 Keepalive reception restarts the adjacency timer

VERIFIED `[ldpmgr.c]`, `mpls_ldp_mgr_keepalive_packet_process`: on a KeepAlive the manager looks the
adjacency up **by LDP ID string**, and if `sess_keepalive_hold_time >= 0` and a keepalive timer is
pending it cancels it; then, only if `sess_keepalive_hold_time > 0`, it schedules
`mpls_ldp_mgr_timer_expires` at `now + sess_keepalive_hold_time`. Then it relays the packet to the
session manager. Note the asymmetric guards: a hold time of exactly 0 cancels the old timer and
schedules no new one, so the adjacency is left without a keepalive timeout.

---

## 9. `mpls_session_mgr` — the LDP session

### 9.1 State table

VERIFIED `[sess.c]` — six states, the RFC 5036 session state machine plus an `init`.

| # | state | kind | enter executive |
|---|---|---|---|
| 5 | `init` | forced | learn module/node id and node name; `common_tlv_index = -1`; `message_type = -1`; remember the parent (`mpls_ldp_mgr`) prohandle; read the parameters the manager passed |
| 0 | `nonexist` | unforced | if the role is Active, build a session cookie with `protocol = "tcp"` and open an **active** TCP session to `dest_ldp_identifier.router_name` on port 646. If we arrived here through `ERROR`, abort the TCP session |
| 1 | `initialized` | unforced | if Active: send an Initialization message and schedule a zero-delay self interrupt (to move on to `opensent`) |
| 3 | `opensent` | unforced | (empty) |
| 2 | `openrec` | unforced | (empty) |
| 4 | `operational` | unforced | (empty) |

| from | to | condition | action |
|---|---|---|---|
| `init` | `nonexist` | default (forced) | — |
| `nonexist` | `initialized` | `SESSION_ESTAB` | — |
| `nonexist` | `nonexist` | default | — |
| `initialized` | `nonexist` | `ERROR` | — |
| `initialized` | `openrec` | `PASSIVE_ROLE` | — |
| `initialized` | `opensent` | `ACTIVE_ROLE` | — |
| `openrec` | `operational` | `RCV_KEEPALIVE` | — |
| `openrec` | `nonexist` | `ERROR` | — |
| `opensent` | `openrec` | `ACCEPT_INIT` | — |
| `opensent` | `nonexist` | `ERROR` | — |
| `operational` | `nonexist` | `ERROR` | — |
| `operational` | `operational` | `KEEPALIVE` | `SEND_KEEPALIVE` |
| `operational` | `operational` | default | — |

Conditions, VERIFIED `[sess.c]`:

| macro | definition |
|---|---|
| `SESSION_ESTAB` | `session_status == TpalC_Session_Estab` |
| `SESSION_ABORT` | `session_status == TpalC_Session_Aborted` |
| `ERROR` | `error_transition == true` **or** the manager's command is `MplsC_LDP_Mgr_Internal_Destroy` |
| `ACCEPT_INIT` | `accept_init_message == true` |
| `RCV_KEEPALIVE` | `rcvd_keepalive_message == true` |
| `PASSIVE_ROLE` | `my_session_role == LDP_Session_Passive` |
| `ACTIVE_ROLE` | self interrupt **and** `my_session_role == LDP_Session_Active` |
| `KEEPALIVE` | self interrupt with code `MplsC_Keepalive_Send` (-2) |
| `SEND_KEEPALIVE` | `mpls_session_mgr_keepalive_schedule ()` |

Local codes: `MplsC_Keepalive_Expire` = -1, `MplsC_Keepalive_Send` = -2, `Return_Packet` = 0,
`Do_Not_Return_Packet` = 1. VERIFIED `[sess.c]`.

`SESSION_ABORT` is not a transition condition: it is tested in the `nonexist` exit executive, and if
true the process closes itself (`mpls_session_mgr_close`). VERIFIED `[sess.c]`.

### 9.2 Exchange, the two roles

VERIFIED `[sess.c]`. Both roles go `init -> nonexist`; the TCP connect happens in `nonexist`.

**Active side**

```
nonexist:  open active TCP to peer:646
           on TpalC_Session_Estab -> initialized
initialized (enter): send Initialization; schedule self interrupt now
            -> ACTIVE_ROLE -> opensent
opensent (exit): read the message
           if it is Initialization:  send KeepAlive; accept_init_message = true
           else:                     error_transition = true
            -> ACCEPT_INIT -> openrec
openrec (exit): read the message
           if it is KeepAlive: rcvd_keepalive_message = true;
                               publish the session ICI into the hello adjacency;
                               notify mpls_ldp_topo that the adjacency is up;
                               schedule the first keepalive
           else:               error_transition = true
            -> RCV_KEEPALIVE -> operational
```

**Passive side**

```
nonexist:  (no connect; the manager already opened the passive listener)
           on TpalC_Session_Estab -> initialized
initialized (exit): read the message
           if it is Initialization:
               adj = adjacency whose session identifier matches the PDU's LDP Identifier
               if adj != null:
                   adj.session_mgr_prohandle = self
                   loc_ldp_identifier = copy of adj.local_ldp_identifier
                   send Initialization
                   send KeepAlive
               else: error_transition = true          # no hello adjacency yet
           else:   error_transition = true
           destroy the packet
            -> PASSIVE_ROLE -> openrec
openrec: as above -> operational
```

So the handshake is: active Init -> passive Init + KeepAlive -> active KeepAlive -> both
operational. Both sides need exactly two received messages (an Initialization, then a KeepAlive) to
reach `operational`, but they do **not** get there at the same time: the passive side answers with
its Initialization and its KeepAlive back to back in one executive, so the active side's two
messages arrive together and the **active side reaches `operational` first**; the passive side has
to wait for the active side's KeepAlive, which the active side only sends after processing the
passive side's Initialization, i.e. one message delay later. VERIFIED `[sess.c]`.

VERIFIED `[sess.c]`: an Initialization is only accepted if the sender already has a hello adjacency
in this node's table — the single acceptance criterion. There is no version check, no PDU-length
check, no advertisement-mode negotiation and **no Notification/NAK is ever sent**: the two
rejection paths print a diagnostic line to standard output and set `error_transition`. Section 23.

### 9.3 The Initialization message contents

VERIFIED `[sess.c]`, `mpls_session_mgr_init_msg_send`: the Common Session Parameters TLV
(`MplsT_LDP_TLV_Init_Mand` = `{ protocol_version, keep_alive_time, A, D, PVlim, Max_PDU_Length }`)
is sent with only two members assigned:

- `keep_alive_time` = **100** (a hard-coded constant, *not* the configured hold time);
- `A` = **1**, i.e. always downstream-on-demand.

`protocol_version`, `D`, `PVlim` and `Max_PDU_Length` are left uninitialised, and the receiver reads
none of them. The TLV is stored in the `Mandatory Parameters` field with size **72 bits**.
VERIFIED `[sess.c]`. Section 23 records that no session parameter is actually negotiated.

### 9.4 KeepAlive

VERIFIED `[sess.c]`:

```
keepalive_msg_send():
    pkt = ldp_pdu with Message Type = MplsC_Ldp_KeepAlive, local LDP Identifier set,
          LDP Type = CR-LDP; no TLVs at all
    send on strm_to_tpal

keepalive_schedule():
    if my_keepalive_interval >= 0:
        keepalive_msg_send()
        schedule a self interrupt at now + my_keepalive_interval, code MplsC_Keepalive_Send
```

So a negative keepalive interval (which is what a configured 0 is turned into, section 8.1) stops
keepalives entirely and the session never sends another one. VERIFIED `[sess.c] [ldpmgr.c]`.

### 9.5 Telling the rest of the node the session is up

VERIFIED `[sess.c]`, `mpls_session_mgr_hello_adjacency_update`: look the adjacency up by
`"<peer>:<label_space>"`, store the TPAL request ICI into `adj.session_ici_ptr` (this is the handle
every later LDP send uses to pick the right TCP connection), then read the parent's
`ldp_topo_prohandle` state variable and, if that process exists, invoke it with an
`MplsT_LDP_Topo_Event` of type `MplsC_LDP_Topo_Ev_Adjacency_Up` carrying the adjacency, clearing the
shared event record afterwards.

VERIFIED `[sess.c]`: the child reaches into its parent's state variable by name
(`op_ima_obj_svar_get (self, "ldp_topo_prohandle")`). Our port should pass this through the
parent-to-child memory block instead; the observable behaviour is identical.

---

## 10. `mpls_lsp_mgr` — per-LSP label distribution (CR-LDP)

One instance per CR-LSP crossing the node.

### 10.1 State table

VERIFIED `[lspmgr.c]` — five states.

| # | state | kind | enter executive |
|---|---|---|---|
| 4 | `init` | forced | learn module/node id and node name, take the ip module's data block, read the start parameters |
| 0 | `idle` | unforced | if we got here through `LABEL_RELEASE` or `ERROR`, free everything and self-destruct; otherwise schedule a self interrupt now with code `NEW_TRANSITION` (-1) |
| 1 | `response` | unforced | (empty) |
| 2 | `estab` | unforced | see section 10.5 |
| 3 | `release` | unforced | (empty) |

| from | to | condition | action |
|---|---|---|---|
| `init` | `idle` | default (forced) | — |
| `idle` | `response` | `LDP_REQUEST_1` | — |
| `idle` | `estab` | `LDP_REQUEST_2` | — |
| `idle` | `idle` | `ERROR` | — |
| `response` | `estab` | `LDP_MAPPING` | — |
| `response` | `release` | `ERROR_1` | — |
| `response` | `idle` | `ERROR` | — |
| `response` | `response` | default | — |
| `estab` | `release` | `LDP_WITHDRAW` | — |
| `estab` | `idle` | `LABEL_RELEASE \|\| ERROR` | — |
| `estab` | `estab` | default | `DEFAULT` |
| `release` | `idle` | `ERROR` (the only arc) | — |

Conditions, VERIFIED `[lspmgr.c]`:

| macro | definition |
|---|---|
| `LDP_MAPPING` | `transition == LDP_MAPPING_TRUE (1)` and not `ERROR` |
| `ERROR` | `transition == LDP_INTERNAL_ERROR (3)` |
| `LDP_REQUEST_1` | `ldp_request == MPLSC_NON_EGRESS_ROUTER_REQUEST (1)` and not `ERROR` |
| `LDP_REQUEST_2` | `ldp_request == MPLSC_EGRESS_ROUTER_REQUEST (2)` and not `ERROR` |
| `LABEL_RELEASE` | `transition == LDP_RELEASE_TRUE (2)` |
| `ERROR_1` | **literally `0`** — never true |
| `LDP_WITHDRAW` | **literally `0`** — never true |
| `DEFAULT` | `transition = LDP_DEFAULT_TRANSITION (4)` |

Transition codes: `NEW_TRANSITION` = -1, `LDP_MAPPING_TRUE` = 1, `LDP_RELEASE_TRUE` = 2,
`LDP_INTERNAL_ERROR` = 3, `LDP_DEFAULT_TRANSITION` = 4. VERIFIED `[lspmgr.c]`.

So the `release` state and the two arcs into it (`response -> release`, `estab -> release`) are
**unreachable**: both guards are the constant 0. Label withdrawal is therefore not modelled at this
layer either. Section 23.

### 10.2 `idle` exit executive

VERIFIED `[lspmgr.c]`:

```
on interrupt in idle:
    if next_neighbor_info == null:                    # the downstream adjacency timed out
        if this node is not the ingress LER:
            reverse direction: next_neighbor = upstream_neighbor
            send a Notification upstream with status MplsC_LDP_Label_Request_Aborted
        transition = LDP_INTERNAL_ERROR               # self-destruct via idle
    else:
        if LDP_REQUEST_1:                             # transit or ingress
            hop = head of explicit_route.routes
            if hop.hop_address == next_neighbor.remote_ldp_identifier.router_name:
                remove and free that head hop         # pop ourselves' next hop off the ERO
                if routes is still non-empty: hop = new head
            send a Label Request downstream
        if LDP_REQUEST_2:                             # we are the egress
            lsp_node_type = MplsC_LDP_Egress_LER
            send a Label Mapping upstream
```

### 10.3 Label Request send

VERIFIED `[lspmgr.c]`, `mpls_lsp_mgr_ldp_request_send`:

```
request_send():
    out_iface = next_neighbor.local_ldp_identifier.label_space_id
    if MPLS is not enabled on out_iface: return          # silently, no request at all
    pkt = ldp_pdu, Message Type = Label Request, LDP Type = CR-LDP,
          LDP Identifier = next_neighbor.local_ldp_identifier
          (and the record-route encapsulation flag is set on every Label Request)
    pkt."Mandatory Parameters" = copy of my LSP identifier      , size  96 bits
    pkt."Optional Parameters"  = { FEC TLV  = copy of advertised FEC list,
                                   ER TLV   = copy of explicit_route }   , size 200 bits
    send on strm_to_tpal
```

VERIFIED `[sup.c]`: the record-route flag (`OMSC_RR_ENCAP_FLAG_INDEX`) is set on *every* Label
Request so that the simulator's route-recording machinery can reconstruct the signalled path; the
callback registered for the `ldp_pdu` format (section 7.1 state `init1`) is what appends to it.

VERIFIED `[lspmgr.c]`: the 200-bit Optional Parameters size is a **fixed constant** and the code
carries a note that it ought to depend on the number of ER hops. Our port should document the same
fixed size if it wants byte-identical LDP control traffic (section 23).

### 10.4 Label Mapping send (the label-allocation core)

VERIFIED `[lspmgr.c]`, `mpls_lsp_mgr_ldp_mapping_send`:

```
mapping_send():
    pkt = ldp_pdu, Message Type = Label Mapping, LDP Type = CR-LDP,
          LDP Identifier = next_neighbor.local_ldp_identifier
    mand = { fec_tlv = copy of advertised FEC list, label_tlv = ? }
    nhlfe = an NHLFE already installed for the first advertised FEC, or null

    if nhlfe == null:                                   # first time for this FEC here
        incoming_label = mand.label_tlv = allocate_new_label(local label space)
        in_iface  = next_neighbor.local_ldp_identifier.label_space_id
        if NOT LDP_REQUEST_2:                           # we are not the egress
            out_iface = downstream_neighbor.local_ldp_identifier.label_space_id
            if downstream_label == MPLSC_NULL_LABEL:    # we are the penultimate hop
                operation = POP
                fecs      = null                        # do NOT bind any FEC here
            else:
                operation = SWAP
                fecs      = advertised FEC list
            nhlfe = create NHLFE(type = MplsC_Lsp_Type_Dyn_Elsp,
                                 out_label = downstream_label, out_iface, operation,
                                 bw = LSP constraint bandwidth, lsp objid, lsp name)
            build the ILM entry (in_iface, incoming_label) -> nhlfe, binding fecs
            nhlfe.next_hop_address = my LSP identifier's next_hop_addr
        else:
            incoming_label = mand.label_tlv = MPLSC_NULL_LABEL     # egress: force PHP upstream
    else:                                               # rerouting through a node that has the FEC
        nhlfe.outgoing_label     = downstream_label
        nhlfe.outgoing_interface = downstream_neighbor...label_space_id
        in_iface = next_neighbor...label_space_id
        mand.label_tlv = allocate_new_label(local label space)
        bind the new label to the existing NHLFE index

    pkt."Mandatory Parameters" = mand                              , size 128 bits
    opt = copy of my LSP identifier
    opt.next_hop_addr = the IP address of in_iface                 # so the upstream hop learns it
    pkt."Optional Parameters"  = opt                               , size  96 bits
    send on strm_to_tpal
```

Three rules our port must copy, all VERIFIED `[lspmgr.c]`:

- **The egress advertises label 3 (`MPLSC_NULL_LABEL`) upstream** and allocates nothing. That single
  line is the whole penultimate-hop-popping mechanism.
- **The penultimate hop binds no FEC** to its NHLFE (it passes a null FEC list to the ILM build),
  because the packet leaves the MPLS domain there.
- Dynamic LSPs signalled by CR-LDP are always created with `lsp_type = MplsC_Lsp_Type_Dyn_Elsp`
  (0x0010). There is no CR-LDP path that produces `MplsC_Lsp_Type_Dyn_Llsp`. Section 23.

### 10.5 `estab` enter executive

VERIFIED `[lspmgr.c]`:

```
on entering estab:
    if transition != LDP_DEFAULT_TRANSITION:
        write the LSP path information and the setup-time statistic
    if this node is not the egress LER:
        append my LSP identifier to downstream_neighbor.upstream_lsps
    if this instance was created for a switchover:
        reset every mapping of the *old* LSP name with status MPLSC_LSP_RECOVERY
        invoke the old LSP's manager with command MplsC_LDP_Mgr_Start_Label_Release
    if we are the head end and lsp_end_time >= now:
        schedule mpls_lsp_mgr_ldp_release_send at lsp_end_time
    set the process tag (for the debugger / animation)
```

### 10.6 Admission control (CR-LDP)

VERIFIED `[lspmgr.c]`, `mpls_lsp_mgr_resource_reserve`, called from the `response` exit executive
before the mapping is processed:

```
resource_reserve():
    bw = LSP's constraint_info.bandwidth
    if bw <= 0.0: return SUCCESS                    # no reservation at all
    iface = downstream_neighbor.local_ldp_identifier.label_space_id
    if ip_te_resource_reserve(iface, Bandwidth, bw) == FAILURE:
        send a Notification with status MplsC_LDP_Label_Request_Aborted
        transition = LDP_INTERNAL_ERROR
        return FAILURE
    return SUCCESS
```

and the matching release, `mpls_lsp_mgr_resources_free`: free the local label, then, if
`bw > 0.0`, give the bandwidth back on `downstream_neighbor_iface`.

So CR-LDP admission control is a single scalar bandwidth counter per interface, held by the IP
module's TE layer, with no priorities and no preemption. Section 23.

### 10.7 Label Release and Notification send

VERIFIED `[lspmgr.c]`:

| message | Mandatory Parameters | bits | Optional Parameters | bits |
|---|---|---|---|---|
| Label Release | FEC TLV (copy of the advertised FEC list) | 32 | `{ released_label = downstream_label, lsp_id_ptr = copy of my LSP id }` | 32 |
| Notification | Status TLV | 112 | copy of my LSP id (only for the three status codes below) | 32 |

VERIFIED `[lspmgr.c]`, the Status TLV the notification carries:
`U = 0` always; and for `MplsC_LDP_No_Route`, `MplsC_LDP_Route_Recovered` and
`MplsC_LDP_Label_Request_Aborted` also `F = 1`, `Error_Bit = 1`, `Message_Id = 0`,
`Message_Type = 0`, plus the LSP identifier in Optional Parameters. For every other status code
nothing beyond `Status_Data` and `U` is set. The `Forward_Bit` member of the TLV is never written
(the code has it commented out).

VERIFIED `[lspmgr.c]`: the ingress LER schedules its own Label Release at the LSP's configured end
time, so an LSP with a finite `End Time` tears itself down from the head.

### 10.8 Trace codes

VERIFIED `[lspmgr.c]`: `mpls_lsp_mgr_trace_print` is called with the codes `Request_Sent`,
`Mapping_Sent`, `Mapping_Received`, `Release_Sent`, `Label_Released` and `Close`, under the ODB
trace label `"mpls_lsp"`. These are the events our port's trace should emit for an LSP.

---

## 11. `mpls_ldp_topo` — topology-driven LDP

### 11.1 What it is and is not

VERIFIED `[ldptopo.c]` — the `Init` enter executive carries an explicit statement of scope: this
process implements plain LDP (RFC 3036) for labels derived from the routing table, while CR-LDP (the
signalling of user-configured LSPs) is implemented by one `mpls_lsp_mgr` per LSP.

### 11.2 State table

VERIFIED `[ldptopo.c]` — two states.

| # | state | kind | enter executive |
|---|---|---|---|
| 0 | `Init` | forced | initialise state; subscribe to IP route redistribution |
| 1 | `idle` | unforced | (empty) |

The `idle` exit executive first asks **how** it was invoked:

```
on event in idle:
    mode = how this process was invoked (direct interrupt vs. indirect/invoke)
    if mode == DIRECT:   intrpt_type, intrpt_code = the interrupt's own
    else:                ev = the parent's MplsT_LDP_Topo_Event argument block
```

| from | to | condition | action |
|---|---|---|---|
| `Init` | `idle` | default (forced) | — |
| `idle` | `idle` | `MESSAGE_RCVD` | `packet_process` |
| `idle` | `idle` | `REDISTRIBUTION` | `label_refresh` |
| `idle` | `idle` | `ADJACENCY_UP` | `queued_send` |

Conditions, VERIFIED `[ldptopo.c]`:

| macro | definition |
|---|---|
| `MESSAGE_RCVD` | invoked indirectly **and** `ev.ev_type` is neither `None` nor `Adjacency_Up` |
| `REDISTRIBUTION` | `OPC_INTRPT_PROCESS` with code `IPC_EXT_RTE_REMOTE_INTRPT_CODE` |
| `ADJACENCY_UP` | invoked indirectly **and** `ev.ev_type == MplsC_LDP_Topo_Ev_Adjacency_Up` |
| actions | `packet_process` = `mpls_ldp_topo_packet_process ()`, `label_refresh` = `mpls_ldp_topo_redist_info_process ()`, `queued_send` = `mpls_ldp_topo_on_new_adjacency_queued_send ()` |

Note there is **no default arc** out of `idle`: an event that matches none of the three conditions
is a modelling error in OPNET's FSM semantics. Our engine must reproduce that (section 24).

VERIFIED `[h.ldp]`, the event type: `MplsC_LDP_Topo_Ev_None` = 0, `_Label_Request` = 1,
`_Label_Release` = 2, `_Label_Mapping` = 3, `_Adjacency_Up` = 4; and the event record
`MplsT_LDP_Topo_Event = { incoming_packet, ev_type, local_adj_ptr }`, where `local_adj_ptr` is *the
local end* of the adjacency the packet arrived on.

VERIFIED `[h.ldp]`, the parent-to-child memory:
`MplsT_LDP_Topo_Info = { mpls_ldp_session_table, ip_module_dptr, per_iface_ldp_array, out_strm, in_strm }`.
VERIFIED `[ldpmgr.c]`, `mpls_ldp_topo_start`: the manager fills it with
`in_strm = strm_to_tpal` and `out_strm = strm_from_tpal` — i.e. **the two field names are swapped**
relative to how the discovery and session children are given them. VERIFIED `[ldptopo.c]`: the
child's own initialisation then copies `strm_to_tpal = parent.in_strm` and
`strm_from_tpal = parent.out_strm`, so the second swap undoes the first and the child really does
send on the manager's `strm_to_tpal`, which is the correct stream towards TPAL. Only the two field
names in `MplsT_LDP_Topo_Info` are wrong; nothing observable is. Our port should name them
correctly and keep the same effective wiring.

### 11.3 The FEC used by topology LDP

VERIFIED `[ldptopo.c]`, `mpls_ldp_topo_redist_info_process`: the FEC name here is the **IP
destination of the route**, rendered into a string of at most `IPC_ADDR_STR_LEN` characters by
`ip_rte_from_ip_dest_fec_get`. It is *not* the seven-tuple of section 5.1. Our implementation must
therefore keep two FEC-name producers and one FTN keyed by whatever string either produced.

### 11.4 Reacting to route redistribution

VERIFIED `[ldptopo.c]`:

```
redist_info_process():
    ici = the interrupt's ICI; if null, return
    info = ici."redist info"; if null, return
    route = info.rte_table_entry                      # a *copy* of the IP forwarding entry
    type  = info.redist_type
    vpn_flm_entry_needed = (route's destination is a local network of this node)
    fec = string form of the route's destination
    if the node's label space is global:
        ls = label space 0
        switch type:
          IPC_REDIST_TYPE_WITHDRAW:      withdraw the FEC's binding from ls
          IPC_REDIST_TYPE_ADD:           add a binding for the FEC (and a formal FLM entry
                                         if vpn_flm_entry_needed)
          IPC_REDIST_TYPE_UPDATE:        update the FEC's binding against the new next-hop list
          IPC_REDIST_TYPE_UPDATE_DIRECT: do nothing (no FEC for a directly connected route)
        free the route copy
    else:
        write the log message "per-interface label space not supported" and do nothing
    destroy the ICI
```

Two hard facts, both VERIFIED `[ldptopo.c]`: **topology-driven LDP only works with a global label
space** (per-interface label spaces produce a log message and no bindings at all), and **a node's
own local networks get no label binding** except a formal FLM entry when VPNs need one, so that a
label request for a local prefix is answered with the null label and the upstream hop pops.

### 11.5 Label Request send and the pending queue

VERIFIED `[ldptopo.c]`, `mpls_ldp_topo_label_request_send`:

```
label_request_send(adj, out_iface, fec_list):
    if MPLS is not enabled on out_iface: return
    pkt = ldp_pdu, Message Type = Label Request, LDP Type = LDP (1),
          LDP Identifier = adj.local_ldp_identifier,
          sent on the session ICI stored in adj.session_ici_ptr
    pkt."Mandatory Parameters" = FEC TLV { fecs = fec_list }     , size 96 bits
    # no Optional Parameters: Hop Count would go here if loop avoidance were implemented
    send on strm_to_tpal
```

VERIFIED `[ldptopo.c]`, `mpls_ldp_topo_on_new_adjacency_queued_send`: requests that could not be
sent because the adjacency was not up yet are held in a string hash table keyed
`"<peer_router_name>-<iface_index>"`, each entry a list of
`{ label_space_handle, fecs_lptr }`. When an adjacency comes up, the queue for that key is drained
**from the tail** (`op_prg_list_remove (..., TAIL)`), i.e. in last-in-first-out order. Our port must
reproduce that order, because it determines the order of the label requests on the wire.

### 11.6 Answering a Label Request

VERIFIED `[ldptopo.c]`, `mpls_ldp_topo_label_request_packet_process`:

```
on Label Request (plain LDP):
    if LDP is disabled on the arrival interface: drop, no answer at all
    fec_tlv = pkt."Mandatory Parameters"; if empty: return
    fec = head of fec_tlv.fecs
    ls  = label space of local_adj.local_ldp_identifier.label_space_id
    reply_label = MPLSC_NULL_LABEL                      # the default answer
    binding = FTN entry for fec in ls
    if binding != null and binding has at least one NHLFE:
        reply_label = binding.label
    send a Label Mapping back on this adjacency with (fec, reply_label)
```

Two VERIFIED facts: **a request for an unknown FEC is answered with label 3**, not with a
No-Route notification; and **a FEC is never created because a neighbour asked about it** — the only
source of FECs on a node is its own IP forwarding table (the code says so explicitly). The loop
check that would also require the arrival interface to differ from the NHLFE's outgoing interface is
present only as a comment and is **not implemented**; the file states the assumption that the
routing protocol is loop-free. Section 23.

### 11.7 Processing a Label Mapping

VERIFIED `[ldptopo.c]`, `mpls_ldp_topo_label_mapping_packet_process`:

```
on Label Mapping (plain LDP):
    tlv = pkt."Mandatory Parameters"; if empty: return
    fec       = head of tlv.fec_tlv.fecs
    new_label = tlv.label_tlv
    ls    = label space of local_adj.local_ldp_identifier.label_space_id
    nhlfe = NHLFE for (local_adj.iface_index, fec) in ls
    if nhlfe != null: nhlfe.outgoing_label = new_label
    if new_label == MPLSC_NULL_LABEL:
        nhlfe.label_operation = POP
    else:
        route = longest-prefix match for the FEC's address in the real IP forwarding table
        if route == null: log "route not found" and return
        find the next hop of THAT route whose interface index equals local_adj.iface_index
        if found:
            next_hop.port_info.intf_tbl_index = IPC_INTF_TBL_INDEX_LDP_BIND
            next_hop.port_info.output_info.intf_name = the FEC string
        else:
            log "route not found" and leave the FEC unbound
    free the FEC copy
```

"Look the address up in the forwarding table" means the table's **own longest-prefix match**, not a
walk over the table stopping at the first prefix that contains the address: the entry list is in
(network, length) order, so such a walk picks the least specific route. With an aggregate 10/8 and
a more specific 10.0.5.0/24 it would mark the aggregate — pushing all of 10/8 into an LSP that
serves one /24 when the aggregate happens to leave by the same interface, and silently binding
nothing at all (the bind fails, and the /24 is never tried) when it does not. The withdrawal path
clears the mark by the *specific* prefix, so a wrongly marked aggregate would also never be
cleared. Our port calls `Fib::match` and checks the result.

**This is the hand-off to the data plane.** Marking the IP next hop with
`IPC_INTF_TBL_INDEX_LDP_BIND` and parking the FEC name in the next hop's interface-name slot is
exactly how IP later knows to invoke MPLS and what to put in the ICI's `mpls_fec_name` field
(section 3.3). Our port needs the same two fields on an IP next hop. Note also, VERIFIED
`[ldptopo.c]`: the marking is **not** done when the label is null, so a penultimate-hop FEC keeps
plain IP forwarding.

One property of the marker our port had to add: it must not change a next hop's **identity**. The
marker overwrites the interface index, and the ip module dedupes the next hops of a route when a
protocol re-announces it, so if the marked hop no longer compared equal to the hop the IGP
re-announces, every SPF run would append a duplicate and the prefix would silently become
multipath — roughly half its traffic bypassing the LSP. `NextHop::operator==` therefore compares
the *effective* interface (the parked physical index while the marker is set), and the marked hop
and the plain hop it was made from are the same hop.

### 11.8 Messages topology LDP does not implement

VERIFIED `[ldptopo.c]`, the comment in `mpls_ldp_topo_packet_process`: Label Withdraw and the other
LDP messages are deliberately not modelled, because the redistribution interrupt from the IP
forwarding table already tells LDP about every change; the consequence stated in the file is that
**the model's LDP converges faster than real LDP** and the time LDP would need to adapt to a routing
change is not modelled. Our implementation must document the same limitation. Section 23.

What a **route withdrawal** must still do, because the redistribution interrupt does report it: the
FEC's binding has to be released, not merely emptied. Our port's first version cleared the FTN
entry's binding list and left the entry, the `Nhlfe` record and the label it had allocated behind,
so one prefix flapping N times left N dead NHLFE records in the node's label space for the rest of
the run, each still carrying an old outgoing label and interface, and each walked by every later
`mpls_support_lsp_mappings_reset`. `LabelSpace::ftn_entry_release` now frees the FEC's own label,
marks the records reusable (a free list mirroring the label free list) and erases the entry, so a
flapping prefix leaves the tables exactly as it found them.

---

## 12. The LDP PDU and its TLVs

### 12.1 The packet format `ldp_pdu`

VERIFIED `[pk.ldp]` — exactly eleven fields, in this order, with these declared types and sizes:

| # | field | type | size (bits) | notes |
|---|---|---|---|---|
| 0 | `Version` | integer | 16 | default value **1** stored in the format |
| 1 | `PDU Length` | integer | 16 | never written by any code read; see below |
| 2 | `LDP Identifier` | structure | 48 | `MplsT_LDP_Identifier` = `{ router_name[256], label_space_id }` |
| 3 | `U` | integer | 1 | the RFC's unknown-message bit |
| 4 | `Message Type` | integer | 7 | one of the `MplsC_Ldp_*` codes |
| 5 | `Message Length` | integer | 16 | never written by any code read |
| 6 | `Message Id` | floating point | 64 | the sender's own per-run message counter (see below) |
| 7 | `Mandatory Parameters` | structure | 0 | size set per message by the sender (table below) |
| 8 | `LDP Type` | integer | 0 | `MPLSC_LDP_TYPE_LDP` = 1 or `MPLSC_LDP_TYPE_CR_LDP` = 2 |
| 9 | `Optional Parameters` | structure | 0 | size set per message by the sender |
| 10 | `prev_hop` | structure | 0 | present in the format; never written by any code read |

Fixed overhead of the format: `16 + 16 + 48 + 1 + 7 + 16 + 64` = **168 bits = 21 bytes**, plus
whatever the sender gives the three structure fields.

VERIFIED `[sup.c]`, `mpls_support_ldp_packet_create`: on every PDU the creator installs the session
ICI, creates the `ldp_pdu`, optionally sets `LDP Identifier`, sets `Message Id`, sets `Message
Type`, sets `LDP Type`, and (only for a Label Request) sets the record-route encapsulation flag.

The reference fills `Message Id` from the packet's own simulation packet id. **Our port must not**,
and this is a deliberate deviation (section 23): a packet id here encodes the partition the packet
was created in — the generator's stream index is the partition number — so a `Message Id` taken
from it would differ between a one-partition and a four-partition run of the same seed, and
CONTRACT.md's "same seed gives bit-identical results for any thread count" would not hold for a
packet trace or a results dump. The LDP manager keeps a monotone per-node counter instead, which
is also closer to what a real LDP message id is. As a general rule for this module: a packet id
never reaches a packet field, a statistic or a comparison.

UNVERIFIED: `PDU Length`, `Message Length`, `U` and `prev_hop` are declared in the format but no
code read ever writes them, so the simulated PDU length is the format's own fixed 168 bits plus the
sender-declared TLV sizes, not a value carried in a field. Listed in section 26.

### 12.2 Message types

VERIFIED `[h.ldp]`:

| name | value | implemented |
|---|---|---|
| `MplsC_Ldp_Notification` | 0x0001 | yes (status codes below) |
| `MplsC_Ldp_Hello` | 0x0100 | yes |
| `MplsC_Ldp_Initialization` | 0x0200 | yes |
| `MplsC_Ldp_KeepAlive` | 0x0201 | yes |
| `MplsC_Ldp_Address` | 0x0300 | **no** (never sent or handled) |
| `MplsC_Ldp_Address_Withdraw` | 0x0301 | **no** |
| `MplsC_Ldp_Label_Mapping` | 0x0400 | yes |
| `MplsC_Ldp_Label_Request` | 0x0401 | yes |
| `MplsC_Ldp_Label_Withdraw` | 0x0402 | received and discarded |
| `MplsC_Ldp_Label_Release` | 0x0403 | yes |
| `MplsC_Ldp_Label_Abort_Request` | 0x0404 | received and discarded |

### 12.3 TLV type codes

VERIFIED `[h.ldp]` — the full table is declared even though most are never put on the wire:

| name | value | used |
|---|---|---|
| `MplsC_Ldp_FEC` | 0x0100 | yes |
| `MplsC_Ldp_Address_List` | 0x0101 | no |
| `MplsC_Ldp_Hop_Count` | 0x0103 | no (loop avoidance not implemented) |
| `MplsC_Ldp_Path_Vector` | 0x0104 | no (loop detection not implemented) |
| `MplsC_Ldp_Generic_Label` | 0x0200 | yes (as the integer label in the mapping TLV) |
| `MplsC_Ldp_ATM_Label` | 0x0201 | no |
| Frame Relay Label | 0x0202 | no |
| `MplsC_Ldp_Status` | 0x0300 | yes |
| `MplsC_Ldp_Extended_Status` | 0x0301 | no |
| `MplsC_Ldp_Returned_PDU` | 0x0302 | no |
| `MplsC_Ldp_Returned_Message` | 0x0303 | no |
| `MplsC_Ldp_Common_Hello_Params` | 0x0400 | yes |
| IPv4 Transport Address | 0x0401 | no |
| `MplsC_Ldp_Configuration_Sequence_Number` | 0x0402 | no (declared in the optional-hello struct, never set) |
| IPv6 Transport Address | 0x0403 | no |
| `MplsC_Ldp_Common_Session_Params` | 0x0500 | yes |
| `MplsC_Ldp_ATM_Session_Parameters` | 0x0501 | no |
| `MplsC_Ldp_Frame_Relay_Session_Params` | 0x0502 | no |
| `MplsC_Ldp_Label_Request_Message_Id` | 0x0600 | no |

Note: the header's identifier for the Frame-Relay label TLV and for the two transport-address TLVs
contain spaces, so they are not usable C identifiers — they exist only as documentation of the code
point.

### 12.4 TLV payloads as OPNET models them

VERIFIED `[h.ldp]`:

```
MplsT_LDP_TLV_Hello_Mand = { hello_hold_time: double, T: int, R: int }
MplsT_LDP_TLV_Hello_Opt  = { IPv4_address, IPv6_address, config_seq_number }    # never sent
MplsT_LDP_TLV_Init_Mand  = { protocol_version, keep_alive_time: unsigned,
                             A, D, PVlim, Max_PDU_Length }
MplsT_LDP_TLV_Status     = { U, F, Error_Bit, Forward_Bit,
                             Status_Data: MplsT_Status_Code, Message_Id, Message_Type }
MplsT_LDP_TLV_FEC        = { fecs_lptr }                      # a list of FEC name strings
MplsT_LDP_TLV_ER         = { priority, routes_lptr }          # list of MplsT_LDP_TLV_ER_Hop
MplsT_LDP_TLV_ER_Hop     = { L, hop_address[256], hop_ip_address, link_name, stat_index }
MplsT_LDP_TLV_Label_Mapping          = { fec_tlv, label_tlv: MplsT_Label }     # plain LDP
MplsT_CR_LDP_TLV_Label_Mapping_Mand  = { fec_tlv, label_tlv: int }             # CR-LDP
MplsT_CR_LDP_TLV_Label_Request_Opt   = { fec_tlv, er_tlv }
MplsT_CR_LDP_TLV_Label_Release_Opt   = { released_label, lsp_id_ptr }
MplsT_LSP_Identifier = { router_name[256], lsp_id, lsp_name, lsp_objid, next_hop_addr }
```

The explicit-route hop's `L` flag is the RFC's loose bit:
`MPLSC_Node_Specification_Strict` = 0, `MPLSC_Node_Specification_Loose` = 1. VERIFIED `[h.ldp]`.
A hop is identified by a **node name string** (`hop_address`) as well as by an IP address; the LSP
manager compares the name, not the address (section 10.2). Section 23.

### 12.5 Per-message TLV sizes on the wire

All VERIFIED, from the `op_pk_fd_set` calls in the senders:

| message | sender | Mandatory Parameters | bits | Optional Parameters | bits |
|---|---|---|---|---|---|
| Hello | `[disc.c]` | Common Hello Params | **32** | — | — |
| Initialization | `[sess.c]` | Common Session Params | **72** | — | — |
| KeepAlive | `[sess.c]` | — | — | — | — |
| Label Request (CR-LDP) | `[lspmgr.c]` | LSP identifier | **96** | `{ FEC TLV, ER TLV }` | **200** |
| Label Mapping (CR-LDP) | `[lspmgr.c]` | `{ FEC TLV, label }` | **128** | LSP identifier | **96** |
| Label Release (CR-LDP) | `[lspmgr.c]` | FEC TLV | **32** | `{ label, LSP id }` | **32** |
| Notification (CR-LDP) | `[lspmgr.c]` | Status TLV | **112** | LSP id (3 codes only) | **32** |
| Label Request (plain LDP) | `[ldptopo.c]` | FEC TLV | **96** | — | — |
| Label Mapping (plain LDP) | `[ldptopo.c]` | `{ FEC TLV, label }` | **96** | — | — |

Every one of these is a **constant**, independent of how many FECs or ER hops the TLV actually
contains. Total PDU size = 168 bits + the sizes above. Section 23.

### 12.6 Status codes

VERIFIED `[h.ldp]`, `MplsT_Status_Code`, in declaration order so the integer values are fixed:

| value | name |
|---|---|
| 0 | `MplsC_LDP_Success` |
| 1 | `MplsC_LDP_Bad_LDP_Identifier` |
| 2 | `MplsC_LDP_Bad_Protocol_Version` |
| 3 | `MplsC_LDP_Bad_PDU_Length` |
| 4 | `MplsC_LDP_Unknown_Message_Type` |
| 5 | `MplsC_LDP_Bad_Message_Length` |
| 6 | `MplsC_LDP_Unknown_TLV` |
| 7 | `MplsC_LDP_Bad_TLV_Length` |
| 8 | `MplsC_LDP_Malformed_TLV_Value` |
| 9 | `MplsC_LDP_MplsC_LDP_Hold_Timer_Expired` |
| 10 | `MplsC_LDP_Shutdown` |
| 11 | `MplsC_LDP_Loop_Detected` |
| 12 | `MplsC_LDP_Unknown_FEC` |
| 13 | `MplsC_LDP_No_Route` |
| 14 | `MplsC_LDP_No_Label_Resources` |
| 15 | `MplsC_LDP_Label_Resources_Available` |
| 16 | `MplsC_LDP_Session_Rejected_No_Hello` |
| 17 | `MplsC_LDP_Session_Rejected_Parameters_Advertisement_Mode` |
| 18 | `MplsC_LDP_Session_Rejected_Parameters_Max_PDU_Length` |
| 19 | `MplsC_LDP_KeepAlive_Timer_Expired` |
| 20 | `MplsC_LDP_Label_Request_Aborted` |
| 21 | `MplsC_LDP_Missing_Message_Parameters` |
| 22 | `MplsC_LDP_Unsupported_Address_Family` |
| 23 | `MplsC_LDP_Session_Rejected_Bad_KeepAlive_Time` |
| 24 | `MplsC_LDP_Internal_Error` |
| 25 | `MplsC_LDP_Route_Recovered` |

Note that the ninth name is a copy-paste artefact in OPNET's header (the prefix appears twice) and
that `MplsC_LDP_Route_Recovered` (25) is an OPNET extension with no RFC counterpart. Only
`MplsC_LDP_No_Route`, `MplsC_LDP_Route_Recovered` and `MplsC_LDP_Label_Request_Aborted` are ever
sent (section 10.7). Section 23.

### 12.7 Request types

VERIFIED `[h.ldp]`: `MPLSC_NON_EGRESS_ROUTER_REQUEST` = 1,
`MPLSC_EGRESS_ROUTER_REQUEST` = 2. These are not on the wire; they are the LSP manager's
classification of a received Label Request, derived from whether the ER TLV is empty.

---

## 13. `rsvp` — the RSVP-TE process

### 13.1 State table

VERIFIED `[rsvp.c]` — three states; all real work happens on self-loops out of `idle`.

| # | state | kind | enter executive |
|---|---|---|---|
| 2 | `init1` | forced | set up the state variables, then add this process to the registry (`protocol = "rsvp"`, `module id`, `RSVP Status` as a pointer to the status flag); register the record-route callback for the `"rsvp"` format (once per simulation) |
| 0 | `init2` | unforced | (empty) |
| 1 | `idle` | unforced | (empty) |

| from | to | condition | action |
|---|---|---|---|
| `init1` | `init2` | default (forced) | — |
| `init2` | `idle` | `IP_OR_MPLS_NOTIF` | — |
| `init2` | `init2` | default | — |
| `idle` | `idle` | `PATH` | `rsvp_process_path_msg ()` |
| `idle` | `idle` | `RESV` | `rsvp_process_resv_msg ()` |
| `idle` | `idle` | `WAIT` | — (nothing; just absorbs the event) |
| `idle` | `idle` | `SEND_LABEL` | `rsvp_send_label ()` |
| `idle` | `idle` | `FAIL_REC` | `rsvp_lsp_fail_rec ()` |
| `idle` | `idle` | `REFRESH` | `rsvp_send_refresh_msg ()` |
| `idle` | `idle` | `ERR_CONFIRM` | `rsvp_process_err_con_msg ()` |
| `idle` | `idle` | `SENDER` | `rsvp_sender_start_session ()` |
| `idle` | `idle` | `TEAR` | `rsvp_process_tear_msg ()` |

**The evaluation order of the nine `idle` conditions is exactly as listed** (`PATH`, `RESV`,
`WAIT`, `SEND_LABEL`, `FAIL_REC`, `REFRESH`, `ERR_CONFIRM`, `SENDER`, `TEAR`) and there is **no
default arc**, so an event matching none of them is an engine-level error. VERIFIED `[rsvp.c]`.

### 13.2 Transition conditions

All VERIFIED `[rsvp.c]`. `event_info` is the `RsvpT_Event_Info` record filled by the `idle` exit
executive (section 13.4).

| macro | definition |
|---|---|
| `IP_OR_MPLS_NOTIF` | remote interrupt with code `RsvpC_Ip_Notif` (0) **or** `RsvpC_Mpls_Notif` (101) |
| `SENDER` | remote interrupt, code `RsvpC_Sender`, **and** `Ingress_LER == false` |
| `PATH` | stream interrupt and arrived message type is `RsvpC_Path` |
| `RESV` | (stream, `RsvpC_Resv`, interface supports RSVP) **or** (remote, `RsvpC_Reserve`) **or** (stream, `RsvpC_Resv`, `resv_message_with_label == true`) |
| `PATH_TEAR` | (stream, `RsvpC_Path_Tear`) **or** (remote, `RsvpC_Path_Release`) |
| `RESV_TEAR` | (stream, `RsvpC_Resv_Tear`, interface supports RSVP) **or** (remote, `RsvpC_Resv_Release`) **or** (stream, `RsvpC_Resv_Tear`, `lsps_exist == true`) |
| `TEAR` | `PATH_TEAR` or `RESV_TEAR` |
| `NO_INTF_SUPPORT` | stream, interface does **not** support RSVP, message is `Resv` or `Resv_Tear`, and `resv_message_with_label == false` |
| `RESV_ERROR` | stream, `RsvpC_Resv_Error` |
| `RESV_CONF` | stream, `RsvpC_Resv_Conf` |
| `ERR_CONFIRM` | `RESV_CONF` or `NO_INTF_SUPPORT` or `RESV_ERROR` |
| `SEND_LABEL_REQUEST` | self with `RsvpC_Setup_Lsp`, or self with `RsvpC_Reroute_LSP`, or self with `RsvpC_Setup_Bypass_Tunnel`, or remote with `RsvpC_Setup_Lsp` |
| `WAIT` | remote interrupt with code `RsvpC_Wait` |
| `SIGNAL_LSP` | `SEND_LABEL_REQUEST` or `WAIT` (defined but **not used as a transition condition**) |
| `SEND_LABEL` | self interrupt with code `RsvpC_Send_Label` |
| `REFRESH` | self interrupt with code `RsvpC_State_Refresh` |
| `FAIL_REC` | interrupt type `OPC_INTRPT_FAIL` or `OPC_INTRPT_RECOVER` |

Note the consequences, all VERIFIED `[rsvp.c]`:

- `SEND_LABEL_REQUEST` and `SIGNAL_LSP` have no arc in the FSM. LSP setup is driven entirely by
  `op_intrpt_schedule_call` callbacks (`rsvp_send_label_request`), which run **outside** an
  ordinary interrupt context; the callback therefore initialises `event_info` itself with
  `intrpt_type = OPC_INTRPT_PROCEDURE`. Our engine needs the same "scheduled call" mechanism and
  the same convention.
- `RESV` and `RESV_TEAR` accept a message **even on an interface with RSVP disabled** when it
  carries a label (`resv_message_with_label`) or when MPLS LSPs exist. That is how RSVP-TE keeps
  working on interfaces where classical RSVP was turned off (section 15.6).
- `SENDER` is suppressed on a node that is an ingress LER, so a node signalling LSPs ignores
  classical application sender requests.

### 13.3 Interrupt codes (`RsvpT_Intrpt_Type`)

VERIFIED `[h.rsvp]`, in declaration order:

| value | name | meaning |
|---|---|---|
| 0 | `RsvpC_Ip_Notif` | IP has finished its interface-table init and RSVP is enabled somewhere |
| 1 | `RsvpC_Sender` | application downcall: start a sender |
| 2 | `RsvpC_Reserve` | application downcall: make a reservation |
| 3 | `RsvpC_Resv_Release` | application downcall: release a reservation |
| 4 | `RsvpC_Path_Release` | application downcall: release a path |
| 5 | `RsvpC_State_Refresh` | self: refresh timer |
| 6 | `RsvpC_Resv_State_Refresh` | (declared, not used as a code in the files read) |
| 7 | `RsvpC_Setup_Lsp` | set up an LSP |
| 8 | `RsvpC_Send_Label` | self: egress should answer a label request |
| 9 | `RsvpC_Lsps_exist` | (declared) |
| 10 | `RsvpC_Wait` | wait, LSP start time has not arrived yet |
| 11 | `RsvpC_Intrpt_Invalid` | |
| 12 | `RsvpC_Reroute_LSP` | retry/reroute an LSP |
| 13 | `RsvpC_Setup_Bypass_Tunnel` | signal a bypass tunnel |
| 14 | `RsvpC_Lsp_End` | LSP end time reached |
| 100 | `RsvpC_Mpls_Ingress_Ler_Notif` | from `mpls_mgr`: this node is an ingress LER |
| 101 | `RsvpC_Mpls_Notif` | from `mpls_mgr`: generic notification |

Note the enumerator ordering quirk in the header: a comment sits between `RsvpC_Setup_Bypass_Tunnel`
and `RsvpC_Lsp_End`, so `RsvpC_Lsp_End` is 14, not 13 — read the values from the order, not from the
comment placement. VERIFIED `[h.rsvp]`.

The two codes 100 and 101 match `MplsC_Ingress_Ler_Intrpt` = 100 and `MplsC_Rsvp_TE_Intrpt` = 101
on the MPLS side (section 1.3), so the two modules share one code space. VERIFIED `[h.mpls]
[h.rsvp]`.

### 13.4 `init2` exit executive

VERIFIED `[rsvp.c]`. On `IP_OR_MPLS_NOTIF`:

1. Register `"rsvp"` with IP as a higher-layer protocol with id `IpC_Protocol_Rsvp`.
2. Take the handles of the common routing table and of the interface table from ip.
3. Get a pointer to the multicast routing table.
4. Finish state-variable initialisation (section 13.5).
5. Find the application/RSVP interface process's module id.
6. Initialise the notification log handles.
7. Schedule the first refresh (`rsvp_refresh_schedule`).

On a **stream** interrupt in `init2` (a packet arriving before initialisation): the packet is read
off the stream and destroyed, and the accompanying ICI destroyed. Any other interrupt type does
nothing. VERIFIED `[rsvp.c]`.

### 13.5 State the process owns, and the refresh jitter

VERIFIED `[rsvp.c]`, `rsvp_sv_init`.

At `OPC_INTRPT_BEGSIM` (state `init1`): process model name `"rsvp"`; `rsvp_status = false`; learn
module, node and subnet objid and the node's hierarchical name; register in the process registry
with `protocol = "rsvp"`, `module id` and a pointer to `rsvp_status`; null the two
downstream-hop hash tables; `te_graphs_obtained = false`.

At the IP/MPLS notification: `rsvp_status = true`; create the four state lists
(`path_state_list_ptr`, `resv_state_list_ptr`, `traffic_cntrl_state_list_ptr`,
`blockade_state_list_ptr`); `number_success_resv = number_reject_resv = 0`; read the
`RSVP Protocol Parameters` compound's row 0 and from it

```
lifetime_multiplier  = row."Lifetime Multiplier"
blockade_multiplier  = row."Blockade Multiplier"
waiting_time         = row."Waiting Time"
refresh_timer        = row."Refresh Interval"
refresh_timer        = (0.5 + uniform(0,1)) * refresh_timer       # RFC 2205 section 3.7 jitter
```

then register the 13 local and 2 global statistics (section 19.3), write 0 into the path-state and
resv-state counters, and decide `lsps_exist` =
(`LSP Signaling Protocol` == RSVP **and** some dynamic LSP exists in the scenario).

If `lsps_exist` or the interrupt code was `RsvpC_Mpls_Notif`, RSVP additionally: creates its dynamic
LSP detail list; clears `mpls_initialized` and `mpls_mgr_enabled`; registers for
`OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER`; sets the module attributes `failure intrpts` and
`recovery intrpts` to `OPC_INTRPT_NETWORK_WIDE`; sets `Ingress_LER = false`; and schedules an
end-of-simulation callback that exports the LSP routes.

**The `refresh_timer` jitter draw is a single `uniform(0,1)` per node at initialisation**, so the
whole network's refresh phases are decorrelated but each node's own interval is constant for the
run. VERIFIED `[rsvp.c]`. Our port must take that draw from a named, per-node RNG stream
(section 24).

### 13.6 `idle` exit executive: event classification

VERIFIED `[rsvp.c]`:

```
on event in idle:
    rsvp_event_info_init ()                      # clears the whole RsvpT_Event_Info
    event_info.intrpt_type = interrupt type
    event_info.intrpt_code = interrupt code
    switch type:
      SELF:
        if code == RsvpC_State_Refresh: (only tracing)
        if code == RsvpC_Send_Label:    (nothing; the arc does the work)
      REMOTE:
        if code == RsvpC_Mpls_Ingress_Ler_Notif:
            rsvp_handle_mpls_intrpt_at_ingress ()         # section 15.1
        else if code == RsvpC_Ip_Notif or RsvpC_Mpls_Notif:
            event_info.intrpt_code = RsvpC_Wait           # rewritten, so the WAIT arc is taken
        else:                                            # application downcall
            event_info.appl_rsvp_ici = the interrupt ICI
            event_info.session_ptr   = ici."Session"
      STREAM:
        rsvp_process_incoming_packet ()                  # fills message_type, in_interface,
                                                         # session, sender, addresses,
                                                         # intf_supports_rsvp
```

The deliberate **rewrite of the interrupt code to `RsvpC_Wait`** for a late IP/MPLS notification is
how RSVP absorbs a second notification without re-initialising. VERIFIED `[rsvp.c]`.

---

## 14. RSVP messages and objects

### 14.1 The packet format `rsvp`

VERIFIED `[pk.rsvp]` — exactly two fields:

| # | field | type | declared size (bits) | content |
|---|---|---|---|---|
| 0 | `header` | structure | 64 | `RsvpT_Header` |
| 1 | `fields` | structure | 896 | `RsvpT_Message_Fields` |

Both sizes are overridden per message when the packet is built: the header field is set to
`RSVP_MSG_HEADER_SIZE * 8` and the fields field to `(packet_size - RSVP_MSG_HEADER_SIZE) * 8`, then
`op_pk_total_size_set` sets the whole packet to `packet_size * 8` bits. VERIFIED `[rmsg.c]`,
`rsvp_msg_packet_create`.

So the 896-bit figure in the format is only the editor's placeholder; the real size is computed
(section 14.4). The format also installs ODB print procedures for both fields. VERIFIED
`[rlog.c]`.

### 14.2 Header and message types

VERIFIED `[h.rsvp]`:

```
RsvpT_Header = { message_type: RsvpT_Message_Type, message_length: int }   # length in BYTES
```

| value | name |
|---|---|
| 1 | `RsvpC_Path` |
| 2 | `RsvpC_Resv` |
| 3 | `RsvpC_Path_Error` |
| 4 | `RsvpC_Resv_Error` |
| 5 | `RsvpC_Path_Tear` |
| 6 | `RsvpC_Resv_Tear` |
| 7 | `RsvpC_Resv_Conf` |
| 8 | `RsvpC_Set_LSP` |
| -1 | `RsvpC_Message_Type_Undef` |

`RsvpC_Set_LSP` (8) is an OPNET-internal marker written into `event_info.message_type`, never put
on the wire. VERIFIED `[rsvp.c]`, `rsvp_handle_mpls_intrpt_at_ingress`. Section 23.

### 14.3 Objects, field by field

VERIFIED `[h.rsvp]`. The "size" column is the per-object byte count stated in the packet format's
own field comments where one is given, and the size constant actually used in the arithmetic
otherwise; the two agree except where noted.

`RsvpT_Message_Fields` (the body of every RSVP message):

| member | type | size | present in |
|---|---|---|---|
| `session_ptr` | `RsvpT_Session*` | 12 bytes | every message |
| `hop` | `IpT_Address` | 12 bytes | every Path and Resv message (previous hop for Path, next hop for Resv) |
| `time_values` | double | 8 bytes | every Path and Resv message (the sender's refresh period R) |
| `explicit_route_obj_ptr` | `RsvpT_Explicit_Route*` | 8 bytes | Path, when signalling an LSP |
| `label_request_obj_ptr` | `RsvpT_Label_Request*` | 28 bytes | Path, when signalling an LSP |
| `error_spec_ptr` | `RsvpT_Error*` | 12 bytes | PathErr, ResvErr, ResvConf |
| `scope_list_ptr` | list of `IpT_Address` | 4 bytes per address + 4 | Resv (multicast wildcard scope) |
| `style` | `RsvpT_Style` | 8 bytes | every Resv message |
| `nd_to_confirm` | `IpT_Address` | 8 bytes | Resv, ResvConf |
| `sender_descr_list_ptr` | list of `RsvpT_Sender_Descr*` | see section 14.4 | every message |
| `in_tspec_ptr` | `RsvpT_Tspec*` | **0** (simulation only) | Path |
| `sender_nd_objid` | `Objid` | **0** (simulation only) | |
| `downstream_nd_objid` | `Objid` | **0** (simulation only) | |
| `msg_tunnel_type` | `RsvpT_Tunnel_Type` | **0** (simulation only) | |
| `route_data_lptr` | list | **0** (simulation only) | |

The last five members are explicitly documented in the header as OPNET-specific and as not
contributing to the packet size — our port must keep them out of its size accounting. VERIFIED
`[h.rsvp]`.

Sub-objects:

```
RsvpT_Session        = { dest_address, dest_port, protocol_id, lsp_id_ptr, fast_reroute_flags: char }
RsvpT_Sender         = { sender_addr, sender_port, lsp_id_ptr }      # = SENDER_TEMPLATE / FILTER_SPEC
RsvpT_LSP_Identifier = { lsp_name, lsp_objid }
RsvpT_Tspec          = { bucket_rate, bucket_size, delay, lsp_label }  # = SENDER_TSPEC / FLOWSPEC
RsvpT_Sender_Descr   = { traff_spec_ptr, sender_list_ptr, record_route_obj_ptr }
RsvpT_Explicit_Route = { explicit_routes_lptr }                       # list of RsvpT_Route_Hop
RsvpT_Record_Route   = { record_routes_lptr }                         # list of RsvpT_Route_Hop
RsvpT_Route_Hop      = { L, type, hop_address, node_name, incoming_label, frr_flags: char }
RsvpT_Label_Request  = { type, layer_3_protocol_id, atm_label_range_ptr, fr_label_range_ptr }
RsvpT_ATM_label      = { M, min_vci, max_vci, min_vpi, max_vpi }
RsvpT_FR_label       = { min_dlci, max_dlci }
RsvpT_Error          = { node_address, error_code, in_place_flag }
```

`RsvpT_Route_Hop.type` is documented as 1 = IPv4 prefix, 2 = IPv6 prefix, 32 = AS number; `L` is
the loose bit (`STRICT_HOP` = 0, `LOOSE_HOP` = 1 in `[rsvp.c]`). `RsvpT_Label_Request.type` is
0 = no range, 1 = ATM, 2 = Frame Relay. VERIFIED `[h.rsvp] [rsvp.c]`.

**The label itself travels in `RsvpT_Tspec.lsp_label`**, i.e. inside the flowspec of the Resv
message, not in a separate LABEL object. `RsvpT_LSP_Label` is an `unsigned int`. VERIFIED
`[h.rsvp] [rsvp.c]`. Section 23.

Reservation styles, VERIFIED `[h.rsvp]`: `RsvpC_Style_Undef` = 0, `RsvpC_Wild_Card` = 1,
`RsvpC_Fixed_Filter` = 2, `RsvpC_Shared_Explicit` = 3.

Error codes, VERIFIED `[h.rsvp]` (note the gap at 2, which is never used):

| value | name |
|---|---|
| 0 | `RsvpC_Err_Confirmation` |
| 1 | `RsvpC_Err_Admis_Cntrl_Fail` |
| 3 | `RsvpC_Err_No_Path_Inf` |
| 4 | `RsvpC_Err_No_Sender` |
| 5 | `RsvpC_Err_Confl_Resv_Style` |
| 6 | `RsvpC_Err_LSPs_Not_Supported` |
| 7 | `RsvpC_Err_LSP_Res_Not_Avail` |
| -1 | `RsvpC_Err_Not_Used` |

Fast-reroute flag bits, VERIFIED `[h.rsvp]`:

| bit | in `RsvpT_Session.fast_reroute_flags` | in `RsvpT_Route_Hop.frr_flags` |
|---|---|---|
| 0 (0x01) | `RSVPC_LOCAL_PROTECTION_DESIRED` | `RSVPC_LOCAL_PROTECTION_AVAILABLE` |
| 1 (0x02) | `RSVPC_LABEL_RECORDING_DESIRED` | `RSVPC_LOCAL_PROTECTION_IN_USE` |
| 2 (0x04) | `RSVPC_BANDWIDTH_PROTECTION_DESIRED` | `RSVPC_BANDWIDTH_PROTECTION` |
| 3 (0x08) | `RSVPC_NODE_PROTECTION_DESIRED` | `RSVPC_NODE_PROTECTION` |

with `RSVPC_INITIALIZE_FLAGS` = 0. Other constants: `RSVP_ANY_SENDER_OBJID` = -1,
`RSVP_TIMER_UNDEF` = -1.0, `RSVPC_NOT_USED` = -1. VERIFIED `[h.rsvp]`.

### 14.4 Message sizes (bytes)

VERIFIED `[rmsg.c]` and the constants in `include/rsvp_msg_support.h`:

| constant | bytes |
|---|---|
| `RSVP_MSG_HEADER_SIZE` | 8 |
| `RSVP_MSG_PATH_SIZE` | 112 |
| `RSVP_MSG_PATH_TEAR_SIZE` | 76 |
| `RSVP_MSG_RESV_FIXED_PART_SIZE` | 48 |
| `RSVP_MSG_RESV_ERR_FIXED_PART_SIZE` | 52 |
| `RSVP_MSG_RESV_TEAR_FIXED_PART_SIZE` | 40 |
| `RSVP_MSG_RESV_CONF_FIXED_PART_SIZE` | 48 |
| `RSVP_MSG_OBJECT_HEADER_SIZE` | 4 |
| `RSVP_MSG_SCOPE_ADDR_SIZE` | 4 |
| `RSVP_MSG_RESV_CONFIRM_OBJ_SIZE` | 8 |
| `RSVP_MSG_TSPEC_SIZE` | 32 |
| `RSVP_MSG_SENDER_TEMPLATE_SIZE` | 12 |

```
msg_size(type, fields) -> bytes:
    if type == Path:        return 112                     # fixed; NOTHING is added
    if type == Path_Tear:   return 76                      # fixed; NOTHING is added
    total = 0
    if type == Resv:
        if fields.scope_list non-empty: total  = 4 + 4 * |scope_list|
        if fields.nd_to_confirm valid:   total += 8
        total += 48
    elif type == Resv_Error:
        if fields.scope_list non-empty: total  = 4 + 4 * |scope_list|
        total += 52
    elif type == Resv_Tear:
        if fields.scope_list non-empty: total  = 4 + 4 * |scope_list|
        total += 40
    elif type == Resv_Conf:
        total = 48
    total += sum over each sender descriptor of ( 32 + 12 * |sender_list| )
    return total
```

Three facts to copy exactly, all VERIFIED `[rmsg.c]`. The Path and PathTear sizes **return early**,
so the sender-descriptor contribution is *not* added to them — a Path message is always 112 bytes
however many senders or explicit-route hops it carries. The scope-object size **replaces** `total`
rather than adding to it (assignment, not `+=`), which is harmless only because `total` is 0 at
that point. And the figure this function returns **already includes the eight header bytes**: its
own comment says so, `rsvp_msg_header_create` is handed that same number for `message_length`, the
fields field is sized `(packet_size - RSVP_MSG_HEADER_SIZE) * 8` and the whole packet
`packet_size * 8` (section 14.1). Adding the header on top of it — which our port did until this
was corrected — makes every Path, Resv, PathTear, ResvErr, ResvTear and ResvConf eight bytes too
big and its `message_length` eight too high, a 7 % inflation of every Path that moves any
control-traffic aggregate. Section 23.

### 14.5 ICIs

VERIFIED `[ici]`, `rsvp/rsvp_req.ic.m` — the application-to-RSVP request ICI has seven fields:

| field | type | default |
|---|---|---|
| `Session` | structure | null |
| `Sender` | structure | null |
| `Flow` | structure | null |
| `Incoming Traffic` | structure | null |
| `Style` | integer | **0** |
| `Sender Descriptor` | structure | null |
| `RSVP Profile` | structure | null |

VERIFIED `[ici]`, `mpls/mpls_dyn_lsps.ic.m` — one field, `dynamic_lsps` (structure, default null):
the list of `MplsT_LSP_Detail` (`{ lsp_name[256], weight }`) that `mpls_mgr` hands to LDP or RSVP.

VERIFIED `[rsvp.c]`: RSVP talks to IP's traffic-control side through the ICI format
`ip_rte_req_v4`, setting `RSVP Traffic Control Request` to an `RsvpT_TC_Ici_Struct` and `type` to
`IpC_Rte_Rsvp_Ici`; and it routes its own packets by giving IP an `RsvpT_Rte_Ici_Struct`
(`{ intf_index, next_hop_addr }`). VERIFIED `[h.rsvp] [rsvp.c]`.

---

## 15. RSVP-TE algorithms

### 15.1 Ingress: from the MPLS notification to the first Path message

VERIFIED `[rsvp.c]`, `rsvp_handle_mpls_intrpt_at_ingress`:

```
on remote interrupt, code RsvpC_Mpls_Ingress_Ler_Notif:
    Ingress_LER = true
    my_dynamic_lsps_details = interrupt ICI."dynamic_lsps"
    destroy that ICI
    rsvp_lsp_info_list_init ()                        # turn the name list into path-info pointers
    rsvp_lsps_sort_and_schedule ()
    event_info.message_type = RsvpC_Set_LSP
    event_info.intrpt_code  = RsvpC_Wait              # so the WAIT arc absorbs this event
```

VERIFIED `[rsvp.c]`, `rsvp_lsps_sort_and_schedule`:

```
sort_and_schedule():
    if the sorted bypass-tunnel list has not been built: build it
    for each dynamic LSP of this node:
        if bypass tunnels exist and this LSP is one of them: skip it
            # a bypass tunnel is signalled only when a primary LSP asks for it
        schedule_call(attrs.start_time, RsvpC_Setup_Lsp, rsvp_send_label_request, lsp)
        if attrs.end_time >= 0.0:
            schedule_call(attrs.end_time, RsvpC_Lsp_End, rsvp_end_lsp, lsp.name)
```

### 15.2 `rsvp_send_label_request` — building and sending the Path message

VERIFIED `[rsvp.c]` (function at line 5837):

```
send_label_request(lsp, code):
    rsvp_event_info_init(); event_info.intrpt_type = OPC_INTRPT_PROCEDURE
    event_info.intrpt_code = code
    if code == RsvpC_Wait: return                       # start time not reached yet
    if not mpls_initialized: rsvp_initialize_mpls (); mpls_initialized = true
    ps = new path state
    ps.label_request_obj  = new label request object
    ps.explicit_route_obj = new explicit route object
    attrs = lsp.path_attrs
    attrs.lsp_active = false
    if attrs.estab_start_time == 0: attrs.fail_time = 0.0
    attrs.estab_start_time = now                       # start of the setup-time measurement
    rsvp_path_state_build (ps, lsp)                    # fills session, sender, tspec, ERO (15.3)
    ps.exp_time = now + refresh_timer                  # the LSP must come up within one refresh
    if code == RsvpC_Setup_Bypass_Tunnel: ps.mpls_tunnel_type = MplsC_Bypass_Tunnel
    if attrs.tunnel_type == MplsC_VPN_Tunnel: ps.mpls_tunnel_type = MplsC_VPN_Tunnel

    hop = (|ps.explicit_route_obj.routes| > 0) ? routes[0] : null
    if hop == null:
        free ps; rsvp_start_lsp_switchover (lsp, RSVPC_LSP_RETRY_BEFORE_TIMER_EXPIRY); return

    if hop.hop_address is not multicast:
        (next_hop, out_iface) = unicast_route_query (hop.hop_address)
    if the query failed:
        log "route not found"
    else:
        set the path state's outgoing-interface list to { out_iface, next_hop }
    insert ps at the HEAD of path_state_list
    node = node objid of next_hop
    if node valid and the outgoing interface has MPLS info:
        ok = cspf_rc_constraint_conformance_check (iface.supported_resource_class,
                                                   attrs.constraints.include_rc_bit_stream,
                                                   attrs.constraints.exclude_rc_bit_stream)
        if ok:
            route_data = new list; add the initial route info
            n = rsvp_msg_path_send (ps, RsvpC_Path, invalid in-iface, refresh_timer, route_data)
            attrs.retry_evhandle = schedule_call (now + attrs.retry_timer,
                                     RSVPC_LSP_RETRY_ON_TIMER_EXPIRY,
                                     rsvp_start_lsp_switchover, lsp)
            statistics: Path messages sent += n
        else: log "route not found", reason: the outgoing interface's resource class does not match
    else:     log "route not found", reason: the outgoing interface is not a usable IP interface
```

Four rules, VERIFIED `[rsvp.c]`. The path state's expiry is set to **one refresh interval**, not
`refresh * lifetime_multiplier`, while the LSP is being set up — so an LSP that does not come up
within one refresh interval loses its path state. The resource-class check is applied to **every**
first hop, strict or loose, with a comment saying the hop-type field cannot be trusted. The
`insert ps at the HEAD` above sits **outside** the route-query if/else and none of the three
failure branches removes it, so a failed setup attempt leaves one path state behind until the next
refresh tick deletes it — which the refresh pass counts into `RSVP.Number of Path States` and runs
its resv-state update over. Our port inserts it the same way; an earlier version returned before
the insert on a route-query failure and erased it again on a resource-class failure, which is one
state fewer than the reference reports. And the retry event's handle is **kept**: it is cancelled
when the Resv comes back (section 15.5) and again at the top of a switchover (section 15.9).
Without that cancellation an established LSP is torn down and re-signalled one retry timer after
it came up — with the release path of section 15.8 in place, that tore the whole LSP down.

### 15.3 Path-state construction and CSPF

VERIFIED `[rsvp.c]`, `rsvp_explicit_route_to_dest_get`:

```
explicit_route_to_dest(lsp) -> ERO:
    read the CSPF (OSPF) and IS-IS TE graphs once
    attrs = lsp.path_attrs
    bandwidth = attrs.constraints.bandwidth
    delay     = attrs.constraints.delay
    include_rc = attrs.constraints.include_rc_bit_stream
    exclude_rc = attrs.constraints.exclude_rc_bit_stream
    include_rc_type = attrs.constraints.include_all ? RC_Include_All : RC_Include_Any
    route = highest-priority configured route all of whose hops are currently valid
    if route == null: log "no route found" (node, dest, lsp name); return
    drop a redundant last hop (last strict hop and LSP destination are the same node
                               reached through two different addresses)
    src = attrs.source_address, or this node's first loopback if unset/default
    for each configured hop H of the route:
        if H's address is local to this node: remove H from the route and continue
        dst = H.hop_ip_address
        if H.hop_type == strict:
            path = [ dst ]                              # assumed directly connected
        else if IS-IS TE is present:
            path = isis_te_cspf_rte_compute (src, dst,
                       Bandwidth = bandwidth, Delay = delay,
                       include_rc_type = include_rc, RC_Exclude = exclude_rc)
        else if the CSPF (OSPF) graph is present:
            path = cspf_rte_compute (src, dst, same four constraints)
        else: path = null
        if |path| == 0: break                            # give up on this route
        append every hop of path to the ERO (with its TPAL node name)
    return the ERO
```

Three VERIFIED facts: **IS-IS TE is preferred over OSPF CSPF when both exist** (with a comment that
its CSPF computation is more comprehensive); **a strict hop is never run through CSPF** — it is
taken as given and assumed directly connected, with the bandwidth and resource-class checks done
later; and a configured hop that is one of this node's own addresses is silently dropped, so
configuring the source node as the first hop is tolerated.

The constraint types passed to CSPF are, VERIFIED `include/cspf_defs.h`:
`CspfC_Resource_Type_Bandwidth` = 1, `_Delay` = 2, `_Hop_Count` = 3, `_RC_Include_Any` = 4,
`_RC_Include_All` = 5, `_RC_Exclude` = 6; and the metric choice is
`CspfC_Metric_Cost` = 0 or `CspfC_Metric_Delay` = 1.

### 15.4 Egress: answering with a label

VERIFIED `[rsvp.c]`, `rsvp_send_label`:

```
send_label():                                  # on the self interrupt RsvpC_Send_Label
    ps = TAIL of path_state_list                # the state just created by the Path message
    rs = new resv state built from ps
    traversing_lsp_objid/name = ps.sender.lsp_id.{lsp_objid, lsp_name}
    rs.next_hop    = ps.previous_hop
    out_iface      = ps.in_intf                 # answer on the interface the Path arrived on
    rs.lsp_label = rs.flowspec.lsp_label = MPLSC_NULL_LABEL (3)
        # the egress builds NO ILM; label 3 tells the penultimate hop to pop
    insert rs at the HEAD of resv_state_list
    if ps.session.fast_reroute_flags has LABEL_RECORDING_DESIRED:
        record the label in the record-route object
    fields = resv message from (rs, ps)
    fields.route_data_lptr   = copy of ps.route_data   # for LSP path visualisation
    fields.downstream_nd_objid = this node
    send it to ps.previous_hop on out_iface
    statistics: Resv messages sent += 1
```

### 15.5 Transit: label allocation and the ILM

VERIFIED `[rsvp.c]`, `rsvp_process_resv_msg_for_lsp_at_transit`:

```
at a transit LSR, on a Resv carrying outgoing_label:
    next_dest = ps.previous_hop                 # Resv retraces the Path, hop by hop
    (next_hop, out_intf_index) = unicast_route_query (next_dest)
    if next_dest != next_hop:
        end the simulation with an error saying the RSVP next hop is not directly connected
    in_iface  = out_intf_index                  # the LSP's incoming interface
    out_iface = the interface this Resv arrived on
    rs.next_hop = next_dest
    if no matching resv state yet:
        ls = label space of in_iface
        rs.lsp_label = rs.flowspec.lsp_label = allocate_new_label (ls)
        operation = (outgoing_label == MPLSC_NULL_LABEL) ? POP : SWAP
        nhlfe = create NHLFE(MplsC_Lsp_Type_Dyn_Elsp, outgoing_label, out_iface, operation,
                             bandwidth = LSP constraint bandwidth, lsp objid, lsp name)
        nhlfe.next_hop_address = first entry of ps.out_intf_list
        if ps.session.fast_reroute_flags has LOCAL_PROTECTION_DESIRED:
            node_protection = flags has NODE_PROTECTION_DESIRED
            bypass = handle_local_protection_request (ps.record_route, node_protection)
            if bypass: nhlfe.bypass_tunnel_name = that name;
                       associate this NHLFE with the bypass tunnel's NHLFE
        build the ILM entry (in_iface, rs.lsp_label) -> nhlfe
    forward the Resv upstream with rs.lsp_label as the new label
```

VERIFIED `[rsvp.c]`, `rsvp_process_resv_msg_for_lsp_at_dest` (the ingress):

```
at the ingress LER, on the Resv that carries the label for the first hop:
    rs.next_hop = invalid                       # we are the head end
    if ps.session.fast_reroute_flags has LABEL_RECORDING_DESIRED:
        node_protection = flags has NODE_PROTECTION_DESIRED
        bypass = handle_local_protection_request (ps.record_route, node_protection)
    lsp_state = the LSP's state info (TE bindings and weights)
    attrs     = the LSP's path attributes
    cancel attrs.retry_evhandle if pending       # the LSP is up
    out_iface = the interface this Resv arrived on
    nhlfe = create NHLFE(MplsC_Lsp_Type_Dyn_Elsp, outgoing_label, out_iface,
                         Label_Operation_Push, bandwidth, lsp objid, lsp name)
    nhlfe.next_hop_address = first entry of ps.out_intf_list
    if bypass: set bypass name and associate the two NHLFEs
    for each TE binding of the LSP, with its weight:
        for each bound incoming interface:
            mpls_support_ftn_build (binding, nhlfe, ip_fecs, weight,
                                    num_interfaces, global_label_space)
```

Note the asymmetry that our port must reproduce: **at the ingress the "outgoing interface" of the
push NHLFE is the interface the Resv arrived on** — which is the same physical interface the Path
left by, so it is correct, but it is derived from the Resv, not from the route query.

### 15.6 Admission control

VERIFIED `[rsvp.c]`. RSVP does not hold a bandwidth counter itself; it issues a **synchronous
downcall** to the local IP process:

```
traff_cntrl_downcall(type, tcsb, tspec, sender) -> Compcode:
    ici = create "ip_rte_req_v4"
    d = new RsvpT_TC_Ici_Struct
    d.intf_index  = tcsb.resv_interface
    d.call_status = FAILURE                       # the callee overwrites this
    d.call_type   = type
    switch type:
      Add_Flowspec: d.session = tcsb.session; d.tspec = tspec
      Mod_Flowspec: d.tspec = tspec;  d.tc_handle = tcsb.rhandle
      Del_Flowspec: d.tc_handle = tcsb.rhandle
      Add_Filter / Del_Filter: d.tc_handle = tcsb.rhandle; d.sender = sender
    ici."RSVP Traffic Control Request" = d
    ici."type" = IpC_Rte_Rsvp_Ici
    install the ICI
    op_intrpt_force_remote (type, ip_process_id)   # runs IP's handler NOW, nested
    status = d.call_status                         # read back out of the shared struct
    if status == SUCCESS and type == Add_Flowspec: tcsb.rhandle = d.tc_handle
    free d; destroy the ICI; uninstall the ICI
    return status
```

Downcall types, VERIFIED `[h.rsvp]`: `RsvpC_TC_Add_Flowspec` = 1, `_Mod_Flowspec` = 2,
`_Del_Flowspec` = 3, `_Add_Filter` = 4, `_Del_Filter` = 5, `RsvpC_Invalid` = -1.

On a failed Add or Mod, VERIFIED `[rsvp.c]`: `number_reject_resv` is incremented and written to
`RSVP.Number of Rejected Requests`; a ResvErr with `RsvpC_Err_Admis_Cntrl_Fail` and
`in_place_flag = true` is sent towards the next hop; and any Resv-Confirm request on the active RSB
is cleared.

**Where the check sits matters as much as what it does.** The reservation is made only when no
resv state for the session exists yet: a repeated Resv for a session this node has already answered
is a *refresh*, and it is absorbed before anything is reserved or counted. Our port had the two in
the opposite order, so every re-signalling event — a retransmitted Resv, a reroute back over the
same interface, a peer that re-sends after its own state expired — added the bandwidth a second
time and counted a second success. With no release path (section 15.8) that counter only ever rose,
and after `max_reservable / bandwidth` such events the node answered its own established LSP with
`RsvpC_Err_Admis_Cntrl_Fail`. A transit node answering a duplicate re-sends the label it already
handed upstream rather than allocating a second one.

The per-interface limits come from the interface attributes, VERIFIED `[rsup.c]`,
`rsvp_support_iface_rsvp_info_set`:

```
for each IP interface:
    if MPLS is enabled on the interface AND the node's rsvp_te_status is on:
        force this interface's classical RSVP status to DISABLED
        # so that classical RSVP sessions cannot eat the bandwidth the LSPs need
    if RSVP is enabled on the interface:
        basis = gateway ? iface.user_metrics.bandwidth : iface.link_bandwidth
        max_res_bw, max_res_bw_percent = resolve ("Maximum Reservable BW", basis)
        if gateway:                                 # the warning exists only on this branch
            if max_res_bw > 75.0: write the "max reservable bandwidth too high" log message
        if "Maximum Bandwidth Per Flow" == "-1":
            per-flow limit = the overall limit
        else:
            per-flow limit = resolve (that string, the same bandwidth basis)
        store both as PERCENTAGES in the interface's RSVP info
```

The resolver is `ip_te_rsvp_max_reservable_bw_get (bw_str, link_bw, &bw_percent)`,
VERIFIED `[te.c]`: if the string contains a `%` it strips the sign, reads the number
as the percentage and returns `percentage * link_bw / 100`; otherwise it reads the number as an
absolute bit rate and returns it, deriving `bw_percent = bw / link_bw * 100`. **The return value is
always a bit rate, and the percentage only ever leaves through the out-parameter.**

A fourth VERIFIED fact, added 2026-12-18 with M22: **the per-flow limit is never consulted by
traffic-engineering admission control.** The absolute bit rate the resolver returns for it is
computed and discarded -- only `max_reservable_bandwidth_per_flow_percent` is stored (`:1282`) --
and the one consumer is classical-RSVP QUEUE admission in `ip/ip_output_iface.pr.c:1867`, which
compares a Tspec's bucket rate against that percentage of the *physical link* rate and answers
`IP_IFACE_INSUFF_WEIGHT`. `ip_te_resource_avail_check` (`ip/ip_te_support.ex.c:295-328`) switches on
Bandwidth and Delay and refuses every other resource type, so an LSP's reservation meets the overall
reservable budget and nothing else. Reading this table as a TE constraint is the mistake M22 records.

Three VERIFIED facts to copy: enabling MPLS on an interface silently **disables classical RSVP on
it** when RSVP-TE is in use; both limits are stored in the interface's RSVP info as *percentages*,
so the stored quantity is a fraction of the link rate whichever way the user wrote it; and the
warning test `max_res_bw > 75.0` compares the **absolute bit rate** against the bare number 75, not
the percentage against 75 %. The test is therefore true for every interface with more than 75 bit/s
of reservable bandwidth — i.e. for every realistic configuration — so the log message is emitted on
essentially every RSVP-enabled gateway interface and carries no information. Our port should
implement the intended comparison (`max_res_bw_percent > 75.0`) and record the difference, because
copying the defect would mean copying a guaranteed log line into every run.

### 15.7 Refresh and cleanup

VERIFIED `[rsvp.c]`, `rsvp_send_refresh_msg` — the whole state-maintenance machine runs in one
self interrupt. In this order:

```
A. Path states.
   for each path state (by index, with the list compacted in place):
       if state.exp_time < now:                        # expired
           if not state.local_only_flag:               # a forwarding state
               rs = first resv state matching the session
               if rs != null:
                   if rs.style == Wild_Card: rsvp_rstate_wc_update (state)
                   else:                     rsvp_rstate_ff_se_update (state)
           delete the path state
       else:
           if not state.local_only_flag:
               if state.label_request_obj != null:     # this state is signalling an LSP
                   state.exp_time = now + refresh_timer * lifetime_multiplier
               n = rsvp_msg_path_send (state, Path, refresh_timer)
               statistics: Path messages sent += n

B. Blockade states.
   delete every blockade state whose exp_time < now.

C. Resv states.
   if this node is NOT a gateway (a host):
       for each resv state:
           if state.exp_time != +infinity: skip        # created from a message, not refreshable
           find the matching path state (by sender for FF/SE, by session for WF)
           build a Resv with time_values = refresh_timer, one sender descriptor
               (flowspec copy + sender list copy)
           send it to path_state.previous_hop on path_state.in_intf
           statistics: Resv messages sent += 1
   else (a router):
       for each resv state:
           if state.exp_time < now:
               rsvp_tcstate_update (state)             # tell traffic control
               delete the resv state
       refreshed = empty list
       for each path state:
           rs = first resv state matching the session
           if rs != null and path_state.in_intf != RSVP_INTF_UNDEF:
               if no entry in `refreshed` matches (session, previous_hop)
                  AND path_state.label_request_obj == null:
                   rsvp_resv_intf_refresh (session, previous_hop,
                                           rs.resv_interface_addr, in_intf, rs.style, Resv)
                   append path_state to `refreshed`
           if rs != null and path_state.label_request_obj != null:
               rs.exp_time = now + refresh_timer * lifetime_multiplier

D. schedule the next refresh at now + refresh_timer
   write RSVP.Number of Path States, Number of Resv States, Number of Blockade States
```

Four rules to copy exactly, all VERIFIED `[rsvp.c]`:

- **A state created to signal an LSP is kept alive by the refresh itself**, not by received
  refreshes: both the path state and the matching resv state get
  `exp_time = now + refresh_timer * lifetime_multiplier` on every local refresh tick. So an
  RSVP-TE LSP never times out from the head end's own inactivity.
- **Resv refresh messages are *not* sent for LSP states** (the `label_request_obj == null` guard).
  Only the Path refresh goes out for a signalled LSP; the Resv direction is refreshed implicitly by
  the expiry-time reset above. Section 23.
- A resv state whose `exp_time` is `+infinity` was created by the local application and is the only
  kind a **host** refreshes; a router refreshes per `(session, previous hop)` pair, at most once per
  pair per tick.
- The expiry test is strictly `<`, and it is evaluated against the time at the *start* of the
  function, so a state expiring exactly at the refresh instant survives one more interval.
- **The RSVP hop object of a refreshed Path names the node that sends it**, on the interface the
  message leaves by — the same rule as the first Path (section 15.2) and as a transit node's
  forwarding of one. It is not the state's own `previous_hop`: sending that made every node's
  recorded upstream neighbour drift one hop back on the first refresh, and a head end's refresh
  left the next node with no previous hop at all, which the Resv handler reads as "this node is the
  ingress" (section 15.5). Our port looks the outgoing interface's own address up for every refresh.

What our port implements of part C: the router branch's expiry sweep and the LSP lifetime reset,
not the two Resv *refresh* sends. Both of those exist for sessions that are not LSPs — the host
branch refreshes a reservation the local application created (`exp_time == +infinity`), and the
router branch's `rsvp_resv_intf_refresh` is explicitly skipped when `label_request_obj` is set —
and nothing in this module can create such a session: the application interface of section 13.4 is
not modelled. A Path whose session carries no LSP identifier is therefore **rejected at the entry
point** and counted, rather than folded into the first LSP's state (every state here is keyed by
the session and its LSP name). This is a scope limit, recorded in `sim/docs/mpls.md`: when the
application interface arrives, part C's two sends and a session-keyed state table come with it.

State lifetimes, VERIFIED `[rsvp.c]`:

| state | expiry set to |
|---|---|
| path state, from a received Path | `now + msg.time_values * lifetime_multiplier` |
| path state, while setting up an LSP | `now + refresh_timer` (section 15.2) |
| path state, LSP, on each local refresh | `now + refresh_timer * lifetime_multiplier` |
| resv state, from a received Resv | `now + msg.time_values * lifetime_multiplier` |
| resv state, from the local application | `+infinity` |
| resv state, LSP, on each local refresh | `now + refresh_timer * lifetime_multiplier` |
| blockade state | `now + refresh_timer * blockade_multiplier` |

`waiting_time` is used for exactly one thing, VERIFIED `[rsvp.c]`: when a routing change is
detected, the local-repair Path send is deferred by `waiting_time` seconds
(`schedule_call (now + waiting_time, 0, rsvp_msg_path_local_repair, ...)`) instead of being sent
immediately, to avoid a flood of Path messages.

### 15.8 Tear and error messages

VERIFIED `[rsvp.c]`, `rsvp_process_tear_msg`: a PathTear arriving on a stream, or a
`RsvpC_Path_Release` downcall, goes to `rsvp_process_path_tear_message`; everything else that
matched `TEAR` goes to `rsvp_process_resv_tear_message`. Note that `TEAR` is one arc, so the
discrimination is repeated inside the action with the same test as the macro.

VERIFIED `[rsvp.c]`, `rsvp_process_err_con_msg`: one arc handles all three of ResvConf, ResvErr and
"the interface does not support RSVP", and the function re-tests which it was.

What a tear has to *do*, and what our port had missing entirely: a PathTear is passed on
downstream and a ResvTear upstream before the local state goes, and the state's reservation is
released — the bandwidth on the interface it was taken on, the label this node handed its upstream
hop, and that label's ILM binding. Three places need it: a PathTear or ResvTear arriving
(`rsvp_process_tear_msg`), `rsvp_pstate_tear_for_lsp` at the top of a switchover (section 15.9),
and the LSP reaching its configured end time. Without the forwarding step only the first node ever
learns of the teardown; without the release every failed or torn-down LSP permanently consumed its
bandwidth on each hop it had reached, and the stale ILM kept label-switching packets into a dead
LSP. The unwind also fails the LSP's mappings (`mpls_support_lsp_mappings_reset` with
`MPLSC_LSP_FAILURE`, section 22.4), so the head end's FTN entry stops choosing it and falls to a
backup instead of pushing packets into an LSP that no longer exists. Note that a transit node's state does not simply time out instead: the refresh pass resets the
lifetime of any path state carrying a label request, which a transit TE state always does, so only
a real tear can remove it.

VERIFIED `[rsvp.c]`: on a ResvErr whose code is `RsvpC_Err_Admis_Cntrl_Fail`, a blockade state is
created with `exp_time = now + refresh_timer * blockade_multiplier`, and the application gets a
`RsvpC_Appl_Resv_Error` upcall. Upcall types, VERIFIED `[h.rsvp]`:
`RsvpC_Appl_Path_Event` = 1, `RsvpC_Appl_Resv_Error` = 4.

### 15.9 Make-before-break, retry and reroute

VERIFIED `[rsvp.c]`, `rsvp_start_lsp_switchover`:

```
start_lsp_switchover(lsp, code):
    attrs = the LSP's path attributes
    rsvp_pstate_tear_for_lsp (lsp)                 # remove local state and PathTear downstream
    if this node is a PE: mark the LSP's VRF entries inactive
    write the "LSP setup failed" log message (node, lsp, next attempt time, attempts left)
    if attrs.retry_evhandle is valid and pending: cancel it
    if attrs.max_attempts > 0:
        if attrs.next_attempt_rte != 0  OR  code == RSVPC_LSP_RETRY_ON_TIMER_EXPIRY:
            attrs.start_time = now                 # another configured route to try, or the
                                                   # retry timer has already elapsed
        else:
            attrs.start_time = now + attrs.retry_timer
        schedule_call (attrs.start_time, RsvpC_Reroute_LSP, rsvp_send_label_request, lsp)
        if attrs.next_attempt_rte == 0:            # we wrapped to the top of the route list
            attrs.max_attempts -= 1
```

with `RSVPC_LSP_RETRY_ON_TIMER_EXPIRY` = 0 and `RSVPC_LSP_RETRY_BEFORE_TIMER_EXPIRY` = 1, and the
macro `RSVP_LSP_RETRY_AT_TOP_OF_ROUTE_LIST(attrs)` = `(attrs->next_attempt_rte == 0)`. VERIFIED
`[rsvp.c]`.

So the retry policy is: walk the configured routes in priority order, immediately; when the list
wraps, wait one `retry_timer` and decrement the remaining attempt count. An LSP with
`max_attempts` exhausted is simply never retried again.

VERIFIED `[rsvp.c]`, `[lspmgr.c]`: the **make-before-break** step is in the *new* LSP's
establishment, not in the teardown. When an LSP manager (CR-LDP) or RSVP path state was created for
a switchover, reaching the established state first re-enables the new mappings
(`mpls_support_lsp_mappings_reset (..., MPLSC_LSP_RECOVERY, ...)`) and only then tells the old
LSP's manager to release its label (`MplsC_LDP_Mgr_Start_Label_Release`). So traffic moves onto the
new LSP before the old one is torn down. VERIFIED `[lspmgr.c]` (`estab` enter executive) and
`[rsvp.c]` (`rsvp_start_lsp_switchover` tears the state only for the *failed* LSP).

### 15.10 Simulation-efficiency mode

VERIFIED `[rsvp.c]`: a state variable `rsvp_sim_efficiency`, read by `rsvp_sim_eff_sim_attr_get`,
gates whether the refresh self interrupt is scheduled at all — `rsvp_refresh_schedule` is called
from `init2` only, and its own comment says it schedules a refresh "if RSVP sim efficiency is
disabled". UNVERIFIED: the name of the simulation attribute that sets it and its default; listed in
section 26.

---

## 16. CSPF and the constraint attributes

### 16.1 The constraint record

VERIFIED `[h.path]`:

```
MplsT_Constraint_Info = { bandwidth: double,              # bit/s
                          delay: double,                  # seconds
                          max_hop_count: int,
                          include_rc_bit_stream: int,      # 32-bit resource-class mask
                          exclude_rc_bit_stream: int,      # 32-bit resource-class mask
                          include_all: Boolean }           # all-of vs any-of for the include mask
```

VERIFIED `[h.path]`, the LSP's own attribute block:

```
MplsT_Path_Attrs = { lsp_name, source_address, dest_address, lsp_type,
                     start_time, estab_start_time, end_time,
                     constraint_info_ptr, retry_timer, max_attempts,
                     lsp_active, fail_time, tunnel_type,
                     lsp_metric_type, lsp_metric_value, igp_shortcuts,
                     next_attempt_rte, retry_evhandle }
```

with `MPLSC_METRIC_RELATIVE` = 0, `MPLSC_METRIC_ABSOLUTE` = 1, `MPLSC_LSP_DISABLED` = 0,
`MPLSC_LSP_ENABLED` = 1. VERIFIED `[h.path]`.

VERIFIED `[h.path]`, a configured route:

```
MplsT_Route_Info = { route_name, route_type: MplsT_Route_Type, priority, path_details_lptr }
MplsT_Route_Type : MplsC_Route_Dynamic = 0, MplsC_Route_Explicit = 1
MplsT_Static_Hop_Info = { node_name, link_name, hop_ip_address, intf_out, label_out,
                          intf_in, label_in, label_op, hop_type, exp_to_phb[64] }
MplsT_Rc_Info         = { rc_name, rc_bit_num }
```

So one LSP can carry **several routes**, each with a priority, and `next_attempt_rte` indexes them
(section 15.9). The hop record is shared between static LSP configuration (where `label_in`,
`label_out` and `label_op` matter) and dynamic explicit routes (where only `node_name`,
`hop_ip_address` and `hop_type` matter). VERIFIED `[h.path] [mgr.c] [rsvp.c]`.

### 16.2 Resource classes

VERIFIED `[prm]` (`mpls_mgr`): a node carries a `Resource Class Configuration` table mapping names
to bit numbers, with 32 predefined names `Resource_Class_0` .. `Resource_Class_31`, and the
per-interface attribute `Supported Resource Classes` (default `Unspecified`, alternative symbol
`None`) names which of them an interface offers. The CLI mappings are
`traffic-eng attribute-flags` / `admin-group` on the interface and `admin-groups` / `group-name` on
the resource-class table.

VERIFIED `[h.mpls]`: `mpls_support_rc_bit_num_get (ingress_node_id, rc_string)` resolves a name to a
bit and `mpls_support_resource_class_bit_string_get (rc_string, node_id)` builds the 32-bit mask
from a comma-separated list, so the include/exclude masks in the constraint record are plain
32-bit words.

VERIFIED `include/cspf_defs.h`:
`cspf_rc_constraint_conformance_check (intf_rc, lsp_include_rc, lsp_exclude_rc)` is the single
predicate used at every hop (section 15.2), and it takes exactly those **three** masks: an
interface conforms when it carries none of the excluded classes and at least one of the included
ones, an empty include mask including everything. Neither call site passes anything else. The
configured `ConstraintInfo::include_all` flag is therefore *read by nothing* — it belongs in the
"configured but unread" list of section 26, and our port no longer switches the include test
between all-of and any-of on it, which rejected an LSP on hops the reference accepts.

### 16.3 Where the CSPF graph comes from

VERIFIED `[ldpmgr.c] [rsvp.c]`: the CSPF graph is **not** built by MPLS. It is the OSPF process's
`CSPF Graph` registry attribute (`cspf_djk_graphs_build (ospf_router)` populates it), or the IS-IS
system pointer when IS-IS TE is present. A node with neither OSPF nor IS-IS cannot compute a
constrained route: the LDP manager treats a missing OSPF process as a fatal error, while RSVP logs
"route not found". Section 23.

VERIFIED `[h.mpls]`: `mpls_support_lsp_routing_mode_get ()` exists to report the routing mode
(CSPF versus plain IGP) but is not read anywhere in the files inspected. UNVERIFIED which
simulation attribute backs it; listed in section 26.

### 16.4 The TE link cost

VERIFIED `[prm]` (`mpls_mgr`), the per-interface attribute `TE Link Cost`: a 24-bit optional link
cost, default **`Unspecified`**, which the model documents as "use the normal IGP link cost"
(IS-IS default administrative cost 10; OSPF default derived from the link bandwidth). Higher is
less desirable. CLI `traffic-eng administrative-weight` / `cost`.

VERIFIED `[prm]` (`mpls_mgr`), the per-interface `Flooding Thresholds` compound, default
`Default`, whose two rows are

| row | default |
|---|---|
| `Up` | `5, 30, 45, 60, 75, 80, 85, 90, 95, 97, 98, 99, 100` |
| `Down` | `100, 99, 98, 97, 96, 95, 90, 85, 80, 75, 60, 45, 30, 15` |

documented as reserved-bandwidth percentages at which MPLS-TE link management re-advertises the
link, with up to sixteen values of which the first is mandatory. UNVERIFIED: no code in the files
read consumes these; listed in section 26.

---

## 17. Timers

Every timer the three protocols own. "Clamp" is the correction OPNET applies to a dangerous
configured value.

| timer | owner | default | clamp | what expiry does |
|---|---|---|---|---|
| LDP link hello interval | `mpls_discovery_mgr` | 20.0 s | `<= 0` becomes 20.0 | send the next hello; stop if `now + interval >= LDP Discovery End Time` |
| LDP link hello hold time | `mpls_ldp_mgr` per adjacency | 1000000.0 s | `<= 0` becomes 1000000.0 | `mpls_ldp_mgr_timer_expires`: tear the adjacency down. Restarted on every hello with `min(local, remote)` |
| LDP targeted hello interval / hold time | `mpls_discovery_mgr` | 0.0 / 0.0 | none | (both defaults are 0 and are documented as not affecting DES performance) |
| LDP keepalive interval | `mpls_session_mgr` | **-1.0** (the symbol `No Keepalive Messages`), i.e. keepalives off | `== 0.0` becomes -1.0; never fires at the default | send a KeepAlive and reschedule; a negative interval sends nothing at all |
| LDP keepalive hold time | `mpls_ldp_mgr` per adjacency | **-1.0** (the symbol `None`), i.e. no session timeout | `== 0.0` becomes -1.0; never fires at the default | `mpls_ldp_mgr_timer_expires`: tear the session down. Restarted on every KeepAlive, but only when the hold time is `> 0` |
| LDP backoff initial / maximum delay | configuration only | 15 s / 120 s | none | UNVERIFIED: no code read uses them |
| LDP session protection duration | configuration only | `24 Hrs` | none | UNVERIFIED: no code read uses it |
| LSP retry timer (CR-LDP) | `mpls_ldp_mgr` | simulation attribute `CSPF Retry Timer`, default 45.0 s | none | retry the LSP with the next configured route |
| LSP retry timer (RSVP-TE) | `rsvp`, per LSP | `MplsT_Path_Attrs.retry_timer`; the node attribute `Retry Timer` defaults to 120 s | none | `rsvp_start_lsp_switchover` with `RSVPC_LSP_RETRY_ON_TIMER_EXPIRY` |
| RSVP refresh interval | `rsvp` | `Refresh Interval` = 30 s, then scaled once by `0.5 + uniform(0,1)` | none | the whole refresh/cleanup pass of section 15.7, then reschedule |
| RSVP state lifetime | derived | `Lifetime Multiplier` = 3 | none | a path or resv state is deleted when `exp_time < now` at a refresh tick |
| RSVP blockade lifetime | derived | `Blockade Multiplier` = 1.0 | none | the blockade state is deleted |
| RSVP waiting time | `rsvp` | `Waiting Time` = 1.0 s | none | run `rsvp_msg_path_local_repair` after a routing change |
| RSVP graceful-restart refresh interval / restart time | configuration only | 5000 ms / 120 s | none | UNVERIFIED: no code read uses them |
| RSVP authentication life time | configuration only | 1800 s | none | UNVERIFIED: no code read uses it |
| Reoptimization time | configuration only | 3600 s | none | UNVERIFIED |
| Reoptimization cleanup / installation delay | configuration only | 20 s / 20 s | none | UNVERIFIED |
| LDP discovery start / end time | simulation attributes | -1.0 (meaning "do not start") / 250.0 s | none | gate when hellos may be sent |
| LSP start time | simulation attribute | 150.0 s | none | the default `start_time` of a dynamic LSP |

All defaults in this table are VERIFIED: the clamps and the simulation-attribute defaults from
`[ldpmgr.c] [disc.c] [sup.c]`, the attribute defaults from `[prm]`.

---

## 18. Attributes and defaults

### 18.1 `MPLS_Config` node attributes

VERIFIED `[nd]`. Five promoted attributes:

| attribute | promoted as | default |
|---|---|---|
| `EXP <--> Drop Precedence` | `mpls_config.EXP <--> Drop Precedence` | `Standard Mappings` |
| `EXP <--> PHB` | `mpls_config.EXP <--> PHB` | `Standard Mappings` |
| `FEC Specifications` | `mpls_config.FEC Specifications` | `None` |
| `LSP Specification File` | `mpls_config.LSP Specification File` | `Not Used` |
| `Traffic Trunk Profiles` | `mpls_config.Traffic Trunk Definitions` | `None` |

(Note the deliberate rename: the attribute is called `Traffic Trunk Profiles` locally and promoted
under the name `Traffic Trunk Definitions`.) The node also carries the standard OPNET node
attributes `altitude`, `condition`, `financial cost` (`0.00`), `phase`, `priority`, `role`,
`user id`, `TIM source` (`none`), and `machine type` = `Utilities`.

### 18.2 Simulation attributes

VERIFIED `[sup.c]` (each is read once, lazily, through `op_ima_sim_attr_exists` then
`op_ima_sim_attr_get`, and cached in a static):

| attribute | type | default | meaning |
|---|---|---|---|
| `LDP Discovery Start Time` | double | **-1.0** | negative means "do not start LDP discovery at all" |
| `LDP Discovery End Time` | double | **250.0** | hellos stop before this time |
| `LSP Start Time` | double | **150.0** | default establishment time of a dynamic LSP |
| `CSPF Retry Timer` | double | **45.0** | CR-LDP LSP retry period |
| `LSP Signaling Protocol` | integer | **0** = CR-LDP | 1 = RSVP |
| `MPLS Configuration Log Message Limit` | integer | **64** | `[notif.c]` |
| `MPLS LDP Log Message Limit` | integer | **128** | `[notif.c]` |

VERIFIED `[sup.c]`, and a trap: `LSP Start Time` has a **second** reader,
`mpls_support_lsp_signaling_start_time_get`, which reads the same attribute with the *integer*
accessor into a static declared `Boolean` and returns it as an `int`. Nothing in the files read calls
it, but our port must not reproduce the type confusion: the one authoritative reader is
`mpls_support_lsp_start_time_get`, which reads it as a double with default 150.0.

### 18.3 Node attribute `MPLS Parameters`

VERIFIED `[prm]` (`mpls_mgr`) for the names, symbol lists and defaults; VERIFIED `[mgr.c]
[ldpmgr.c] [rsup.c]` for which of them any code actually reads (marked "read" below).

| attribute | default | symbols | read |
|---|---|---|---|
| `Status` | `Disabled` | Enabled, Disabled | yes (`[ldpmgr.c]`) |
| `Label Space Allocation` | `Global (GLA)` | `Global (GLA)`, `Interface Specific` | yes (via the IP module's global-label-space flag) |
| `EXP <--> PHB` | `Standard Mappings` | (named maps from `MPLS_Config`) | yes |
| `EXP <--> Drop Precedence` | `Standard Mappings` | | yes |
| `Fast Reroute Status` | `Use LSP Configuration` | Enabled, Disabled, `Use LSP Configuration` | yes (`[rsvp.c]`) |
| `Traffic Mapping Configuration` | (compound) | | yes (`[mgr.c]`) |
| `Interface Information` | (compound, per interface) | | yes |
| `Resource Class Configuration` | 32 rows `Resource_Class_0..31` | | yes |
| `Announce IGP Shortcuts` | — | | yes (`[mgr.c]`) |
| `Traffic Engineering Configuration` | (compound) | | yes (`[rsvp.c]`) |
| `DiffServ TE Parameters` | `Default` / `Not Configured` | | no |
| `Revert Timer` | `Use LSP Configuration` | `Indefinite`, seconds | no (documented as Juniper-only) |
| `Traffic Engineering` | `bgp` | bgp, bgp-igp, bgp-igp-both-ribs, mpls-forwarding | no (Juniper-only) |
| `Reoptimization Parameters` | `Default` | | no |
| `Reoptimization Parameters.Reoptimization Time` | 3600 s | | no |
| `Reoptimization Parameters.Delay.Cleanup Delay` | 20 s | | no |
| `Reoptimization Parameters.Delay.Installation Delay` | 20 s | | no |
| `Retry Timer` | 120 s (range 30..600) | | yes (`[rsvp.c]`, per LSP) |
| `Layer 2 Switching` | `None` | | no |

Per-interface rows of `MPLS Parameters.Interface Information`, VERIFIED `[prm]`:

| attribute | default | symbols |
|---|---|---|
| `Name` | (read-only) | |
| `Status` | **`Disabled`** | Enabled (= 1), Disabled (= 0) (CLI `disable`) |
| `TE Link Cost` | `Unspecified` | (CLI `traffic-eng administrative-weight` / `cost`) |
| `Supported Resource Classes` | `Unspecified` | `None` (CLI `traffic-eng attribute-flags` / `admin-group`) |
| `Bypass Tunnel Configuration` | `Not Used` | compound with up to 5 rows of `LSP Name` (CLI `traffic-eng backup-path tunnel`) |
| `SRLG Membership` | `Not Configured` | `All Groups` (CLI `mpls traffic-eng srlg`) |
| `Passive Interface` | `Not Configured` | compound: `Status` (default `Disabled`), `Neighbor IP Address` (`Not Configured`), `IGP` (`OSPF`, alternative `IS-IS`), `Sys ID` (`Not Configured`) |
| `Flooding Thresholds` | `Default` | see section 16.4 |
| `Subinterface Information` | `None` | the same per-interface attributes repeated for subinterfaces |

VERIFIED `[prm]`: the interface `Status` symbol list is also exposed through the CLI keywords
`mpls ip` and `mpls traffic-eng tunnels`.

### 18.4 Node attribute `LDP Parameters`

VERIFIED `[prm]` (`mpls_ldp_mgr`). Compound, one row; `Default` is the row's preset name.

| attribute | default | symbols / notes | read |
|---|---|---|---|
| `Status` | `Disabled` | Enabled, Disabled (CLI `label`, `protocol`); documented as not affecting CR-LDP | yes |
| `Router ID` | `Not Specified` | CLI `router-id` | no |
| `Discovery Configuration` | `Default` (alt. `No Discovery`) | | yes |
| `.Link Hellos` | `Enabled` | Enabled, Disabled (CLI `hello`, `strict-targeted-hellos`) | yes |
| `.Link Hello Message Interval` | **20.0** s | CLI `interval` | yes |
| `.Link Hello Hold Time` | **1000000.0** s | CLI `holdtime` | yes |
| `.Targeted Hellos` | `Disabled` | Enabled, Disabled (CLI `strict-targeted-hellos`, `targeted-hellos`) | yes (as a compound; see below) |
| `.Targeted Hello Message Interval` | 0.0 | documented as not affecting DES | no |
| `.Targeted Hello Hold Time` | 0.0 | | no |
| `.Targeted Hello Receive Filters` | `None` | CLI `accept`, `from` | no |
| `.Backoff Delay` | `Default` | `Initial Delay` 15 s, `Maximum Delay` 120 s (CLI `discovery`) | no |
| `Session Configuration` | `Default` (alt. `No Keepalive Messages`) | | yes |
| `.Keepalive Interval` | symbol `No Keepalive Messages`, whose stored value is **-1.0** | CLI `keepalive-interval` | yes |
| `.Hold Time/Timeout` | symbol `None`, whose stored value is **-1.0** | CLI `holdtime`, `keepalive-timeout` | yes |
| `.Protection` | `Disabled` | `Status` Disabled, `Duration` `24 Hrs` (alt. `Infinite`), `For LDP Peers` `All LDP Peers` | no |
| `Recovery Configuration` | `Default` | | yes |
| `.Link Failure Detection` | `Through Loss of Signal` | alt. `Through Keepalives` | yes |
| `.Node Failure Detection` | `Immediate` | alt. `Through Keepalives` | yes |
| `Label Configuration` | `Default` | | no |
| `.Default Route Label` | `Null` | alt. `Non-Null` | no |
| `.Explicit Null` | `None` | rows `For Route` (`None` / `All Directly Connected Routes`), `To Peer` (`None` / `All LDP Peers`) | no |
| `.Accept Label` | `All` | rows `For Prefix ACL` (`All`), `From Peer` (`All`) | no |
| `.Advertise Label` | `All` | rows `Status` `Enabled`, `For Route` (`None` / `All Known Prefixes`), `To Peer` | no |
| `Advertisement Policies` | `None` | | no |
| `Interface Information` | `None` | per-interface `Status`, read by `mpls_ldp_mgr_get_iface_status` | yes |

The model's own description string says it is based on RFC 3036 and
`draft-ietf-mpls-cr-ldp-05.txt`. VERIFIED `[prm]`.

**How a symbolic default is stored, and why the two keepalive defaults are -1.0 and not 0.0.**
VERIFIED `[prm]`: an attribute's default record holds a numeric slot *and* an optional symbol name.
When the symbol name is present the symbol's own mapped value is the effective default and the
numeric slot is unused — `Lifetime Multiplier` pins this beyond doubt, because its numeric slot holds
`0.0` while its symbolic default `3` maps to `3.0`, and 3 is the documented default. The two LDP
session timers are the same shape: the numeric slot is `0.0`, the symbolic default is
`No Keepalive Messages` / `None`, and the symbol map gives both of those the value **-1.0**. The
consequence for our port: with the shipped configuration both values arrive at the code as -1.0,
keepalives are off from the start, and the `== 0.0 -> -1.0` clamps of section 8.1 are dead defences
that only fire when a user types a literal 0.

**A discrepancy our port must decide on.** VERIFIED `[prm]`: in 14.5 the `Targeted Hellos`
attribute inside `Discovery Configuration` is an **Enabled/Disabled toggle** with no sub-rows.
VERIFIED `[ldpmgr.c]`: the discovery initialisation reads it as a *compound* objid and iterates its
generic children, reading `Target LSR Name` and `Hello Mode` from each. UNVERIFIED consequence: in
the shipped 14.5 model that iteration finds zero rows, so **no targeted-hello discovery child is
ever created**, and `Target LSR Name` / `Hello Mode` have no attribute definition to read a default
from. Listed in section 26; an acceptance test (test 24) pins whichever behaviour the live
simulator shows.

### 18.5 Module attribute `RSVP Protocol Parameters`

VERIFIED `[prm]` (`rsvp`). Compound, one row.

| attribute | default | symbols | read by `[rsvp.c]` |
|---|---|---|---|
| `Waiting Time` | **1.0** s | 0.5, 1.0, 2.0, 5.0 | yes |
| `Refresh Interval` | **30** s | 10, 20, 30, 40, 50 (CLI `refresh-time`) | yes |
| `Lifetime Multiplier` | **3** | 1, 2, 3, 4 (CLI `keep-multiplier`) | yes |
| `Blockade Multiplier` | **1.0** | 0.1, 0.2, 0.5, 1.0, 2.0, 3.0 | yes |
| `Preemption` | `Normal` | `Aggressive`, `Disabled`, `Normal` (CLI `preemption`) | **no** |
| `Authentication` | `Disabled` | `Status` `Disabled`/`Enabled`, `Key-Source Key-Chain` `None`, `Life Time` 1800 s, `Window Size` 1 | **no** |
| `Neighbor Configuration` | `Not Configured` | per-neighbour `Neighbor Address` and the same Authentication block | **no** |
| `Graceful Restart` | `Disabled` | `Status` `Disabled`, `Restart Time` 120 s, `Interface Based` `Disabled`, `Refresh Interval` 5000 ms, `Refresh Misses` 3 | **no** |
| `Prefix Filtering` | `Not Configured` | `Access List Name`, `Default Deny Action` `Do Not Drop` (alt. `Drop`) | **no** |
| `Interface Information` | (per interface) | see below | yes |

Per-interface rows, VERIFIED `[prm] [rsup.c]`:

| attribute | default | symbols | read |
|---|---|---|---|
| `Name` | (read-only) | | |
| `RSVP Status` | **`Disabled`** | Enabled, Disabled (CLI `disable`) | yes |
| `Maximum Reservable BW` | **`100%`** | `75%`, `100%`; a bit/s value may be given instead (the attribute is a *string*, parsed at run time) | yes |
| `Maximum Bandwidth Per Flow` | **`-1`**, shown as `Maximum Reservable Bandwidth` | a percentage of `Maximum Reservable BW`, or bit/s | yes |

Note the default: `Maximum Reservable BW` ships as **`100%`**, not the `75%` the attribute's own
description recommends. VERIFIED `[prm]` — the default record stores the string `100%` and the
symbol list offers `75%` and `100%`.

VERIFIED `[prm]`, and worth one line because it changes a result: the `Lifetime Multiplier` symbol
**`4` is stored with the value 3.0**, not 4.0 (the symbols are `1`->1.0, `2`->2.0, `3`->3.0,
`4`->3.0). A user who selects 4 gets a lifetime multiplier of 3. Our port should expose the same four
choices with the same mapping if a reference run has to match, and say so in its own attribute
documentation.

So **RSVP is off on every interface by default**, and the five compounds `Preemption`,
`Authentication`, `Neighbor Configuration`, `Graceful Restart` and `Prefix Filtering` are
configuration-only in 14.5: no code in `rsvp.pr.c` or any RSVP support file reads them. Section 23.

### 18.6 LSP path-object attributes

VERIFIED `[mgr.c] [rsvp.c] [prm]` for the names (the ones the code reads by name are listed; the
defaults of a path object's own attributes are not stored in any `.pr.m` and are therefore
UNVERIFIED, see section 26):

`LSP Type`, `LSP Tag`, `LSP Metric`, `Start Time`, `End Time`, `Path Details` (rows of
`Node Name`, `Interface In`, `Interface Out`, `Label In`, `Label Out`, `Label Operation`,
`Hop Type`, `EXP <--> PHB`), `Configured Paths`, `Explicit Routes` (rows of
`Node Name/IP Address`, `Hop Type`, `Priority`, `Used Link Name`), `Setup Parameters`
(`Retry Timer`, `Number of Attempts`), `Recovery Parameters`, `Traffic Information`
(`Traffic Intensity`, `Traffic Trunk`), `TE Parameters` (`Bandwidth`, `Min Bandwidth`,
`Max Delay`, `Hop Limit`, `Priority`, `Resource Class Strings` with
`Resource Class String A` / `Resource Class String B`), `Primary LSPs`, `Backup LSPs`, `Weight`,
`Fast Reroute Status`, `Bypass Tunnel Configuration`, `Traffic Mapping Configuration`,
`Address - Source`, `Address - Destination`, `FEC/Destination Prefix`, `A -> B`, `Bit Number`,
`Value`, `Type`, `LSP`, `LSP Name`.

VERIFIED `[rsvp.c]` for the fast-reroute subtree, which this document relies on in section 22.2:
`Recovery Parameters` is a compound whose row 0 holds `Fast Reroute Configuration`, itself a
compound whose row 0 holds `Protection Scheme` (an integer taking
`RsvpC_Frr_Protection_Scheme_None` = 0, `_Onetoone` = 1, `_Manytoone` = 2) and
`Many-to-one Backup Scheme` (an integer taking `RsvpC_Manytoone_Scheme_NA` = -1, `_None` = 0,
`_Link` = 1, `_Node` = 2). Both are read with the int32 accessor. Their defaults are UNVERIFIED
for the reason in section 26 item 5.

---

## 19. Statistics

### 19.1 MPLS object statistics

VERIFIED by enumerating every `op_stat_obj_reg` call in `mpls/` and `rsvp/` — these are *object*
statistics attached to the LSP path object or to the link, not module statistics. Which file
registers which matters, because an implementation that builds `mpls` before `rsvp` can only reach
part of the set:

- `[lib.c]` registers the five `LSP.Traffic *` / `LSP.Delay (seconds)` handles and `LSP.Utilization`;
- `[mgr.c]` registers all seven `Flows.*` handles;
- `[lspmgr.c]` registers `LSP.LSP Recovery Time (seconds)` (and re-registers `LSP.Traffic In (bits/sec)`);
- `[ldpmgr.c]` registers `LSP.Traffic Reroute Time (seconds)`;
- `[rsvp.c]` registers `LSP.Setup Time (seconds)` and its own copies of
  `LSP.LSP Recovery Time (seconds)` and `LSP.Traffic Reroute Time (seconds)`.

**`LSP.Setup Time (seconds)` is registered only by the RSVP process**; no file under `mpls/`
mentions it, so a CR-LDP-only run never produces it. The 16 names below are therefore the union over
the MPLS *and* RSVP processes, not a set any single process owns.

| name | units | registered on | written when |
|---|---|---|---|
| `LSP.Traffic In (bits/sec)` | bit/s | the LSP object, at the ingress | on every push, with the packet size; and 0 at the end of simulation to close the rate |
| `LSP.Traffic In (packets/sec)` | packet/s | " | " |
| `LSP.Traffic Out (bits/sec)` | bit/s | the LSP object, at the egress | on every pop |
| `LSP.Traffic Out (packets/sec)` | packet/s | " | " |
| `LSP.Delay (seconds)` | s | the LSP object, at the egress | on every pop, as `now - packet."MPLS Info".tx_time` |
| `LSP.Utilization` | fraction | the LSP object | see the note below the table |
| `LSP.Setup Time (seconds)` | s | the LSP object | when the LSP reaches the established state, as `now - attrs.estab_start_time` |
| `LSP.LSP Recovery Time (seconds)` | s | the LSP object | when a failed LSP is re-established |
| `LSP.Traffic Reroute Time (seconds)` | s | the LSP object | when traffic moves to another LSP |
| `Flows.Flow Traffic In (bits/sec)` | bit/s | per flow on an LSP | ingress |
| `Flows.Flow Traffic In (packets/sec)` | packet/s | " | ingress |
| `Flows.Flow Traffic Out (bits/sec)` | bit/s | " | egress |
| `Flows.Flow Traffic Out (packets/sec)` | packet/s | " | egress |
| `Flows.Flow Delay (seconds)` | s | " | egress |
| `Flows.Flow Utilization` | fraction | " | |
| `Flows.Throughput (bits/sec)` | bit/s | per flow on an outgoing link | |

VERIFIED `[lib.c]`: the six handles in the first six rows — the four `LSP.Traffic *` rates,
`LSP.Delay (seconds)` and `LSP.Utilization` — are registered **together**, under the single guard
that the NHLFE's `lsp_objid` is a valid object id, i.e. that the NHLFE belongs to an LSP that has a
path object behind it. There is no static/dynamic test and no separate condition for
`LSP.Utilization`; an NHLFE with no path object (a bypass NHLFE built on the fly, for instance)
carries none of the six. `LSP.Setup Time (seconds)` has the same guard in `[rsvp.c]`. The writers of
`LSP.Utilization`, `Flows.Flow Utilization` and `Flows.Throughput (bits/sec)` were not read, so
their sampling rules fall under item 14 of section 26.

VERIFIED `[lib.c]`: the flow statistics are kept in two per-NHLFE string hash tables
(`nhlfe_in_flows_hash_table_ptr`, `nhlfe_out_flows_hash_table_ptr`, each created with 20 buckets /
100 items) keyed by the flow name, and annotated with `op_stat_annotate`.

VERIFIED `[h.mpls]`: the per-VPN statistics are dimensioned statistics named
`VPN Load (bits/sec)`, `VPN Throughput (bits/sec)` plus delay and packet-rate variants held in
`MplsT_Vpn_Stat_Info`. Out of scope for this document.

### 19.2 How the MPLS rate statistics are written

VERIFIED `[mgr.c]`, `mpls_mgr_packet_in_stats_write` / `mpls_mgr_packet_out_stats_write`: each
NHLFE keeps `last_in_stat_update_time` and `last_out_stat_update_time`, and the writer emits a 0
sample before the new value when the rate bucket has gone stale, so the plotted rate falls to zero
between bursts instead of holding the last value. At the end of the simulation
`mpls_mgr_end_of_sim_in_stats_write` / `..._out_stats_write` close every used NHLFE's rate
statistics. VERIFIED `[mgr.c]`.

### 19.3 RSVP module statistics

VERIFIED `[rsvp.c]`, `rsvp_sv_init` — 13 local and 2 global, all registered with `op_stat_reg` and
`OPC_STAT_INDEX_NONE`:

| name | scope | units | written when |
|---|---|---|---|
| `RSVP.Path Messages Sent (packets/sec)` | local | packet/s | each time Path messages are sent, with the count |
| `RSVP.Path Messages Received (packets/sec)` | local | packet/s | on each Path arrival |
| `RSVP.Resv Messages Sent (packets/sec)` | local | packet/s | |
| `RSVP.Resv Messages Received (packets/sec)` | local | packet/s | |
| `RSVP.Resv Conf Messages Sent (packets/sec)` | local | packet/s | |
| `RSVP.Resv Conf Messages Received (packets/sec)` | local | packet/s | |
| `RSVP.Total RSVP Traffic Sent (packets/sec)` | local | packet/s | every send |
| `RSVP.Total RSVP Traffic Received (packets/sec)` | local | packet/s | every receive |
| `RSVP.Number of Successful Requests` | local | count | on each successful reservation, as the running total |
| `RSVP.Number of Rejected Requests` | local | count | on each admission-control failure, as the running total |
| `RSVP.Number of Path States` | local | count | initialised to 0, rewritten at the end of every refresh pass |
| `RSVP.Number of Resv States` | local | count | " |
| `RSVP.Number of Blockade States` | local | count | rewritten at the end of every refresh pass (not initialised to 0) |
| `RSVP.RSVP Control Traffic Sent (packets/sec)` | **global** | packet/s | every send |
| `RSVP.RSVP Control Traffic Received (packets/sec)` | **global** | packet/s | every receive |

VERIFIED `[rsvp.c]`: only the path-state and resv-state counters are written to 0 at
initialisation; the blockade counter is not, so its first sample appears at the first refresh.

---

## 20. Log messages

### 20.1 Handles and limits

VERIFIED `[notif.c]`: MPLS creates two log handles, both under the class `"MPLS"`:

| category | subclass | limit | simulation attribute that overrides the limit |
|---|---|---|---|
| `OpC_Log_Category_Configuration` | `Configuration` | 64 | `MPLS Configuration Log Message Limit` |
| `OpC_Log_Category_Protocol` | `LSP Signaling` | 128 | `MPLS LDP Log Message Limit` |

and one more on demand, `OpC_Log_Category_Results` / `"MPLS"` / `"LSP Setup"`, for the
single-hop-LSP interference message.

VERIFIED `[rlog.c]`: RSVP creates six handles, class `"RSVP"`:

| category | subclass | limit |
|---|---|---|
| Configuration | `Model_Configuration_Error` | 25 |
| Configuration | `Model_Protocol_Error` | 25 |
| Configuration | `Model_Configuration_Warning` | 25 |
| Results | `Unexpected_Results` | 25 |
| Results | `Results` | 50 |
| Results | `Protocol_Warning` | 50 |

and installs ODB print procedures for the `rsvp` format's `header` and `fields`.

### 20.2 The MPLS notification messages

VERIFIED `[h.mpls] [notif.c]` — every message writer, with the condition that raises it. The
message bodies are structured as a short headline, an `ERROR(S):` or `WARNING:` block of numbered
causes and an `ACTION(S):` block of numbered remedies; our implementation should keep the same
three-part shape and the same cause/remedy counts, which are recorded here per message.

| writer | raised when | shape |
|---|---|---|
| `mpls_invalid_binding_object_log_write (name, type)` | a FEC, trunk or LSP named in a binding does not exist | configuration; the headline says the named object of that type could not be located; 1 cause, 2 actions (one of which notes that a dummy trunk with default configuration will be installed and will carry all the traffic) |
| `mpls_no_route_found (node, dest, lsp)` | CSPF found no route from `node` to `dest` for `lsp` | signalling; 4 causes (destination unreachable through failures; the outgoing link has no resources left, which only CSPF can see; CSPF selected but neither OSPF nor IS-IS enabled on this router; loopback interfaces along the path not running OSPF or IS-IS) |
| `mpls_lsp_setup_failed (node, lsp, next_attempt_t, attempts_left)` | an LSP setup attempt failed | signalling; states the next attempt time and how many retries remain |
| `mpls_discovery_not_configured ()` | LDP is needed but discovery is not configured | configuration |
| `mpls_remote_next_hop_not_supported_log_write (addr)` | an explicit route names a next hop that is not directly attached | configuration; the body states that this LDP implementation does not support adjacencies to next hops that are not directly connected, and names the address |
| `mpls_per_iface_label_space_not_supported_log_write ()` | topology LDP on a node with an interface-specific label space (section 11.4) | configuration; action: configure global label space allocation |
| `mpls_invalid_label_space_log_write ()` | the label space handle could not be resolved | configuration |
| `mpls_bypass_tunnel_not_eligible (tunnel, lsp, code)` | the bypass tunnel cannot protect the LSP; `code` is an `MplsT_Bypass_Tunnel_Err_Code` | configuration |
| `mpls_bypass_tunnel_hop_not_eligible (tunnel, lsp, code)` | a specific hop of the bypass is not eligible (the merge node is not the next or next-next hop of the primary) | configuration |
| `mpls_bypass_tunnel_bw_not_sufficient (tunnel, lsp)` | the bypass offers less bandwidth than the protected LSP needs | configuration; action: configure a bypass with equal or more bandwidth |
| `mpls_bypass_tunnel_does_not_exist (tunnel, node)` | the named bypass tunnel is not in the network | configuration |
| `mpls_bypass_tunnel_egress_does_not_use_gla (tunnel, lsp)` | the bypass tunnel's egress (merge) node does not use global label space, which is required | configuration; action: configure global label space on that node |
| `mpls_notify_fast_reroute_with_ldp ()` | fast reroute is configured on some node while the dynamic-LSP signalling protocol is CR-LDP | warning; the body says fast reroute will protect no LSP in this run; action: either remove the fast-reroute configuration or switch the signalling protocol to RSVP-TE |
| `mpls_notify_lsp_path_configured_not_found (lsp)` | the LSP names a configured path that does not exist | configuration; 2 causes (path details not configured; the path names the LSP refers to match no configured path) |
| `mpls_single_hop_lsp_interference_log_write (lsp)` | a single-hop LSP interferes with another LSP's label assignment | results / `LSP Setup` |
| `mpls_pkt_drop_at_ttl_zero (...)` | a labelled packet's TTL reached zero (section 3.4) | the packet is discarded through IP's discard path with the reason `"Routing Loop"` (`[mgr.c]`) |

VERIFIED `[mgr.c]`, the two discard reasons MPLS passes to IP's discard helper:
`"Dropped by MPLS (no NHLFE for FEC)"` and `"Null0 next hop"`, plus `"Routing Loop"` for TTL
expiry.

### 20.3 The RSVP messages

VERIFIED `[rlog.c] [rsvp.c]` — the ones reachable from the code read:

| writer | raised when |
|---|---|
| `rsvp_log_route_not_found (addr, extra)` | the route query for an explicit-route hop failed. `extra` is one of three values: null (no route at all), a reason naming a resource-class mismatch on the outgoing interface, or a reason saying the outgoing interface is not usable |
| `rsvp_notif_log_higher_max_res_bw_log_write (objid)` | an interface's `Maximum Reservable BW` resolves above 75 |
| `rsvp_error (msg1, msg2, msg3)` | a memory allocation failed; ends the simulation |
| `rsvp_process_error (msg1, msg2, msg3)` | an internal protocol error |

VERIFIED `[rsvp.c]`: the one `op_sim_end` in the RSVP data path is
the one saying the RSVP next hop is not directly connected (section 15.5), which fires when the Resv's previous hop
is not the route query's next hop.

### 20.4 ODB trace labels

Our implementation should expose the same trace labels so that a user's trace configuration carries
over. VERIFIED from the `op_prg_odb_ltrace_active` calls:

| label | module |
|---|---|
| `mpls_data`, `mpls_ip`, `ldp_topo_data` | `[mgr.c]` |
| `mpls_lsp`, `mpls_hello`, `ldp_topo_adj` | `[ldpmgr.c] [lspmgr.c]` |
| `ldp_topo`, `ldp_topo_redist`, `ldp_topo_lmap`, `ldp_topo_lreq`, `ldp_topo_lib`, `ldp_topo_status` | `[ldptopo.c]` |
| `rsvp`, `rsvp_msg`, `rsvp_resv`, `rsvp_path`, `rsvp_request`, `rsvp_sender`, `lsp_rsvp`, and the LSP's own name as a label | `[rsvp.c]` |

---

## 21. The IP forwarding path and the QoS/EXP mapping

### 21.1 Where MPLS sits

VERIFIED `[mgr.c]`:

- IP (`ip_dispatch`) classifies the datagram, puts the FEC name into the `mpls_fec_name` field of
  the `ip_rte_ind_v4` ICI, and **invokes** `mpls_mgr` with an `MplsT_Invoke_Info` of type
  `MplsC_Invoke_Packet_Arrival`.
- MPLS either forwards the packet itself (onto an interface, possibly via that interface's QoS
  output process) or hands it back to IP by self-delivering it on the stream it arrived on.
- The shim header lives in a field of the **IP datagram** format, so there is no separate MPLS
  packet type: a labelled packet is an IP datagram whose `"MPLS Shim Header"` field is set.
- MPLS also sets a `"MPLS Info"` field holding a transmit timestamp, used at the egress to compute
  the LSP delay statistic.

### 21.2 EXP and PHB mapping

VERIFIED `[h.mpls]` — the support layer offers both a standard mapping and a configurable one:

| function | meaning |
|---|---|
| `mpls_support_std_phb_from_exp_table_get (exp)` | standard EXP to PHB |
| `mpls_support_std_drop_class_from_exp_table_get (exp)` | standard EXP to drop class |
| `mpls_support_std_exp_from_phb_get (phb)` | standard PHB to EXP |
| `mpls_support_exp_from_phb_get (map, phb)` | configured PHB to EXP |
| `mpls_support_phb_from_exp_table_get (map, exp)` | configured EXP to PHB |
| `mpls_support_phb_from_psc_and_drop_class_create (psc, drop_class)` | build a PHB from a scheduling class and a drop class |
| `mpls_support_phb_to_psc_convert (phb)` / `mpls_support_phb_to_drop_precedence_convert (phb)` | the two projections |
| `mpls_support_phb_classifier (pkt, &qpool, &enq_id)` | the queue classifier MPLS installs into the QoS layer |

VERIFIED `[mgr.c]` — which map is used is decided per hop: the NHLFE's own `exp_to_phb_ptr` if it
is non-null, otherwise the node-wide map. On a push or a swap the EXP bits of the new or changed top
entry are computed from the packet's traffic class with that map; on a labelled arrival the traffic
class is computed back from the arriving top entry's EXP with the same choice of map. The node map
comes from the `MPLS_Config` node's `EXP <--> PHB` and `EXP <--> Drop Precedence` attributes, both
defaulting to `Standard Mappings`. VERIFIED `[nd]`.

This is where E-LSP versus L-LSP shows up: an E-LSP carries the class in the EXP bits (so the map
matters), an L-LSP carries it in the label itself. `MplsT_Lsp_Type` (section 2.5) distinguishes
them.

VERIFIED `[h.mpls]`: `MplsT_Phb_To_Exp_Info` is just `{ phb, exp }`, so a configured map is a list
of such pairs. Two lookup rules of the support layer go with it, VERIFIED `[sup.c]`:

- `mpls_support_exp_from_phb_get` scans the eight EXP slots of the map for the PHB asked about and
  returns **0** both when the map is null and when no slot holds it. It never derives a value from
  the standard projection behind the map's back; a configured map is the whole of the node's
  promise, so a PHB it does not mention travels as EXP 0 rather than as `phb & 7`, and the next hop
  recovers the class the map promised rather than one it did not.
- `mpls_support_phb_from_exp_table_get` answers **AF11 (40)** for any `exp > 7`, before it consults
  the map at all. Unreachable from a three-bit field today, but it is a stated model constant and
  our port keeps it.

Our port reads an *empty* map as "Standard Mappings" — that attribute value, rather than a null
pointer — so an empty map still answers from the standard tables, and only a configured map that
omits a row answers 0.

---

## 22. LSP protection and rerouting

### 22.1 What is modelled

VERIFIED `[mgr.c] [rsvp.c] [h.mpls]` — exactly one protection mechanism exists: a **bypass tunnel**
used as a facility-backup by a point of local repair (PLR). There is no one-to-one detour
(`RsvpC_Frr_Protection_Scheme_Onetoone` is declared in `[rsvp.c]` but no code read selects it), no
secondary-path hot standby and no global repair other than the ingress retry of section 15.9.

VERIFIED `[rsvp.c]`, the declared schemes:

```
RsvpT_Frr_Protection_Scheme : None = 0, Onetoone = 1, Manytoone = 2
RsvpT_Manytoone_Scheme      : NA = -1, None = 0, Link = 1, Node = 2
```

and the node-level fast-reroute status constants `FRR_STATUS_DISABLED` = 0,
`FRR_STATUS_ENABLED` = 1, `FRR_STATUS_PER_LSP_CONFIG` = 2, matching the attribute's three symbols
(section 18.3).

### 22.2 How a bypass is requested, selected and used

VERIFIED `[rsvp.c] [mgr.c]`:

VERIFIED `[rsvp.c]`, `rsvp_fast_reroute_flags_in_session_set` — the ingress sets the four session
bits from the node-level `Fast Reroute Status` and the LSP's own
`Recovery Parameters[0].Fast Reroute Configuration[0]` row, which has two attributes,
`Protection Scheme` (an `RsvpT_Frr_Protection_Scheme`) and `Many-to-one Backup Scheme` (an
`RsvpT_Manytoone_Scheme`):

```
set_frr_flags(session):
    if node Fast Reroute Status == FRR_STATUS_ENABLED (1):
        if session.lsp_id != null:
            scheme = LSP."Recovery Parameters"[0]."Fast Reroute Configuration"[0]."Protection Scheme"
            m2o    = (scheme == Manytoone) ? that row's "Many-to-one Backup Scheme"
                                           : RsvpC_Manytoone_Scheme_NA
        session.fast_reroute_flags &= RSVPC_INITIALIZE_FLAGS          # i.e. cleared to 0
        session.fast_reroute_flags |= LOCAL_PROTECTION_DESIRED
        session.fast_reroute_flags |= LABEL_RECORDING_DESIRED
        session.fast_reroute_flags |= BANDWIDTH_PROTECTION_DESIRED    # "not used for now"
        if m2o == RsvpC_Manytoone_Scheme_Node: session.flags |= NODE_PROTECTION_DESIRED

    elif node Fast Reroute Status == FRR_STATUS_PER_LSP_CONFIG (2):
        if session.lsp_id != null:
            scheme = the same LSP attribute
        if scheme == RsvpC_Frr_Protection_Scheme_Manytoone:
            session.fast_reroute_flags |= LOCAL_PROTECTION_DESIRED    # NOTE: no clear first
            session.fast_reroute_flags |= LABEL_RECORDING_DESIRED
            session.fast_reroute_flags |= BANDWIDTH_PROTECTION_DESIRED
            m2o = that row's "Many-to-one Backup Scheme"
            if m2o == RsvpC_Manytoone_Scheme_Node: session.flags |= NODE_PROTECTION_DESIRED

    # FRR_STATUS_DISABLED (0): nothing is set at all
```

Four behaviours our port must copy exactly, all VERIFIED `[rsvp.c]`:

- With the node set to **Enabled**, local protection, label recording and bandwidth protection are
  requested for **every** LSP regardless of the LSP's own `Protection Scheme`; only node protection
  depends on the LSP.
- With the node set to **Use LSP Configuration**, *only* `RsvpC_Frr_Protection_Scheme_Manytoone`
  (2) turns protection on. An LSP configured for one-to-one protection (1) gets **no** flags —
  consistent with section 22.1, where one-to-one is declared and unimplemented.
- `BANDWIDTH_PROTECTION_DESIRED` is always set alongside the other two and the code says it is
  not used, so a transit node must not read it as a real constraint.
- In the `Enabled` branch the flags are cleared first; in the `Use LSP Configuration` branch they
  are **not**, so they accumulate into whatever the session already held.

UNVERIFIED (listed in section 26): in both branches `scheme`, and in the `Enabled` branch `m2o`,
are read only when `session.lsp_id` is non-null, but they are tested unconditionally afterwards, so
a session with no LSP identifier tests an uninitialised value. In practice every RSVP-TE session
has an LSP identifier.

The rest of the mechanism:

```
2. At each transit LSR, when the Resv comes back and LOCAL_PROTECTION_DESIRED is set, the node
   calls rsvp_handle_local_protection_request (record_route, node_protection_desired):
     - it walks the record-route object to learn the next hop and next-next hop,
     - picks a configured bypass tunnel from this node's "Bypass Tunnel Configuration" whose
       end node is the next hop (link protection) or the next-next hop (node protection),
     - checks the bypass's bandwidth against the protected LSP's,
     - checks that the bypass's egress (merge) node uses a global label space,
     - and, if a bypass is still eligible, triggers its signalling with the self interrupt
       RsvpC_Setup_Bypass_Tunnel.
   Each failed check writes its own log message (section 20.2).

3. The chosen bypass name is stored in the protected NHLFE's bypass_tunnel_name, and
   rsvp_associate_primary_lsp_nhlfe_with_bypass_nhlfe links the two NHLFE records.

4. At the ingress the same call is made under the LABEL_RECORDING_DESIRED bit instead of
   LOCAL_PROTECTION_DESIRED.
```

Note the bit asymmetry in step 4, VERIFIED `[rsvp.c]`: the transit node tests
`RSVPC_LOCAL_PROTECTION_DESIRED` (bit 0) but the ingress tests `RSVPC_LABEL_RECORDING_DESIRED`
(bit 1). Our port must copy both tests exactly or the ingress will look for a bypass under the
wrong condition. Listed in section 26 as a suspected OPNET bug whose behaviour we nevertheless
reproduce.

### 22.3 The data-plane switch at the PLR

VERIFIED `[mgr.c]`, `mpls_nhlfe_for_bypass_tunnel_get`, called from the labelled-arrival path
(section 3.3) when `nhlfe.lsp_status == false`:

```
bypass_nhlfe(original_nhlfe, state):
    bypass = LSP path info for original_nhlfe.bypass_tunnel_name
    if bypass == null:                       return null
    if bypass.path_attrs.lsp_active == false: return null      # the bypass itself is down
    nhlfe = original_nhlfe.bypass_nhlfe_ptr
    if bypass.hop_info_lptr != null:
        merge_node = TAIL of bypass.hop_info_lptr              # the bypass's last hop
        label = the incoming label that the PROTECTED LSP's hop list records
                for that merge node                            # mpls_label_from_lsp_hop_get
        state.shim.head.label = label                          # rewrite the top label in place
        state.shim.head.exp   = exp_from_phb (node map, state.traffic_class)
    return nhlfe
```

and back in `mpls_mgr_packet_process` the operation becomes **PUSH**, not SWAP, so the bypass label
is pushed on top of the rewritten original label and the merge node finds the label it expects when
the bypass pops. VERIFIED `[mgr.c]`.

Three consequences for our port, all VERIFIED `[mgr.c]`. The rewrite uses the **node-wide** EXP
map, never the NHLFE's own map, which differs from the normal swap path (section 21.2). The label
the PLR writes is read out of the *protected* LSP's recorded hop list, so the record-route object
must have been built (which is what `LABEL_RECORDING_DESIRED` is for). And the walk's result
variable is initialised to `MPLSC_NULL_LABEL`, with the two assignments above made **without any
test**: when the hop list records no label for the merge node, the null label and the node map's
EXP bits are what go on the wire. Our port therefore returns the null label from
`label_from_lsp_hop_get` on a miss and writes it unconditionally; guarding the rewrite instead left
the arriving label and its EXP bits in place, which is a different packet.

What the hop list can hold in our port, and the limit that follows: the recorded label is
**configuration**. The path list is shared by every node of the scenario and is read-only during a
run (section 24.3), so a label a transit node allocates at signalling time goes into that node's
own runtime record and is not visible to the point of local repair. A bypass therefore protects a
hop whose expected label is configured, which is what this module's open item 4 already requires —
signalling a local-protection request, and with it the record-route object that would carry the
label, is not implemented. Listed in `sim/docs/mpls.md`.

### 22.4 Failure and recovery propagation

VERIFIED `[mgr.c]`, `mpls_mgr_lsp_failure_recovery (intrpt_code)`, reached by the `FAIL_REC` arc of
section 3.1 when the interrupt code is below the IP observer limit: the code identifies the failed
or recovered object, the manager finds every LSP whose recorded downstream hop is that object
(through the `MplsT_LSPs_Downstream_Hop_Info` records, keyed by next-hop node and link objid) and
calls `mpls_support_lsp_mappings_reset (label_spaces, lsp_name, status, ip_module_data)` with
`MPLSC_LSP_FAILURE` or `MPLSC_LSP_RECOVERY`. That helper flips `lsp_status` on every NHLFE of the
LSP and sets the weight of every FTN entry of that LSP to `Failed_LSP_Weight` (-2) on failure, so
the load-balancing selector of section 4.3 immediately stops choosing it and falls to the backup.

VERIFIED `[mgr.c]`, `mpls_mgr_lsp_weight_set (binding, lsp_name, command)` is the function that
writes the weight, restoring `original_weight` on recovery and then renormalising the entry's
surviving weights (section 4.3).

Three properties our port has to add here, because the notification is declared **network wide**
(section 3.1) and therefore reaches every node of the scenario in one conservative window, on every
partition thread at once:

- *Which of the two it is* comes from the interrupt itself (`Fail` or `Recover`), and only then
  from the IP observer's event or the invocation's argument memory when one of those is actually
  present. Deriving it from the observer alone made a recovery look like a failure on every node
  with no ip module attached, which re-failed the LSP, left it down for the rest of the run and
  never wrote `LSP.LSP Recovery Time`.
- *One reset per LSP.* The affected list is collected once per NHLFE, so it has to be sorted and
  deduplicated before the second pass, or an LSP with k records on the node is reset k times.
- *Only that LSP's rows.* Each label space keeps an index from LSP name to its NHLFE indices and to
  the FEC names of the FTN entries that carry them, so a reset is O(rows of that LSP) instead of a
  walk over every NHLFE and every FTN entry of every space with a string compare at each step.

VERIFIED `[rsvp.c]`: RSVP's own `FAIL_REC` arc runs `rsvp_lsp_fail_rec`, which
(`rsvp_check_for_interrupt_source`) decides whether the failed object is on one of this node's LSP
routes and then calls `rsvp_handle_failure` or `rsvp_handle_recovery`; at the head end a failure
ends in `rsvp_start_lsp_switchover` (section 15.9), and `rsvp_handle_lsp_failure (lsp_name)` records
`attrs.fail_time` so that the recovery-time statistic can be written when the LSP comes back.

VERIFIED `[ldpmgr.c]`: the LDP manager's equivalent is
`mpls_ldp_mgr_failure_recovery (intrpt_type, intrpt_code)`, with
`mpls_ldp_mgr_hello_adjacency_recover` to bring an adjacency back and
`mpls_ldp_mgr_lsp_fail_time_write` to stamp the failure time.

VERIFIED `[ldpmgr.c]`: the `Recovery Configuration` attributes decide *how* a failure is noticed —
`Link Failure Detection` is `Through Loss of Signal` (immediate) by default, and
`Node Failure Detection` is `Immediate` by default; the alternative for both is
`Through Keepalives`, which the model documents as much slower. The local constant
`Detect_Immediately` is 0.

---

## 23. Deliberate OPNET simplifications versus the RFCs

Each item names the file that shows it, so an implementer can decide per item whether to copy
OPNET or to follow the RFC. Unless noted, our port should copy OPNET so that the validation runs
compare.

**FEC and label semantics**

1. A FEC is a seven-tuple **string** matched by exact equality (section 5.1), not an address
   prefix with a mask as in RFC 5036; topology LDP uses a different FEC-name producer again (the
   destination address string, section 11.3). There is no longest-prefix FEC match anywhere.
   VERIFIED `[sup.c] [ldptopo.c]`.
2. The RFC 3032 bottom-of-stack bit is not modelled: `MplsT_Label_Stack_Entry.selector` is never
   written and "bottom of stack" is the end of a linked list. VERIFIED `[h.mpls] [mgr.c]`.
3. Penultimate-hop popping is encoded as "the NHLFE's outgoing label is 3" rather than as an
   implicit-null advertisement with its own semantics; label 3 is used both as the advertised null
   label and as the fast-reroute dummy label. VERIFIED `[h.mpls] [lspmgr.c] [rsvp.c]`.
4. A pop that **empties** the stack performs no TTL decrement at all: the popped label's
   undecremented TTL is written straight into the IP header, although the drop test was applied to
   that value minus one (section 3.4 rule 2). RFC 3443's uniform model decrements once per hop in
   both directions. Our port copies OPNET; acceptance test 7 pins both halves.
5. Labels are allocated as a strictly increasing integer from 16 upwards per label space, with a
   FIFO free list; there is no platform label range and no label block management, and the reuse
   path leaves the recycled label's NHLFE binding list null (section 4.2). VERIFIED `[lib.c]`.
6. CR-LDP always creates `MplsC_Lsp_Type_Dyn_Elsp`; no code path produces a dynamic L-LSP.
   VERIFIED `[lspmgr.c]`.

**LDP**

7. The LDP identifier is a node-name string plus an integer, not a 4-byte router id plus a 2-byte
   label space id; the label space id is the receiving interface index. VERIFIED `[h.ldp]
   [ldpmgr.c]`.
8. The active/passive role is decided by `strcmp` on node names, not by comparing transport
   addresses numerically. VERIFIED `[ldpmgr.c]`.
9. **No session parameter is negotiated.** The Initialization message carries a hard-coded
   `keep_alive_time` of 100 and `A = 1`; `protocol_version`, `D`, `PVlim` and `Max_PDU_Length` are
   never written and never read. The only acceptance test for an Initialization is "does the sender
   have a hello adjacency". VERIFIED `[sess.c]`.
10. **No Notification is ever sent on a session error.** Both rejection paths print a line to
    standard output and set an internal error flag. VERIFIED `[sess.c]`.
11. Label distribution mode is fixed to **downstream on demand** (`A = 1`), including in the
    "topology-driven" child, which sends Label Requests derived from route redistribution rather
    than unsolicited Label Mappings. VERIFIED `[sess.c] [ldptopo.c]`.
12. Label **withdrawal is not modelled**: Label Withdraw and Label Abort Request are received and
    discarded, the `mpls_lsp_mgr` arcs guarded by `LDP_WITHDRAW` and `ERROR_1` are the constant 0 so
    its `release` state is unreachable, and `mpls_ldp_topo` relies on IP route redistribution
    instead. The file states the consequence: the model's LDP converges *faster* than real LDP, and
    the time LDP needs to adapt to a routing change is not modelled. VERIFIED `[ldpmgr.c]
    [lspmgr.c] [ldptopo.c]`.
13. **Loop detection is not implemented.** The Hop Count and Path Vector TLV code points are
    declared but never put on the wire, and the one place a loop check belongs (refusing to answer a
    Label Request on the NHLFE's own outgoing interface) is a comment stating the assumption that
    the routing protocol is loop-free. VERIFIED `[h.ldp] [ldptopo.c]`.
14. Label **retention** and **control** mode are not configurable and not modelled: a mapping is
    kept exactly as long as the LSP state that owns it, and there is no liberal/conservative or
    independent/ordered choice. Ordered control is implicit in CR-LDP (each hop waits for the
    downstream mapping) and independent control is implicit in topology LDP (each hop answers from
    its own FTN). UNVERIFIED as a statement about intent; VERIFIED as an absence in the files read.
15. A Label Request for an unknown FEC is answered with **label 3**, not with a No-Route
    notification, and never creates a FEC. VERIFIED `[ldptopo.c]`.
16. Topology-driven LDP only works with a **global** label space; a per-interface label space
    produces a log message and no bindings. VERIFIED `[ldptopo.c]`.
17. Every LDP TLV field has a **constant** declared bit size independent of its contents
    (section 12.5), and the code carries a note that the Label Request's 200-bit optional parameter
    size ought to depend on the number of explicit-route hops. The `PDU Length` and
    `Message Length` fields of the PDU are never written. VERIFIED `[lspmgr.c] [ldptopo.c]
    [pk.ldp]`.
18. An extra non-RFC field `LDP Type` distinguishes LDP from CR-LDP on one shared port and one
    shared format. VERIFIED `[sup.c]`.
19. Explicit-route hops are matched by **node name**, not by address, when a hop pops itself off the
    ERO. VERIFIED `[lspmgr.c]`.
20. `MplsC_LDP_Route_Recovered` (25) is an OPNET-invented status code, and only three of the 26
    status codes are ever sent. VERIFIED `[h.ldp] [lspmgr.c]`.
21. The Address and Address Withdraw messages are not implemented at all, so there is no
    address-list learning; the IPv4/IPv6 Transport Address and Configuration Sequence Number TLVs
    are likewise unused. VERIFIED `[ldpmgr.c] [h.ldp]`.
22. Link hellos are sent with the targeted-hello bit `T = 1` (section 8.3). VERIFIED `[disc.c]`.

**RSVP**

23. There is **one message format for every message type**; unused objects are simply left
    uninitialised and excluded from the size arithmetic. There are no object headers, no class/C-type
    numbers and no object ordering rules. VERIFIED `[pk.rsvp] [h.rsvp] [rmsg.c]`.
24. The **label travels in the flowspec** (`RsvpT_Tspec.lsp_label`), not in an RFC 3209 LABEL
    object. VERIFIED `[rsvp.c]`.
25. A Path message is a **fixed 112 bytes** regardless of its sender descriptors or explicit-route
    hops, and a PathTear a fixed 76 bytes (section 14.4). VERIFIED `[rmsg.c]`.
26. The TSPEC is `{ bucket_rate, bucket_size, delay, lsp_label }` — four doubles' worth of
    information for a fixed 32 bytes, with no peak rate, minimum policed unit or maximum packet
    size, so there is no RFC 2210 Int-Serv parameter set. The `delay` member is documented as not
    used when signalling LSPs. VERIFIED `[h.rsvp]`.
27. **Admission control is a single scalar bandwidth check per interface**, delegated to IP's
    traffic-control side (section 15.6); there is no setup/holding priority, no preemption (the
    `Preemption` attribute is never read) and no class type. CR-LDP's version is the same scalar
    through `ip_te_resource_reserve`. VERIFIED `[rsvp.c] [lspmgr.c]`.
28. **Resv refreshes are not sent for LSP states**; the state is kept alive locally instead
    (section 15.7). An RSVP-TE LSP therefore never times out from the head end's own inactivity.
    VERIFIED `[rsvp.c]`.
29. `Authentication`, `Graceful Restart`, `Prefix Filtering`, `Neighbor Configuration` and
    `Preemption` are configuration-only: present in the attribute tree, read by nothing
    (section 18.5). There are consequently no RSVP Hello messages and no graceful restart.
    The LSP constraint record's `include_all` belongs in the same list: the conformance predicate
    takes three masks and no such flag (section 16.2), so an "all of these resource classes"
    constraint is configurable and has no effect. VERIFIED `[prm] [rsvp.c] cspf_defs.h`.
30. Enabling MPLS on an interface silently **disables classical RSVP on that interface** when
    RSVP-TE is in use. VERIFIED `[rsup.c]`.
31. A strict explicit-route hop is assumed directly connected and is never run through CSPF; if it
    is not directly connected, the Resv path ends the simulation with
    an error saying the RSVP next hop is not directly connected. VERIFIED `[rsvp.c]`.
32. `RsvpC_Set_LSP` (message type 8) is an internal marker, not a wire message. VERIFIED
    `[rsvp.c]`.
33. CSPF depends on **OSPF or IS-IS being configured on the node**: the graph is read out of the
    OSPF process's registry record, and the LDP manager treats its absence as a fatal error.
    VERIFIED `[ldpmgr.c] [rsvp.c]`.
34. The LSP `Flooding Thresholds`, reoptimization and `Revert Timer` attributes are documented
    vendor features with no model behind them in 14.5. VERIFIED `[prm]` plus the absence of any
    reader.

**Protection**

35. Only facility backup through a configured bypass tunnel is modelled; one-to-one detour is
    declared and unused. The PLR's label rewrite uses the node-wide EXP map rather than the LSP's
    (section 22.3). VERIFIED `[rsvp.c] [mgr.c]`.
36. Fast reroute is incompatible with CR-LDP, and the model says so with a log message rather than
    refusing the configuration. VERIFIED `[sup.c] [ldpmgr.c]`.

**Structural**

37. MPLS is invoked synchronously by IP rather than being a layer with its own queues
    (section 1.2), and it returns a packet to IP by self-delivering it on its own input stream.
    VERIFIED `[mgr.c]`.
38. The bidirectional static-LSP parsing branch is dead code: the directionality variable is
    initialised to `One_Directional` and never assigned. VERIFIED `[mgr.c]`.
39. The label operation is written into the shared NHLFE record rather than carried with the packet
    (section 3.3). Our port stores it per packet; the observable behaviour is identical because the
    invocation is synchronous.

---

## 24. How this plugs into our modules, and the `op_*` KPs we still need

### 24.1 Module shape

A new module `sim/modules/mpls` providing `netlab_mpls`, namespace `netlab::mpls`, with the eight
process models of section 1.1 as classes over FSM data tables, exactly as
`sim/docs/process.md` prescribes:

| our class | OPNET process model |
|---|---|
| `MplsMgr` | `mpls_mgr` |
| `MplsLdpMgr` | `mpls_ldp_mgr` |
| `MplsDiscoveryMgr` | `mpls_discovery_mgr` |
| `MplsSessionMgr` | `mpls_session_mgr` |
| `MplsLspMgr` | `mpls_lsp_mgr` |
| `MplsLdpTopo` | `mpls_ldp_topo` |
| `Rsvp` | `rsvp` |
| `MplsConfig` | `mpls_config` |

plus a support layer `netlab::mpls::lib` (the label information base of section 4, the FEC-name
functions of section 5, the EXP/PHB maps of section 21.2) and `netlab::mpls::path` (path objects,
constraints, routes). RSVP's packet and object helpers go in `netlab::mpls::rsvp`. Everything the
label space needs — an ordered string map, a dense vector — comes from our own containers, not from
OPNET's PRG library, which we do not have and do not need to reproduce by name
(`sim/docs/process-kp-coverage.md` has no `prg_*` entries).

### 24.2 What the `ip` module must gain

`sim/docs/ip.md` section "What the wave-4 routing protocols use" already gives us the hooks for the
*control* plane. The *data* plane needs four additions, each of which maps to something this
specification pins down:

1. **An MPLS hand-off on the forwarding path.** IP must be able to classify a datagram into a FEC
   name, put it in the routing-indication ICI (`mpls_fec_name`, plus `pe_vrf_name` for the VPN
   case) and invoke the MPLS process synchronously with the `MplsT_Invoke_Info` equivalent
   (section 1.2, 3.3). Our `fwd` free functions in `netlab::ip::fwd` are the right place for the
   call, mirroring where OPNET keeps it.
2. **Two new fields on an IP next hop**: the marker `IPC_INTF_TBL_INDEX_LDP_BIND` in place of the
   interface index, and a slot carrying the FEC name (section 11.7). Without them topology LDP
   cannot steer traffic into an LSP.
3. **A shim-header field on the IP datagram format** holding the label stack as a structure field
   whose size is `32 * |stack|` bits, plus an `"MPLS Info"` field holding the transmit timestamp
   (sections 4.4, 21.1). Our `packet` module's by-index structure fields already support this; the
   `ip` module must declare both fields and cache their indices.
4. **A TE resource counter per interface**, with reserve and free operations and the two configured
   limits of section 15.6, since both CR-LDP and RSVP-TE admission control go through it
   (`ip_te_resource_reserve` / `ip_te_resource_free` in OPNET). It belongs in `ip`, not in `mpls`,
   because `ip_dispatch` also reads the available bandwidth.

The MPLS module itself installs **no routes** through `RouteApi::install`. It consumes the
redistribution sink (`set_redistribution_sink`) for topology LDP (section 11.4) and the observer
subscription (`subscribe_events`, codes −9001…−9004) for failure and recovery (sections 3.1, 22.4).
That is a good fit: our `ip` module's redistribution sink already delivers ADD/UPDATE/WITHDRAW in
(protocol, source_id) order, which is what `mpls_ldp_topo` needs, and our observer codes already
carry the interface index and the time.

### 24.3 What the `netmodel` module must gain

`sim/docs/netmodel.md` has nodes, links and modules but no **path object**. MPLS needs one:

- an ordered hop list (`MplsT_Static_Hop_Info` equivalent, section 16.1) and an attribute block
  (`MplsT_Path_Attrs`, section 16.1);
- the association queries `paths associated with this node's name` and
  `count of paths starting at this node` (section 6.1), with a deterministic order, because the
  order of the path list decides the order in which LSPs are scheduled and therefore which label
  each gets;
- a scenario-wide path list (`Mpls_Path_Support_Path_List_Get`) and the two lookups by objid and by
  name;
- a per-path mutable state slot (`MplsT_Lsp_State_Info`, section 6.1 and 15.5), since both
  signalling protocols keep their TE bindings and weights there.

A path must be a first-class model object with a stable identifier, because the LSP objid is what
every per-LSP statistic is registered against (section 19.1).

**The path list is configuration, and read-only for the duration of a run.** The reference model
keeps `lsp_active`, `fail_time`, `estab_start_time`, the retry walk's own cursor and the label each
hop recorded inside the shared path object, and gets away with it because it is single-threaded.
Here every node of the scenario reads the same list, so a node that wrote into it during the run
would race with every other node's read — and the failure/recovery notification is network wide
(section 3.1), so the writes happen at the same instant on every partition thread. Our port keeps
one runtime record per node and per LSP instead (`NodeData::lsp_runtime`, keyed by the path
object's id so iteration stays ordered), holding:

| field | written by |
|---|---|
| `lsp_active` | the head end when the LSP comes up, every node on a failure or recovery notification, the teardown |
| `fail_time`, `failed` | the failure notification; read by the recovery-time sample |
| `estab_start_time`, `establishing` | the node that *began* the setup; the setup-time sample is written only there, so no node reads another node's stamp |
| `weight`, `has_weight` | the ingress, from the weight the signalling protocol was handed in its notification rather than read back out of the path object |
| `next_attempt_rte`, `attempts_left`, `next_attempt_time` | the head end's retry walk (section 15.9), seeded from the configured `max_attempts` and route index at the first failure |
| `recorded_in_label` | the node's own incoming label for the LSP (section 22.3) |

A statistic a transit node could only compute from the ingress's stamp is therefore not written at
a transit node at all; if one is needed later, the stamp travels in the signalling message, which
is already a field-bearing PDU.

### 24.4 `op_*` KPs the process module does not have yet

Checked against `sim/docs/process-kp-coverage.md` as of this branch. Needed by this
specification and **unimplemented**:

| KP | why MPLS/LDP/RSVP needs it |
|---|---|
| `op_stat_obj_reg` | every one of the 16 LSP/flow object statistics of section 19.1 is registered against the LSP path object or the link, not against a module. Without it the whole MPLS statistics surface is unreachable. **This is the one blocking gap.** |
| `op_pk_encap_flag_set`, `op_pk_encap_flag_is_set` | the record-route flag set on every Label Request (section 10.3) and the background-utilisation tracer flag tested on every forwarded packet (section 3.3, 3.4) |
| `op_ima_obj_svar_get` | `mpls_session_mgr` reads its parent's `ldp_topo_prohandle` state variable by name (section 9.5). Our port can avoid this by passing the handle in the parent-to-child memory, but then the KP stays unimplemented and the coverage table should say so deliberately |
| `op_prg_pmo_define`, `op_prg_pmo_alloc` | OPNET's pooled-memory allocator, used for every LDP session, LSP-manager and RSVP message-fields block. Our allocators can replace it; the decision should be recorded rather than left as a silent gap |
| `op_pk_format_print_proc_set` | RSVP installs ODB print procedures for its two packet fields (section 20.1). Needed only for trace fidelity |
| `op_intrpt_type_register` | RSVP registers for `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER` (section 13.5) |

Needed and only **partial** today, where this specification depends on the part that is missing:

| KP | what this specification needs from it |
|---|---|
| `op_pro_valid` | the LDP manager tests a child's liveness before every invoke (sections 7.2, 7.6); a child that has self-destructed must test false |
| `op_ev_cancel`, `op_ev_pending` | the hello and keepalive hold timers are cancelled and rescheduled on every message (sections 8.4, 8.5), and the LSP retry event is cancelled when the LSP comes up (section 15.4) |

Already available and load-bearing, listed so the implementer does not re-derive them:
`op_pro_argmem_access`, `op_pro_invoke`, `op_pro_create`, `op_pro_invoker`, `op_pro_tag_set`,
`op_pro_modmem_install`, `op_intrpt_schedule_call` (including the end-of-simulation form),
`op_intrpt_force_remote` (nested, same partition — this is what the RSVP traffic-control downcall
of section 15.6 needs), `op_intrpt_ici_mut` (which is exactly the "read the status back out of the
installed ICI" idiom of section 15.6), `op_ici_install`, `op_pk_fd_set` with a structure field and
copy/free callbacks, `op_pk_nfd_name_to_index`, `op_pk_total_size_set`, `op_pk_deliver`,
`op_dist_uniform`, `op_topo_assoc_count`, `op_prg_log_handle_create`, `op_prg_log_entry_write`.

### 24.5 Determinism obligations

Three places draw randomness or iterate a container in a way that can reach a result. Each must be
pinned, per `sim/CONTRACT.md`:

1. **`weighted_selection_function`** draws one `uniform(0,1)` per forwarded packet (section 4.3).
   It must draw from the *forwarding* process's own RNG stream, so that the sequence depends only
   on how many packets that node forwarded — not on how many LSPs exist or in what order they came
   up.
2. **The RSVP refresh jitter** draws one `uniform(0,1)` per node at initialisation (section 13.5).
   It must come from the RSVP process's stream, drawn at a fixed point in the initialisation order,
   or every node's refresh phase moves when an unrelated module is added.
3. **Every hash table in this specification must be an ordered map in our port.** The FTN, the
   hello-adjacency table (five keys), the LSP table, the per-NHLFE flow tables, the used-NHLFE
   table and the bypass-tunnel table are all iterated somewhere that reaches a result — the
   end-of-simulation statistics walk the used-NHLFE list, and the LDP label-request queue is
   drained per key (section 11.5). An unordered container here breaks bit-identical results.

Two more ordering facts to preserve: the pending label-request queue is drained **from the tail**
(LIFO, section 11.5), and `simple_selection_function` returns the **tail** of the NHLFE list
(section 4.3).

Three further obligations this module ran into, all of them things a digest over the label spaces
does not catch:

4. **A packet id must never reach a packet field, a statistic or a comparison.** Its high bits are
   the partition number, so anything derived from it differs between a one-partition and a
   four-partition run of the same seed. The LDP `Message Id` is the case in point (section 12.1);
   it is a per-node counter here.
5. **Simulated time is `SimTime`, not double seconds, wherever it drives a timer.** The RSVP path,
   resv and blockade expiry times and the per-LSP stamps of section 24.3 are compared against the
   engine's clock and re-derived into scheduled events; a double of absolute simulated seconds
   resolves to about 20 ps at 1e5 s, so both the comparison and the re-derived schedule stop being
   exact as the run gets long. Doubles stay at the configuration edge. The same applies to a time
   *carried in a packet*: the push hop's transmit stamp is an integer picosecond count in the
   datagram's "MPLS Info" field, so the delay sample the egress computes depends only on the
   elapsed interval.
6. **A double that crosses a TLV must round-trip.** The LDP and RSVP codec writes doubles with
   `std::format("{}", v)`, the shortest form that reads back exactly; a 12-significant-digit
   rendering lost more than a picosecond of a jittered refresh interval, so the receiver armed a
   different timer from the one the sender advertised.

### 24.6 Where this sits in the wave order

`sim/HANDOFF.md` puts MPLS in wave 4 after OSPF. That order is forced, not a preference: CSPF reads
the OSPF process's `CSPF Graph` registry attribute (section 16.3), and `mpls_ldp_mgr` treats a
missing OSPF process as fatal. An MPLS module built before `ospf` can only be tested with static
LSPs and with explicit routes whose hops are all strict.

---

## 25. Acceptance tests

Each test states the expected number, not a direction. "Our" means the NetLab implementation.
Tests 1 to 37 and 41 to 50 are self-contained: they need no reference capture and can be written
before any OPNET run, except tests 21 and 24, which are marked because they depend on an open
question in section 26. Tests 38 to 40 are reference comparisons against a captured `opnet.ref`
(`sim/docs/validation.md`). Tests 41 to 50 were added in the review wave, each pinning a defect
the first implementation of this module had.

**Label information base**

1. **First dynamic label is 16.** Create one label space, allocate one label. Expect exactly
   `16`. Allocate three more: expect `17`, `18`, `19`. (Section 4.2.)
2. **Reserved labels are pre-created.** After `label_space_create`, the ILM has exactly `16`
   entries (indices 0..15) and `next_available_max_label == 16`. (Section 4.2.)
3. **Freed labels are reused FIFO.** Allocate 16, 17, 18; free 17 then 18; allocate twice. Expect
   `17` then `18`, and the next allocation after that is `19` — the free list is appended at the
   tail and consumed from the head. Also assert that each reused label comes back with a usable
   (non-null) NHLFE binding list. That assertion pins **parity**, not a fixed defect: the
   reference frees the binding list and recreates it lazily on the next bind (section 4.2).
4. **FEC name format.** `fec_compute(tos=-1, protocol=6, src=10.0.0.1, dest=10.0.1.1,
   src_port=-1, dest_port=80, in_iface=2)` returns a seven-field `#`-separated string whose first,
   second, fifth, sixth and seventh fields are exactly `-1`, `6`, `-1`, `80`, `2`, and whose third
   and fourth fields are the two addresses printed as unsigned 32-bit decimals, most significant
   octet first. Expect exactly `"-1#6#167772161#167772417#-1#80#2"`. (Section 5.1; the field order,
   the separator, the `%u` formatting and the octet order are all VERIFIED.)
5. **Null ranges become 0.** The same call with both address ranges null returns
   `"-1#6#0#0#-1#80#2"`.

**Forwarding plane**

6. **TTL accounting across a three-label stack.** A packet arrives with IP TTL 64 and a stack
   whose top entry has TTL 10 and two entries below (TTLs 11 and 12, which must be ignored).
   Perform one POP at a node whose NHLFE has a valid outgoing interface. Expect the new top
   entry's TTL to be exactly `9`, the entry below it still `12`, and the IP TTL still `64`.
   (Section 3.4 rule 2.)

   **Clarification (wave 4, mpls builder).** The reason the second entry's own TTL of 11 never
   appears is worth stating, because it is what the test is really about: the pop takes the
   *popped* entry's undecremented TTL (10), writes it into the new top and decrements that once,
   so whatever the new top held before is overwritten, and the entries below the new top are
   never touched at all. A pop therefore lowers the observable label TTL by exactly one however
   deep the stack is, and the per-entry TTLs below the top are dead data.
7. **The emptying pop does not decrement, but still drops at 1.** A packet with IP TTL 64 and a
   single label of TTL 10 is popped: expect IP TTL exactly `10` — not 9 — and no shim-header field
   on the packet. The same packet with the single label's TTL set to `1`: expect it dropped with
   the TTL notification and `0` packets forwarded, even though the pop would have emptied the
   stack. (Section 3.4 rule 2.)
8. **Packet size per label.** An IP datagram of 1000 bits gains exactly `32` bits per push:
   after one push `1032`, after two `1064`, after a pop back to `1032`. (Section 4.4.)
9. **Push onto an existing stack inherits the label TTL.** Stack top TTL 7, IP TTL 64; push.
   Expect the new top entry's TTL exactly `6`, the entry below unchanged at `7`.
10. **Swap does not touch the IP TTL.** Top TTL 5, IP TTL 64; swap. Expect top TTL `4`, IP TTL
    `64`.
11. **Unknown top label is popped, not dropped.** Arrive with a three-entry stack whose top two
    labels have no ILM entry and whose third does. Expect the packet forwarded with a one-entry
    stack and exactly `2` entries removed. With a one-entry unknown stack, expect the packet
    delivered back to IP and `0` packets dropped.
12. **Label 3 at the ingress means pop.** An unlabelled packet whose FEC maps to an NHLFE with
    outgoing label 3: expect the operation chosen to be POP and the packet to leave with no shim
    header. (Section 3.3.)
13. **Weighted selection is a probability split, and a failure is renormalised.** One FEC with
    three primary NHLFEs of weights 0.5, 0.3, 0.2 and one backup of weight −1. Forward 100000
    packets with a fixed seed. Expect each primary's share within ±1% of 50000 / 30000 / 20000 and
    the backup's share exactly `0`. Then fail the first primary **through
    `mpls_mgr_lsp_weight_set`** and forward 100000 more: the survivors are renormalised to 0.6 and
    0.4, so expect `60000` and `40000` within ±1% and the backup still exactly `0` — a backup is
    reached only when no primary is left. Separately, bind two primaries each configured with
    weight 1.0 and assert the stored weights are 0.5 and 0.5 and the traffic splits in half: the
    configured weights are a ratio. (Section 4.3.)
14. **Simple selection takes the tail.** With three NHLFEs added in order A, B, C,
    `simple_selection_function` returns C's index on every call. (Section 4.3.)

**LDP**

15. **Hello hold time resolution.** Local hold time 30, a hello advertising 15: the adjacency
    timer is armed at `now + 15`. With local 10 and remote 15: `now + 10`. (Section 8.4.)
16. **Clamps.** Configure `Link Hello Hold Time` 0 and `Link Hello Message Interval` 0: the
    effective values are exactly `1000000.0` and `20.0`. Configure `Hold Time/Timeout` 0.0 and
    `Keepalive Interval` 0.0: both become `-1.0`, and the session then sends exactly `0` KeepAlive
    messages for the rest of the run. (Section 8.1, 9.4.)
17. **Adjacency key count.** After one hello from peer `R2` on interface 3, the adjacency table
    contains the *same* adjacency under exactly `5` keys, one of which is the string `"R2-3"`.
    (Section 8.4.)
18. **Role selection.** On nodes named `R1` and `R2`, the node whose own name sorts *earlier* is
    the **passive** one: on `R1`, `role("R2")` returns `Passive` because `strcmp("R2","R1") > 0`;
    on `R2`, `role("R1")` returns `Active`. So `R1` is passive, `R2` is active, and exactly `1` TCP
    connect is attempted, by `R2`. (Section 7.9. The test exists because the sense is the opposite
    of the intuitive reading.)
19. **Handshake message count.** Two LDP peers with keepalives disabled exchange exactly `2`
    Initialization messages and `2` KeepAlive messages before both sessions are `operational`, and
    the **active** side reaches `operational` strictly before the passive side — the passive side
    sends its Initialization and its KeepAlive in the same executive, so the active side has both of
    its two required messages one message delay earlier. (Section 9.2. The test exists because the
    intuitive reading is the other way round.)
20. **Initialization contents.** The Initialization message's session-parameters TLV has
    `keep_alive_time == 100` and `A == 1`, whatever the configured keepalive interval, and the
    field's declared size is exactly `72` bits. (Section 9.3.)
21. **PDU sizes.** With the format overhead of `168` bits (section 12.1), a Hello is exactly
    `200` bits, an Initialization `240` bits, a KeepAlive `168` bits, a CR-LDP Label Request
    `168 + 96 + 200 = 464` bits, a CR-LDP Label Mapping `168 + 128 + 96 = 392` bits, a CR-LDP Label
    Release `168 + 32 + 32 = 232` bits, a CR-LDP Notification with one of the three forwarded status
    codes `168 + 112 + 32 = 312` bits, a plain-LDP Label Request `168 + 96 = 264` bits and a
    plain-LDP Label Mapping `168 + 96 = 264` bits. (Sections 12.1, 12.5. *Needs a live-OPNET check
    of whether the format's fixed 168 bits are really counted in the packet's total size, since no
    code writes `PDU Length`.*)
22. **Egress advertises 3.** A three-hop CR-LDP LSP `A -> B -> C`: the Label Mapping C sends to B
    carries label exactly `3`, B allocates `16` and sends it to A, and B's NHLFE has operation POP
    with **no** FEC bound. A's FTN entry points at an NHLFE with outgoing label `16` and operation
    PUSH. (Section 10.4.)
23. **Unknown FEC is answered with 3, a known one with its own label.** Topology LDP: drive a
    *real* Label Request from R1 to R2 (queue it on R1 before the adjacency comes up, so the
    pending-queue drain of section 11.5 sends it) for a prefix R2 has no FTN entry for, and a
    second one for a prefix R2 does have an entry for. Expect exactly `2` requests received and
    `2` Label Mappings in reply; the first carrying label `3` and the second carrying that FTN
    entry's own label; R2's FTN size unchanged by either; and R1's resulting NHLFEs to be
    POP with outgoing label 3 for the unknown FEC and PUSH with the advertised label for the
    known one. (Sections 11.5, 11.6, 11.7.) *The first version of this test posted a bare remote
    interrupt to R1's own LDP manager and asserted `ftn_size() == ftn_before` (0 == 0) and
    `sent_count >= mappings_before` (0 ≥ 0) — both vacuous, and no Label Request ever reached R2.*
24. **Targeted hellos.** With the shipped default configuration, exactly `0` targeted-hello
    discovery children are created and exactly `1` broadcast child is. *Needs a live-OPNET
    observation to confirm, because the attribute shape and the code disagree (section 18.4).*
25. **Discovery start gate.** With `LDP Discovery Start Time` at its default of `-1.0`, exactly
    `0` hellos are sent for the whole run. With it set to 10 and `LDP Discovery End Time` 100 and an
    interval of 20, exactly `5` hellos are sent per adjacency (at 10, 30, 50, 70, 90 — the next
    would be at 110, which is not strictly less than 100). (Sections 8.1, 8.3.)

**RSVP-TE**

26. **Refresh jitter bounds.** With `Refresh Interval` 30, the effective interval is in
    `[15.0, 45.0)` and is drawn exactly once per node; over 64 nodes with one seed the mean is
    within ±2 s of `30.0`. (Section 13.5.)
27. **State lifetimes.** With `Refresh Interval` 30 (unjittered for the test) and
    `Lifetime Multiplier` 3, a path state created from a Path message whose `time_values` is 30
    expires at `now + 90`. A blockade state with `Blockade Multiplier` 1.0 expires at `now + 30`.
    A path state created to signal an LSP expires at `now + 30`, i.e. **one** interval, and is
    extended to `now + 90` at the first refresh tick. (Sections 15.2, 15.7.)
28. **Message sizes.** A Path message is exactly `112` bytes however many sender descriptors or
    explicit-route hops it carries. A Resv with one sender descriptor holding one sender, no scope
    and no confirm request is exactly `48 + 32 + 12 = 92` bytes; add a confirm request and it is
    `100`; add a scope list of two addresses and it is `100 + 4 + 2*4 = 112`. A ResvTear with the
    same one-sender descriptor is `40 + 44 = 84` bytes, a ResvErr `52 + 44 = 96`, a ResvConf
    `48 + 44 = 92`, a PathTear exactly `76`. (Section 14.4.)
29. **Egress sends label 3 and builds no ILM.** A three-hop RSVP-TE LSP `A -> B -> C`: the Resv C
    sends carries `lsp_label == 3`; C's ILM size is unchanged; B allocates `16`, builds one ILM
    entry with operation POP, and sends `16` upstream; A builds one push NHLFE with outgoing label
    `16` and exactly one FTN entry per bound interface. (Sections 15.4, 15.5.)
30. **Retry policy.** An LSP with three configured routes, `retry_timer` 45 and `max_attempts` 2,
    all three routes unroutable: expect attempts at `t0`, `t0`, `t0` (routes 1, 2, 3 tried
    immediately in priority order), then at `t0 + 45`, `t0 + 45`, `t0 + 45`, then one last attempt
    at `t0 + 90` and no further one — exactly `7` setup attempts, `max_attempts` decremented
    exactly twice, and `0` Path messages sent. (Section 15.9.)

    **Correction (wave 4, mpls builder).** The first draft of this test said six attempts. Section
    15.9's own order gives seven: the switchover *schedules* the next attempt and only then
    decrements the attempt count, so the third attempt of the second round — which runs with
    `max_attempts` still 1 — schedules a seventh before the count reaches zero, and that seventh
    attempt finds the count exhausted and stops. Counting the rounds (3 + 3) misses it. The
    implementation follows section 15.9 and `test_rsvp_proc.cpp` pins all seven, with the three
    immediate attempts at the start time, three at `+45` and the last at `+90`.
31. **Admission control.** An interface with `Maximum Reservable BW` set to `75%` (the shipped
    default is `100%`, section 18.5) of a 10 Mbit/s link
    (7.5 Mbit/s) and three LSPs asking 3 Mbit/s each: the first two succeed, the third fails.
    Expect `RSVP.Number of Successful Requests` to end at `2`, `RSVP.Number of Rejected Requests`
    at `1`, and exactly `1` ResvErr with error code `RsvpC_Err_Admis_Cntrl_Fail` (1) and
    `in_place_flag == true`. (Section 15.6.)
32. **Make-before-break ordering.** Reroute an established LSP. Expect the new LSP's mappings to
    be enabled (weight restored from `Failed_LSP_Weight`) strictly **before** the old LSP's label
    release is sent, and exactly `0` packets dropped by MPLS during the switch. (Section 15.9.)
33. **PLR switch to a bypass.** A four-node LSP with a configured bypass over the second hop: fail
    that hop. Expect the PLR's labelled-arrival path to choose operation PUSH (not SWAP), the
    rewritten top label to equal the incoming label the protected LSP recorded for the merge node,
    and the stack depth at the merge node to be exactly `2` on arrival and `1` after the bypass
    pops. (Section 22.3.)
34. **Failure weight propagation.** Fail an LSP that shares a FEC with a backup. Expect every FTN
    entry of the failed LSP to carry weight exactly `-2`, the backup to carry `-1`, and the next
    forwarded packet to take the backup. On recovery expect the original weights restored exactly.
    (Section 22.4.)

**Statistics and logs**

35. **Statistic name set.** Our implementation registers exactly the 16 LSP/flow object-statistic
    names of section 19.1 and exactly the 15 RSVP module-statistic names of section 19.3, spelled
    identically, and no others. Of the 16, exactly `15` are reachable with CR-LDP alone;
    `LSP.Setup Time (seconds)` appears only when the RSVP process is present (section 19.1).
36. **State counters.** After a refresh tick with 3 path states, 2 resv states and 0 blockade
    states, the three counters read exactly `3`, `2`, `0`. Before the first tick the path and resv
    counters read `0` and the blockade counter has no sample. (Section 19.3.)
37. **Log limits.** The MPLS configuration log stops after exactly `64` entries and the LSP
    signalling log after exactly `128`, unless the corresponding simulation attribute overrides
    them. The six RSVP handles stop at `25`, `25`, `25`, `25`, `50`, `50`. (Section 20.1.)

**Reference comparison (needs an `opnet.ref` capture)**

38. A five-node chain with one static E-LSP and a constant-bit-rate flow: compare
    `LSP.Traffic In (bits/sec)`, `LSP.Traffic Out (bits/sec)` and `LSP.Delay (seconds)` aggregated
    over 20 seeds. The delay is dominated by link and queueing delay, so the acceptance band is
    the one `sim/docs/validation.md` already defines for the IP chain scenario, plus the exact
    per-label 32-bit size overhead of test 8.
39. The same chain with CR-LDP instead: compare the number of LDP control packets per node over
    the run. With hellos at 20 s from 10 s to 250 s, keepalives disabled, and one LSP, each
    adjacency sees exactly `12` hellos, and the session exchange contributes exactly `2`
    Initializations and `2` KeepAlives per adjacency.
40. The same chain with RSVP-TE: compare `RSVP.Number of Path States` and
    `RSVP.Number of Resv States` at the end of the run (expect `1` and `1` per transit node for a
    single unidirectional LSP) and the total `RSVP.RSVP Control Traffic Sent (packets/sec)`
    integral against the refresh arithmetic of section 15.7.

**Added in the review wave (41 to 50), each pinning a defect the first implementation had**

41. **A torn-down LSP leaves nothing behind and carries nothing.** A three-node RSVP-TE chain with a 3 Mbit/s LSP and
    7.5 Mbit/s reservable per interface, torn down at the LSP's own end time. Run eleven refresh
    intervals past the teardown and expect, on **every** node: no path state, no resv state,
    `reserved == 0` on both interfaces, the LSP not active, the transit node's ILM entry for its
    allocated label empty and that label handed out again by the next allocation. Expect exactly
    one PathTear sent by the head end and one by the transit node, and the head end's own FTN
    binding for the LSP failed (weight -2, `lsp_status` false), so nothing is pushed into it.
    (Sections 15.8, 15.9, 22.4.)
42. **A repeated Resv changes nothing.** Establish the same LSP, then deliver the egress's Resv to
    the transit node a second time. Expect `RSVP.Number of Successful Requests` unchanged,
    `Number of Rejected Requests` 0, the interface's `reserved` unchanged, one resv state still
    holding the same label, exactly one more Resv sent upstream and no second label allocated.
    (Section 15.6.)
43. **A refreshed Path still names its sender.** On the same chain, after three refresh intervals,
    the transit node's path state still records the head end as its previous hop and the egress's
    still records the transit node. (Section 15.7.)
44. **A non-TE session is rejected, not folded in.** Deliver a Path whose session carries no LSP
    identifier to a node that already holds one LSP's state. Expect the node's "non-TE sessions
    ignored" counter to be exactly 1 and its single path state to be untouched. (Section 15.7.)
45. **The FTN is keyed per bound interface.** `ftn_build` with three bound interfaces installs
    three entries under three distinct names, each carrying its interface in the seventh field, in
    both label-space modes (all three in space 0 when global, one per space otherwise); the
    configured name with its unspecified interface is never a key; a binding with no bound
    interface installs nothing. (Sections 5.1, 5.3.)
46. **A route flap leaves the tables as it found them.** Bind a FEC with an allocated label,
    release it, and expect the label and the NHLFE slot to come back: ten bind/release cycles
    leave `nhlfe_count()` and the free lists exactly as they started. (Section 11.8.)
47. **The FEC binds to the longest-prefix match.** With an aggregate 10.0.0.0/8 through one
    interface and 10.0.5.0/24 through another, the FEC 10.0.5.0 marks the /24's hop, the /8 is
    untouched, and a bind naming an interface the matched route has no hop for is refused.
    (Section 11.7.)
48. **The LDP-bind marker is not part of a next hop's identity.** Install a route, mark its hop,
    then re-announce the identical route as every SPF run does. Expect the prefix to still have
    exactly one next hop, still marked, and one again after the mark is cleared and the route
    re-announced. (Section 11.7.)
49. **A failure and a recovery keep a run bit-identical.** The five-node determinism scenario with
    a node failure at 80 s and its recovery at 100 s, for both signalling protocols, over 1/2/4
    partitions and 1/4/8 threads: the digest — which includes each node's own LSP runtime record —
    is identical. (Sections 22.4, 24.3, 24.5.)
50. **`Message Id` does not depend on the partitioning.** The field carries the sender's own
    counter, and never the packet id. (Section 12.1.)

---

## 26. What could not be verified

Everything here is either an inference, a decoding whose correctness is not certain, or a fact that
needs the live simulator. Each item says what would settle it.

**Needs a live-OPNET run**

1. **Whether the `ldp_pdu` format's fixed 168 bits are counted in the simulated packet size.** No
   code writes `PDU Length` or `Message Length`, and unlike RSVP the LDP senders never call
   `op_pk_total_size_set`. Settle it by sending one Hello in the VM and reading the packet size from
   an ODB trace or a link throughput statistic. Acceptance test 21 depends on the answer.
   (Section 12.1.)
2. **Whether any targeted-hello discovery child is created with the shipped configuration.** The
   14.5 attribute tree has `Targeted Hellos` as an Enabled/Disabled toggle while the code iterates
   it as a compound with `Target LSR Name` and `Hello Mode` rows (section 18.4). Settle it by
   enabling targeted hellos in the GUI and counting `mpls_discovery_mgr` children. The defaults of
   `Target LSR Name` and `Hello Mode` are unknown for the same reason.
3. **Which simulation attribute backs `rsvp_sim_efficiency`, and its default** (section 15.10).
   Settle it by listing the simulation attributes of a scenario containing an RSVP node.
4. **Which simulation attribute backs `mpls_support_lsp_routing_mode_get`, and its default**
   (section 16.3). The function exists and is exported but is called from nothing in the files
   read.
5. **The defaults of the LSP path object's own attributes** (section 18.6). A path object's
   attribute definitions are not in any `.pr.m` in the extracted library; they live in the LSP
   object's own model definition. Settle it by creating an MPLS LSP in the GUI and reading the
   attribute dialog, or by dumping the object's definition file.

**Inference from an absence**

6. **`MplsT_Label_Stack_Entry.selector` is the RFC 3032 S bit.** Nothing writes it; the
   identification is by elimination (section 4.4).
7. **Label retention and control mode** (section 23 item 14). The statement that ordered control
    is implicit in CR-LDP and independent control in topology LDP is our reading of the two code
    paths, not something either file says.
8. **The consequence of `allocate_static` for a large configured label** (section 4.2): that it
    both pads the ILM with null entries and advances `next_available_max_label` once per recursion
    step. The recursion is plain in the code; the consequence for the first subsequent dynamic
    label was not tested.
9. **Whether the `IpT_Address_Range` width of a configured FEC is used anywhere**
    (section 5.1). `mpls_fec_compute` uses only the base address; no other reader was found, but
    the MPLS VPN and traffic-mapping code was not read exhaustively.
10. **Whether a link hello's `LDP Identifier` field is really left unset** (section 8.3). The
    discovery child passes a null local identifier for the broadcast case and
    `mpls_support_ldp_packet_create` only sets the field when one is given; the receiver, however,
    reads that field unconditionally. Either the field is set elsewhere or link-hello processing
    relies on uninitialised data. This is important enough that an implementer should test it in
    the VM before copying either reading.
11. **The ingress fast-reroute bit test** (section 22.2 step 4): the ingress tests
    `RSVPC_LABEL_RECORDING_DESIRED` where the transit nodes test
    `RSVPC_LOCAL_PROTECTION_DESIRED`. Read as written this looks like a bug. We reproduce it, but
    a reference run that enables label recording without local protection would confirm the
    behaviour. Note that `rsvp_fast_reroute_flags_in_session_set` always sets `LOCAL_PROTECTION_DESIRED`,
    `LABEL_RECORDING_DESIRED` and `BANDWIDTH_PROTECTION_DESIRED` **together** (section 22.2), so
    the difference is unobservable with the shipped configuration — which is presumably why it
    survived. The same function also reads `Protection Scheme` and
    `Many-to-one Backup Scheme` only when the session has an LSP identifier but tests them
    unconditionally afterwards, so a session without one tests uninitialised values; that path is
    unreachable for RSVP-TE, and our port should initialise both to `None` / `NA` and say so.

**Decoding uncertainty in the binary model files**

12. **The non-string records in the `.pr.m` attribute trees.** The tokenizer recovers names, symbol
    lists, defaults, units, descriptions and CLI mappings as length-prefixed strings, and the
    doubles for the numeric defaults. The interleaved fixed-width records (attribute kind, flags,
    range limits, symbol-map arity) were not decoded. Consequences: where an attribute's default is
    given in this document as a **string** it is the string stored in the file and is reliable;
    where it is given as a number it was decoded as an IEEE-754 double and is reliable; but the
    **ranges** quoted in descriptions (for example "Range is 30 to 600 seconds") come from the
    description text, not from a decoded range record, and a few attributes whose default is a
    symbol with a hidden integer value (notably `Maximum Bandwidth Per Flow`'s `-1`, shown as
    `Maximum Reservable Bandwidth`) are reported as the symbol rather than the stored number.
13. **The 48-bit size of the `LDP Identifier` field** in `ldp_pdu` (section 12.1) is what the
    format stores, but the structure it carries is a 256-byte name plus an integer, so the declared
    size is a modelling choice rather than a layout. The same applies to every structure field in
    both formats.
14. **Statistic registration sites were enumerated by their name strings**, not by reading every
    writer. The "written when" column of section 19.1 is therefore reliable for the ingress/egress
    distinction (which comes from the push/pop code read in full) but not exhaustive for
    `LSP.Utilization`, `Flows.Flow Utilization` and `Flows.Throughput (bits/sec)`, whose writers
    were not read.

**Not examined at all**

15. **BGP/MPLS VPNs.** `mpls_mgr_vpn_packet_process`, `mpls_mgr_pkt_forward_at_egress_pe`,
    `mpls_support_ilm_build_for_vpn_*`, `rsvp_vrf_table_update` and the whole
    `MplsT_Vpn_Stat_Info` statistics group were read only far enough to know where they attach to
    the forwarding path (sections 3.3, 3.4). A VPN specification is a separate document.
16. **MPLS over ATM and Frame Relay.** The ATM and Frame-Relay label-range objects
    (`RsvpT_ATM_label`, `RsvpT_FR_label`) and the corresponding LDP session-parameter TLVs are
    declared but unused in the files read; the layer-2 MPLS support (`MplsC_LSP_SIGNALING_*`,
    "MPLS Layer-2 support" comments) was not followed.
17. **6PE.** The `MPLSC_IPV6_LABEL` bottom-label push (section 3.4) is documented here because it
    is on the push path, but nothing else about IPv6 over MPLS was examined.
18. **`mpls_config`'s own process model.** The utility node's attributes are documented
    (section 18.1) but its process model was not read, so how it parses the FEC specifications, the
    traffic-trunk profiles and the EXP maps, and how the per-node MPLS processes find them, is not
    specified here. `mpls_config.pr.m` has no generated C in the extracted library.
19. **`ip_te_support`.** The bandwidth reserve/free primitives both signalling protocols depend on
    (sections 10.6, 15.6) live there and were not read; section 24.2 item 4 therefore names the
    interface without pinning its arithmetic.
20. **The DiffServ-TE class-type machinery.** `dm_mpls_te_diffserv.h` and the `DiffServ TE
    Parameters` attribute subtree exist; nothing in the data path reads them in the files examined.
21. **Flow Analysis.** Several attribute descriptions refer to what Flow Analysis optimises; that
    is a separate static-analysis tool, not part of the discrete-event model, and is out of scope.

**Resolved during the fact-check pass and kept here only as a pointer**

22. **(resolved)** The octet order of the integer in a FEC name, the first-hello timing, the
    `mpls_ldp_topo` stream swap, the `Maximum Reservable BW` warning and the token-bucket arithmetic
    were all open in the first draft and have since been read out of the sources; see sections 5.1,
    8.2, 11.2, 15.6 and 5.2. The four corresponding items were removed from the lists above for the
    same reason, which is why this list is shorter than the author's own count of 26.

23. **(resolved)** Both the executive slot and the forced/unforced flag are decodable. The `.pr.m`
    state record stores the enter executive first and the exit executive second (pinned by
    `mpls_mgr`, where only the enter-executive reading of `pre_init_wait` makes the two zero-delay
    self interrupts work), so the "enter executive" columns are reliable. The flag is written
    literally in the generated process code as `FSM_STATE_ENTER_FORCED*` or
    `FSM_STATE_ENTER_UNFORCED*`, one per state, and every "kind" column above is now read from
    there rather than inferred. It changed one answer: `mpls_discovery_mgr` has **no** forced state
    at all (section 8.2), where the first draft inferred that `init` was forced; the other six
    models each have exactly one forced state and it is the one their table names.


---

## 27. Implementation notes (wave 4, the `mpls` module)

What the implementation had to decide where this document is silent, and what it substituted
where a dependency does not exist yet. The module's own documentation
([`mpls.md`](mpls.md)) carries the same list as its open items; it is repeated here so that the
contract and the code do not drift apart.

1. **The three structure fields of `ldp_pdu` and the two of `rsvp` carry an encoded key/value
   string, not a pointer.** The reference model stores a C structure pointer in the field
   (section 12.1, 14.1). Our port must not: CONTRACT.md forbids a pointer value from influencing
   a result, and a packet may cross a partition. The field's declared **size** still comes from
   the per-message constant tables of 12.5 and 14.4, so the encoding is invisible to the
   simulated bit count and to every size assertion in section 25.
2. **`Message Type` and `LDP Identifier` keep their declared widths and gain a carrier each.**
   The format declares seven bits for a message type whose codes run to 0x0404 and 48 bits for an
   identifier that is a 256-byte name plus an integer (section 26.13). Both are size declarations
   rather than layouts, so our port keeps the declared widths and carries the full values in two
   pseudo fields that add nothing to the packet size.
3. **LDP speaks on streams, not through TPAL.** Section 1.3 has the LDP children talking to the
   transport-adaptation layer, which owns the UDP and TCP connections on port 646. Our port sends
   every PDU with an ordinary stream send towards the peer's LDP module and receives every PDU as
   an ordinary stream interrupt; the adjacency's interface is the handle that picks the
   connection, which is what `adj.session_ici_ptr` picks in the reference. The protocol's shape
   is unchanged and no transport delay, flow control or connection failure is modelled. The
   passive side's "TPAL reports the session established, then the Initialization arrives" split
   is reproduced with a zero-delay self interrupt, so the message counts and the order in which
   the two sides reach `operational` (section 9.2) are the reference's.
4. **The TE bandwidth counter lives in the `mpls` module.** Section 24.2 item 4 puts it in `ip`
   because `ip_dispatch` also reads the available bandwidth. Until a caller in `ip` needs it,
   `netlab::mpls::TeResources` is the whole of it: a scalar per interface plus the two configured
   limits of section 15.6, with the resolver of `ip_te_rsvp_max_reservable_bw_get`.
5. **The CSPF graph lives in the `mpls` module.** Section 16.3 reads it out of the OSPF process's
   registry record, and section 24.6 says the wave order forces OSPF first. There is no `ospf`
   module yet, so `netlab::mpls::CspfGraph` owns it, and a node whose graph is empty behaves
   exactly like the node with neither OSPF nor IS-IS that section 16.3 describes.
6. **`op_stat_obj_reg` now exists.** Section 24.4 calls it the one blocking gap. It is
   implemented in the process module: a statistic registered against a topology object carries
   its samples under that object's hierarchical name instead of the registering module's, which
   is what the sixteen LSP and flow statistics of section 19.1 need.
7. **The LSP path object is the `mpls` module's, not `netmodel`'s.** Section 24.3 lists what
   `netmodel` must gain. `netlab::mpls::PathList` provides it — the ordered hop list, the
   attribute block, the two association queries, the scenario-wide list and the per-path mutable
   state — with a stable identifier per path. A scenario that wants per-LSP statistics gives the
   path a real topology object id, which is the guard section 19.1 describes.
8. **Fast reroute is modelled at the data plane only.** The point of local repair, the bypass
   NHLFE and the label rewrite of section 22.3 are implemented and tested;
   `rsvp_handle_local_protection_request` (walking the record-route object, picking a configured
   bypass, checking its bandwidth and its egress's label space) is not, so a bypass must be
   configured onto the NHLFE rather than discovered. The six log messages its failed checks write
   exist and are tested. The merge node's expected label is therefore configuration (section 22.3).
9. **The shared path list is read-only during a run, and each node keeps its own LSP record.**
   Section 24.3 states the rule and the fields. It is the one place where our port deliberately
   does *not* copy the reference's data layout: the reference writes `lsp_active`, `fail_time`,
   `estab_start_time`, the retry cursor and the recorded label into the shared path object, which
   is safe only because it is single-threaded.
10. **Only RSVP-TE sessions are modelled.** A Path whose session carries no LSP identifier is
    counted and dropped at the entry point (section 15.7), because the application interface of
    section 13.4 that would create such a session does not exist and every state in this module is
    keyed by the session and its LSP name. The two Resv refresh sends of 15.7 part C belong with
    that interface and are not implemented either.
11. **The ip module owns the interface-table sentinels.** `kIfaceNull0` (-10) and `kIfaceLdpBind`
    (-30) are declared once, in `ip`, because `ip` is what writes them onto a next hop
    (sections 3.5, 11.7). The LDP-bind marker is excluded from `NextHop`'s equality through the
    parked physical index, so marking a hop cannot make the next IGP refresh append a duplicate.
12. **`packet::Record::bytes_size`** was added so the shim depth (read on every forwarded packet,
    twice on a swap) and `ip::dgram_get` can take a `bytes` field's length without copying the
    field. The push path builds its stack in place for the same reason.
