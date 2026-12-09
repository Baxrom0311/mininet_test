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
