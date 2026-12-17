# Module `arp` (library `netlab_arp`, namespace `netlab::arp`)

ARP as a process model on `netlab::process`: the FSM is a data table, every side effect goes
through the `op_*` KP layer, and the model is discovered and wired exactly the way the reference
`ip_arp_v4` is. The behaviour contract is `sim/docs/spec-ethernet-arp.md` section 13 (plus
sections 3.3 and 4 for the packet and ICI formats); this file documents what the module *offers*
and the decisions a reader needs in order to build on it.

## Public headers

| Header | Contents |
|---|---|
| `netlab/arp/constants.hpp` | the model's numeric vocabulary: protocol numbers, opcodes, the MAC and IP address sentinels, sub-interface indices, `EntryState`, the six attribute defaults, the two sim-attribute names |
| `netlab/arp/formats.hpp` | `register_arp_formats()` and the four ICI template constructors; the field- and attribute-name constants |
| `netlab/arp/codec.hpp` | `to_wire` / `from_wire` between an `arp_v2` packet and `netaddr::ArpPacket`, and the integer <-> `MacAddress` mapping |
| `netlab/arp/interface.hpp` | `Interface` / `Subinterface` / `IpInterfaceTable` (what IP owns and ARP reads), `AddressTable` (the network-wide table of the efficiency mode), and the two binding helpers |
| `netlab/arp/cache.hpp` | `ArpCache`, `CacheEntry`, `CacheConfig`, `QueuedPacket`, `to_int_seconds` |
| `netlab/arp/ip_arp_v4.hpp` | the `IpArpV4` process model and `ArpCounters` |
| `netlab/arp/models.hpp` | `register_arp(Network&)`: formats + model in one call |

## How the pieces fit

```
ip (ip_dispatch)  --stream + ip_arp_req_v4 ICI-->  arp (ip_arp_v4)  --stream + ip_mac_req ICI, forced-->  mac
                  <--stream + ip_arp_ind_v4 ICI--                   <--stream + eth_mac_ind ICI--
```

* `IpArpV4` finds its neighbours through the process registry, never by fixed stream numbers:
  the single `protocol = "ip"` process of its node for the interface table, and - restricted to
  its own stream neighbours - a `protocol = "mac"` process, else a `mac_if = "TRUE"` interface
  process with a MAC behind it, else a `protocol = "bridge"` + `location = "mac_if"` process.
  It publishes `protocol = "arp"` and `location = "mac_if"` itself - exactly the two attributes
  the reference model publishes, and nothing else.
* The interface it serves is the one whose `port_num` equals IP's outgoing stream index towards
  it, which is how one ARP per interface works in a router. A `shutdown` interface is skipped, so
  its ARP never becomes operational: it answers no request, resolves nothing, ages nothing and
  claims none of its addresses (spec section 13.3).
* ARP writes its MAC address and the lower-layer type back into the interface record in **both**
  modes, exactly as the reference model does, so IP can read them. The one exception is a group
  (aggregate) interface in efficiency mode, where the reference skips the whole registration.
* ARP keeps the **index** of its interface in `IpInterfaceTable::interfaces`, never the address
  of a vector element, so the owner of the table may append to it during a run. It must not
  erase, insert before or reorder interfaces once the run has started (spec section 13.9).

## Boundaries with the modules of the other waves

`ip` and `ethernet` do not exist yet, so this module **defines** the two interfaces they will
meet and the tests supply minimal stand-ins (`sim/modules/arp/tests/arpnet.hpp`):

1. **The interface table.** `IpInterfaceTable` is the structure the `ip` module will own; it is
   published as the registry pointer attribute `module data` of the IP process, which is what
   the reference model does (`IpT_Rte_Module_Data*`), together with the type tag
   `module data kind = "netlab::arp::IpInterfaceTable/1"`. Without that tag the handle is never
   cast: an `ip` process that publishes its own module-data record under the same key ends the
   simulation with a diagnostic instead of being dereferenced. `publish_ip_module_data()`
   registers and publishes both; `ip_module_data()` verifies the tag and reads the pointer back. When `ip` lands, its own interface record
   either *is* this structure or offers a view of it - the field set is deliberately the subset
   ARP reads (addresses primary and secondary, sub-interfaces with their VIDs, the shutdown and
   group flags, the two lower-layer fields ARP writes).
2. **The ICIs.** `ip_arp_req_v4`, `ip_arp_ind_v4`, `ip_mac_req` and `eth_mac_ind` are registered
   here, idempotently, so `ip` and `ethernet` may register the same formats without conflict.
   One adaptation: the reference `next_addr` is a pointer to an `InetT_Address`, ours is three
   value fields (`next_addr family`, `next_addr`, `next_addr v6`); see spec section 13.8.

