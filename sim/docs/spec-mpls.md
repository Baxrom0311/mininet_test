# spec-mpls — OPNET Modeler 14.5 MPLS with LDP and RSVP-TE

Behaviour specification for a future NetLab `mpls` module (MPLS forwarding plane, LDP, CR-LDP and
RSVP-TE signalling), written from a study of the real OPNET 14.5 standard model library installed
read-only on this machine (`/home/user/opnet_std/std/`). Everything below is a paraphrase in our
own words; no OPNET text, code or model file is reproduced. Names of states, attributes,
statistics, ICI fields, packet fields, constants and log messages are kept verbatim because our
implementation must expose the same names.

The reader is assumed to be an engineer implementing this on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

## Honesty convention

Every claim carries one of:

- **VERIFIED** — read directly out of the named file; the tag says which file and what was seen.
- **UNVERIFIED** — inferred, or read from a representation whose decoding is not certain. Every
  such claim is also listed in section 26.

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
2. On a **pop** the popped entry's TTL is captured *before* its own decrement, and that captured
   value is written either into the IP header (stack became empty) or into the new top entry, which
   is then decremented again. A pop therefore consumes **two** label-TTL decrements when labels
   remain below and one when the stack empties. Section 23 records this as a deviation.
3. On a **swap** only the top entry's TTL is decremented; the IP TTL is untouched.
4. The IP TTL is restored from the label only on the pop that empties the stack.
5. The drop test is `<= 0`, not `== 0`, and it is applied to both the IP TTL and the top label TTL
   after the operation.

### 3.5 Forwarding onto the outgoing interface

VERIFIED `[mgr.c]`, `mpls_mgr_forward_packet_on_interface`:

- Outgoing interface index `IPC_INTF_TBL_INDEX_NULL0` means discard with reason
  `"Null0 next hop"`.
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
strictly increasing while the freed list is empty, and freed labels are reused LIFO (popped from
the head of the freed list). VERIFIED `[lib.c]`.

`allocate_static(L)`, used for configured static labels, increments `next_available_max_label` on
every call and, if `L` is beyond the current end of the ILM vector, appends a *null* placeholder
entry and recurses until the vector is long enough. UNVERIFIED consequence: configuring a large
static label both pads the ILM with null entries and pushes `next_available_max_label` up by one
per recursion step, so the first dynamic label after static configuration is not simply
`max(static) + 1`. Listed in section 26.

### 4.3 NHLFE selection: load balancing

VERIFIED `[lib.c]`. Two selectors exist; both take the NHLFE-info list of one FEC or label.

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

Two consequences for our port: the weights of the primary LSPs of one FEC are a probability split
expected to sum to 1.0, not a ratio; and a failed LSP (weight -2) is skipped by both loops, so
traffic falls to the backup. The single uniform draw per packet is a determinism hazard —
section 24 says which RNG stream it must come from.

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

UNVERIFIED: the exact bucket arithmetic of `mpls_support_traffic_conformance_check` — the function
body was not read in this pass. Listed in section 26.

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

VERIFIED `[lib.c]`, `mpls_support_new_ftn_add`: when the node uses a **global** label space exactly
one FTN mapping is built for the whole node, with incoming interface 0 and a comment stating that
the incoming interface is irrelevant in that case; otherwise one mapping is built per active
interface. That is the only place in the files read where the global/per-interface label-space
choice changes behaviour.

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
            end the simulation with a fatal configuration error:
              "Node '<node>' did not find its name in passing LSP '<lsp>'",
              "Please Check Static MPLS Configuration"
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
| 0 | `init1` | unforced | while fewer than `MPLSC_LOWER_LAYER_INIT_INTRPT_COUNT` = **6** lower-layer-init interrupts have been seen, schedule another self interrupt at delay `0.0` with code `MPLSC_LOWER_LAYER_INIT_WAIT` = -1 and count it (error-exit if the event cannot be scheduled); once the sixth has passed, register LDP in the process registry (once). Then initialise the memory handles, register the record-route callback for the `ldp_pdu` format (once), and **disable** both `OPC_INTRPT_FAIL` and `OPC_INTRPT_RECOVER` |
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

UNVERIFIED but observed `[ldpmgr.c]`: the error text emitted when the CSPF-graph lookup fails names
the MPLS manager rather than OSPF — a message/condition mismatch in OPNET. Our port should emit a
message that names the process it actually looked for. Also note the hard dependency: **CR-LDP with
CSPF requires OSPF on the node**; there is no IS-IS branch in this file.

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
**string comparison of the two TPAL node names**. If the peer's name sorts strictly after ours we
are *passive*, otherwise we are *active*. (The comment in the file says this ought to be based on
IP addresses.) Section 23 records the deviation from RFC 5036, which compares transport addresses
numerically.

