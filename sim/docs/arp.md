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
  It publishes `protocol = "arp"`, `location = "mac_if"` and `module objid` itself.
* The interface it serves is the one whose `port_num` equals IP's outgoing stream index towards
  it, which is how one ARP per interface works in a router.
* ARP writes its MAC address and the lower-layer type back into the interface record, exactly as
  the reference model does, so IP can read them.

## Boundaries with the modules of the other waves

`ip` and `ethernet` do not exist yet, so this module **defines** the two interfaces they will
meet and the tests supply minimal stand-ins (`sim/modules/arp/tests/arpnet.hpp`):

1. **The interface table.** `IpInterfaceTable` is the structure the `ip` module will own; it is
   published as the registry pointer attribute `module data` of the IP process, which is what
   the reference model does (`IpT_Rte_Module_Data*`). `publish_ip_module_data()` registers and
   publishes it; `ip_module_data()` reads it back. When `ip` lands, its own interface record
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
becomes a lookup, with an unresolvable next hop destroyed in silence. The reference
implementation reaches that table through a model-wide function; we hold one `AddressTable` per
network, bound through the sim attribute `ARP Lower Layer Address Table` (the value is an opaque
handle that never takes part in a result). The caller owns the table and keeps it alive for the
run.

Determinism of that table: entries live in an ordered map and are only ever looked up by key,
never iterated for a result. Registrations all happen at time 0 and may run concurrently in a
partitioned run, so a conflict (two interfaces claiming one address) is settled by keeping the
registration with the smaller `(node, module)` pair rather than by arrival order.

## Determinism

* The cache is a `std::vector` in insertion order and every scan is a forward scan, so which
  entry a lookup finds and which one a replacement evicts never depends on hashing, pointer
  values or thread scheduling.
* ARP draws no random numbers at all: no backoff, no jitter, no distribution. A test asserts
  that changing the seed changes nothing.
* `test_determinism.cpp` runs one scenario that exercises retries, the give-up, queue overflow,
  replacement and expiry over 1/2/3/4 partitions and 1/2/4/8 threads and compares the frames on
  the medium, the indications delivered to IP, the final caches, every counter **and** the
  kernel's own execution-trace hash.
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

`test_formats` (formats and ICI templates), `test_codec` (netaddr bridge, RFC 826 vectors),
`test_cache` (the cache alone, no kernel), `test_resolution` (round trip and timing),
`test_timers` (sweep phase, retries, expiry), `test_vlan` (sub-interfaces), `test_efficiency`
(the default mode), `test_acceptance` (FSM table, attributes, the three lower-layer shapes, the
fatal paths, the IPv6 hand-off), `test_determinism`.