## The efficiency mode and its table

`ARP Sim Efficiency` defaults to Enabled, which means **no ARP frame is ever built**: every ARP
registers its interface's addresses in a network-wide table during initialisation and resolution
becomes a lookup, with an unresolvable next hop destroyed and one log line written for it (the
reference writes the same fact to its address-error log). Only a (sub-)interface on which IPv4 is
active and which is not unnumbered is registered, and every record carries the sub-interface
index the address belongs to. The reference implementation reaches that table through a
model-wide function; we hold one `AddressTable` per network, bound through the sim attribute
`ARP Lower Layer Address Table` plus its type tag `ARP Lower Layer Address Table Type` (the
handle is an opaque number that never takes part in a result). The caller owns the table and
keeps it alive for the run; if the mode is on and no table is bound, ARP says so once in the log
instead of blackholing the run in silence.

Determinism of that table: entries live in an ordered map and are only ever looked up by key,
never iterated for a result. Registrations all happen at time 0 and may run concurrently in a
partitioned run, so a conflict (two interfaces claiming one address) is settled by keeping the
registration with the smaller `(node, module)` pair rather than by arrival order; the kept record
is marked `contested` either way round and the clash is reported on the first lookup, as the
reference reports it.

**The mode needs `NetworkConfig::end_lookahead == 0`** and ends the simulation when it does not
get it. The table is written at time 0 outside the event order and read on the datagram path;
with a run-ahead one partition can reach its first datagram before another has registered, and
the frames on the medium would depend on the thread count. The cache mode keeps no shared state
and is bit-identical for any lookahead (`test_determinism.cpp`). Lifting the restriction needs a
kernel-level "every partition has finished time 0" barrier.

## Determinism

* The cache is a `std::vector` in insertion order and every scan is a forward scan, so which
  entry a lookup finds and which one a replacement evicts never depends on hashing, pointer
  values or thread scheduling.
* ARP draws no random numbers at all: no backoff, no jitter, no distribution. A test asserts
  that changing the seed changes nothing.
* `test_determinism.cpp` runs one scenario that exercises retries, the give-up, queue overflow,
  replacement and expiry over 1/2/3/4 partitions and 1/2/4/8 threads and compares the frames on
  the medium, the indications delivered to IP, the final caches, every counter **and** the
  kernel's own execution-trace hash. One case repeats that comparison with
  `NetworkConfig::end_lookahead` set to the scenario's smallest cross-partition stream delay and
  to 1 ms, which is the setting that would expose shared state outside the event order.
* One sensitivity is worth knowing: a packet that arrives in the same instant as an ageing sweep
  produces two requests instead of one, because the kernel orders simultaneous events by source
  module rather than by scheduling order. It is deterministic and partition-independent, but it
  differs from the reference simulator's FIFO order - spec item 49.

## Statistics

None. The reference model registers no statistic, local or global, and neither does this module.
`ArpCounters` exists for tests and tracing only; anything that looks like "ARP traffic" in a
results comparison is measured by the MAC below. The two trace labels are `arp` and `arp_timer`.

## Not here

Proxy ARP, gratuitous ARP and duplicate-address detection are **not** part of OPNET 14.5's
`ip_arp_v4` - verified against the installed sources - so implementing them would break 1:1
parity. IPv6 Neighbour Discovery is a separate child process model (`ipv6_nd`) and belongs to the
IPv6 wave; this module keeps its three hand-off points (an IPv6 next hop, an ICMPv6 datagram from
below, the node failure/recovery interrupt) and destroys the traffic while no child model is
registered. See spec section 13.7.

## Tests

A note on the attributes: a `Timer Granularity` that is not greater than zero (and a negative or
non-finite value of any of the other five `ARP Parameters`) ends the simulation with a
diagnostic. The reference model would spin on such a value for ever, and a hang is not a
simulation result (spec section 15 item 24).

`test_formats` (formats and ICI templates), `test_codec` (netaddr bridge, RFC 826 vectors),
`test_cache` (the cache alone, no kernel), `test_resolution` (round trip and timing),
`test_timers` (sweep phase, retries, expiry), `test_vlan` (sub-interfaces), `test_efficiency`
(the default mode), `test_acceptance` (FSM table, attributes, the three lower-layer shapes, the
fatal paths, the IPv6 hand-off), `test_determinism`.

## ICI formats this module declares that another module declares differently