```
role(peer_name) = (strcmp(peer_name, my_name) > 0) ? Passive : Active
```

Note the tie case: identical names give `Active` for both, which cannot occur with unique node
names.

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
    if it is exactly 0.0: force it to -1.0                 # a zero would stall the simulation
    sess_keepalive_interval  = row."Session Configuration"[0]."Keepalive Interval"
    if it is exactly 0.0: force it to -1.0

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
exact zero, the discovery values for anything non-positive.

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
| `init` | `open` | default (forced) | — |
| `open` | `wait` | `ESTAB` (`session_status == TpalC_Session_Estab`) | — (the `open` exit executive first reads the session status and schedules a self interrupt now with code `Send_Hello_Message` = -1) |
| `wait` | `wait` | `HELLO_SEND` | `mpls_discovery_mgr_hello_send ()` |
| `wait` | `wait` | default | — |

`HELLO_SEND` is `self interrupt with code Send_Hello_Message (-1)`. VERIFIED `[disc.c]`.

Note the `init` enter executive schedules an interrupt at `now + hello_start_time` but the
`init -> open` transition is a *forced* default, so the process reaches `open` immediately and that
scheduled interrupt is consumed later in `open`. The first hello therefore goes out when TPAL
reports the session established, not at `hello_start_time`. UNVERIFIED consequence (it depends on
when TPAL answers); listed in section 26.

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
operational. The **passive side reaches `operational` one message earlier than the active side**
(it is driven to `openrec` by the Initialization it received, and to `operational` by the active
side's KeepAlive). VERIFIED `[sess.c]`.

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
| 4 | `init` | forced | learn module/node id and node name, get a reference to the IP module data, read the start parameters |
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
    if this node is the ingress LER and lsp_end_time >= now:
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
`in_strm = strm_to_tpal` and `out_strm = strm_from_tpal` — i.e. **the two stream indices are
swapped** relative to how the discovery and session children are given them. The child then uses
its own `strm_to_tpal` state variable for sending, so our port must check which of the two it
actually means rather than trusting the field names. Listed in section 26.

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
        look the FEC's address up in the real IP forwarding table
        find the next hop whose interface index equals local_adj.iface_index
        if found:
            next_hop.port_info.intf_tbl_index = IPC_INTF_TBL_INDEX_LDP_BIND
            next_hop.port_info.output_info.intf_name = the FEC string
    free the FEC copy
```

**This is the hand-off to the data plane.** Marking the IP next hop with
`IPC_INTF_TBL_INDEX_LDP_BIND` and parking the FEC name in the next hop's interface-name slot is
exactly how IP later knows to invoke MPLS and what to put in the ICI's `mpls_fec_name` field
(section 3.3). Our port needs the same two fields on an IP next hop. Note also, VERIFIED
`[ldptopo.c]`: the marking is **not** done when the label is null, so a penultimate-hop FEC keeps
plain IP forwarding.

### 11.8 Messages topology LDP does not implement

VERIFIED `[ldptopo.c]`, the comment in `mpls_ldp_topo_packet_process`: Label Withdraw and the other
LDP messages are deliberately not modelled, because the redistribution interrupt from the IP
forwarding table already tells LDP about every change; the consequence stated in the file is that
**the model's LDP converges faster than real LDP** and the time LDP would need to adapt to a routing
change is not modelled. Our implementation must document the same limitation. Section 23.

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
| 6 | `Message Id` | floating point | 64 | set to the packet's own simulation packet id |
| 7 | `Mandatory Parameters` | structure | 0 | size set per message by the sender (table below) |
| 8 | `LDP Type` | integer | 0 | `MPLSC_LDP_TYPE_LDP` = 1 or `MPLSC_LDP_TYPE_CR_LDP` = 2 |
| 9 | `Optional Parameters` | structure | 0 | size set per message by the sender |
| 10 | `prev_hop` | structure | 0 | present in the format; never written by any code read |

Fixed overhead of the format: `16 + 16 + 48 + 1 + 7 + 16 + 64` = **168 bits = 21 bytes**, plus
whatever the sender gives the three structure fields.

VERIFIED `[sup.c]`, `mpls_support_ldp_packet_create`: on every PDU the creator installs the session
ICI, creates the `ldp_pdu`, optionally sets `LDP Identifier`, sets `Message Id` to the packet id
cast to double, sets `Message Type`, sets `LDP Type`, and (only for a Label Request) sets the
record-route encapsulation flag.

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
of such pairs.

---

*Sections 6 to 20 and 22 to 26 are still being written; see this file's revision history.*
