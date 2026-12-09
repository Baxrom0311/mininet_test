# udp module (netlab::udp) — what is implemented and where

Library `netlab_udp`. Depends on `core`, `kernel`, `packet`, `netaddr`, `process`.
The behaviour this module reproduces is specified in `spec-udp-apps.md` sections 4, 5 and 5.8;
that file is the contract, this one is the map from it to the code.

## Layout

| File | Contents |
|---|---|
| `include/netlab/udp/constants.hpp` | `UDPC_*`, `TPALC_*`, the special ports, the process-model and `protocol` names |
| `include/netlab/udp/inet_address.hpp` | `InetAddress`: an IPv4 or IPv6 address or "invalid", as a value |
| `include/netlab/udp/formats.hpp` | `udp_dgram_v2`, the TPAL wrapper, and the ten ICI formats |
| `include/netlab/udp/udp.hpp` | `UdpProcess` — the FSM `rip_udp_v3` and its port table |
| `include/netlab/udp/tpal.hpp` | `TpalRoot` (`tpal_v3`), `TpalIntfUdp` (`tpal_intf_udp_v3`), `TpalGlobals`, `register_udp`, and the application-facing calls of section 5.8 |

Tests mirror the spec's acceptance tests: `test_udp_bind` (1), `test_udp_send` (2, 3, 5),
`test_udp_arrive` (4), `test_tpal` and `test_tpal_mcast` (7, 8), `test_e2e` (8, 9),
`test_determinism` (6), `test_formats` (sizes and the address type).

## Deliberate deviations, and why

Each one is argued in the spec at the place it applies; collected here so a reviewer can find
them quickly.

1. **Session handles are integers, not pointers.** The reference puts a C session pointer in the
   ICI's `Session ID`. We put `(transport module objid << 32) | counter`. The determinism rule
   forbids pointer-derived ids in anything that affects results, and the handle doubles as the
   routing key for a later send or close.
2. **Addresses are values and ICI address fields are text.** The reference passes
   `InetT_Address*` and frees it on the receiving side. `InetAddress` is a value type; an "inet"
   ICI field holds the canonical text form (`""` = invalid), a v4 ICI field the IPv4 integer with
   -16843010 for invalid. No ownership rules leak into the interface, and the ip module can read
   the fields without sharing our types.
3. **The service registry and address map are ordered, not chronological.** The reference walks a
   list in registration order. Ours is keyed by (owning tpal module objid, per-module counter), so
   the order cannot depend on which partition initialised first. For a model where each node
   registers once at init the two orders agree.
4. **Event classification by (interrupt type, source).** The reference's UDP interface splits on
   the invocation mode and relies on `op_intrpt_port_register` taking over the transport's stream;
   that KP is not implemented in `netlab::process`, and the mode split does not survive reading
   (spec 5.2). The TPAL root forwards a stream interrupt from a transport module to that
   transport's interface child instead (state `xport`).
5. **One ICI object per long-lived role, as in the reference.** `UdpProcess` keeps its
   `inet_encap_req` and the two application ICIs and rewrites them per datagram, because the stale
   fields that leaves behind are observable (spec 4.4 step 5 and acceptance test 5). TPAL's
   per-session indication ICI is rebuilt from the session record instead, which cannot differ: all
   of its fields are written on every use.

## What this module needs from `ip`

Spec section 5.8.5. In short: the `ip_encap` process registers `protocol = "ip_encap"`,
`node objid`, `module objid` and `primary address` in the process registry, takes a
`udp_dgram_v2` with an `inet_encap_req` ICI downwards and hands datagrams up with an
`inet_encap_ind` ICI. Until it exists, a node may state its address as the node attribute
`Primary IP Address`, and the tests drive UDP through a stand-in in `tests/harness.*` that only
carries datagrams between two nodes with a propagation and a transmission delay.

## Known gaps

- No TCP interface child (`tpal_intf_tcp_v3`): `TpalRoot` knows the protocol name and will create
  the child once the tcp module provides the model, and the service registry already accepts `tcp`
  registrations (they are dropped with a log entry while no tcp module is attached).
- TPAL's broadcast send puts one copy on the limited broadcast address rather than one per
  interface subnet broadcast, and "is this node multicast enabled" is the node toggle
  `Multicast Mode` (default on) rather than a walk over IP's interface table. Both wait on `ip`.
- `tpal_intf_rsvp`, the DDP transport and the LAN (`llm`) bookkeeping of CREATE_PORT are out of
  scope for this wave; the places they hook into are marked in the code.