Found on 2026-12-17 by `netlab_format_agreement_tests`, which registers every module's formats
into its own registry and compares every name that more than one module declares. Each of these is
a defect: a format is found by name, so where two declarations disagree, the module that registers
second writes fields the registered format does not have, `set_*` returns an error the call site
discards, and the reader reads a field that was never set. Nothing distinguishes a value lost that
way from one never written. The test pins the list by name so that it can only shrink.

**Nothing is left on this list.** `ip_arp_req_v4` was the last of it, and it was fixed on
2026-12-17 by `ip` adopting this module's declaration — the reverse of what this section said for
most of that day. The correction and the measurement are below.

### `ip_arp_req_v4`, fixed 2026-12-17 — and a correction

> **CORRECTED.** This section said "here `ip` is the faithful one and this module is not", on the
> grounds that the reference declares one `structure` attribute and this module declares three flat
> ones. The shape argument was right and the conclusion was wrong. Reading the reference's own code
> settled it: `ip_arp_v4.pr.c` takes `next_addr` with `op_ici_attr_get_ptr` into an
> `InetT_Address*`, then reads **the family**, and then **either the IPv6 address or the IPv4 one** —
> the same three pieces this module declares. `include/ip_addr_v4.h` confirms the structure:
> `unsigned char addr_family` plus a union of an IPv4 address or a **pointer** to an IPv6 one. A
> pointer value must not influence results here (`sim/CONTRACT.md`), so carrying the IPv6 address
> inline is not a shortfall but the correct reimplementation, and `sim/docs/spec-ethernet-arp.md`
> section 13.8 had recorded exactly that all along. **This module's declaration was the complete
> one; `ip`'s single integer carried no family and no IPv6 address.**

Neither module could read what the other wrote, in either registration order, because the one name
they shared was declared with a different *kind*: `uint_` here, `int_` in `ip`. Measured on the
development build (`bmerged`, Debug, ASan/UBSan):

```
before, ip  first: fields=4  ip's set_int("next_addr") -> ok        arp reads family=MISSING v4=MISSING
before, arp first: fields=6  ip's set_int("next_addr") -> REFUSED   arp reads family=ok      v4=ok (nothing written)
after,  either:    fields=6  ip writes family -> ok, addr -> ok     arp reads family=4       v4=192.168.0.1
```

Both orders ended in `fatal("the ip ICI carries no next-hop address")`. That is the whole content of
"`arp` cannot run next to the real `ip` module": not a lost attribute, but a handoff that could not
happen at all.

`ip` now declares the same six attributes and writes `next_addr family` and `next_addr` at its two
`ip_arp_req_v4` sites (`ip/src/forwarding.cpp`, `ip/src/output_iface.cpp`); it is IPv4-only, so the
family is always v4 and `next_addr v6` stays unset. `multicast` needed no change — it calls
`ip::register_formats`.

The family values stay **4 and 6**, not the reference's enum (`InetC_Addr_Family_v4` = 0, `_v6` = 1,
`_Invalid` = 2, `_Unknown` = 3, a plain enum in `include/ip_addr_v4.h`). The value never leaves
memory, and spec-ethernet-arp.md 13.8 chose the mnemonic pair deliberately; the reference's numbering
is recorded here so that nobody reads ours as a match.

### `ip_mac_req`, fixed 2026-12-17

This one was recorded the wrong way round. `ip/ip_mac_req.ic.m` declares five attributes —
`dest_addr`, `protocol_type`, `vlan_id`, `src_mac_addr` and the structure `hsrp_info` — so
**`hsrp_info` is the reference's and this module was right to declare it**; `ethernet` was the one
missing a field, and the open item above read as though this module had added one.

It was a live loss, not a latent one. This module is the upper layer, so `ethernet` registers first
in an ordinary node, and then `src/ip_arp_v4.cpp`'s write of `hsrp_info` went into a format that
had no such attribute. Measured on the development build (`bmerged`, Debug, ASan/UBSan) with the
exact write that file makes:

```
before, ethernet first: fields=4  hsrp_info declared=NO   set_uint -> REFUSED
before, arp      first: fields=5  hsrp_info declared=yes  set_uint -> ok
after,  either:         fields=5  hsrp_info declared=yes  set_uint -> ok
```

`ethernet` now declares the attribute, as the same opaque handle this module uses — never a pointer
value (`sim/CONTRACT.md`). Both declarations also dropped the bit widths from their four plain
integer attributes, for the reason section 24 of `sim/docs/validation.md` measured: an ICI of the
reference declares no width, and a width there only adds a range check that can refuse a legitimate
value. No loss was measured from the widths on *this* format — unlike the `ip_encap` pair — so that
part is for the rule, not for a bug.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
