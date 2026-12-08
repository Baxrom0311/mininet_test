# netaddr module (netlab::netaddr)

Network addressing, longest-prefix matching, header formats and bit-exact codecs for the
protocol waves (Ethernet/ARP/IP/ICMP/UDP/TCP first, routing protocols after). Depends on
`core` and `packet` only. Library `netlab_netaddr`, tests `netlab_netaddr_tests`, manual
benchmark `netlab_netaddr_bench`.

Everything here was written from the public standards (IEEE 802 / 802.1Q, RFC 826, 791,
1071, 768, 793, 8200, 4291, 5952, 4443, 2018, 7323, 5396, 6996) plus behavioural study of the
reference OPNET 14.5 install (names, field sizes, which model uses which format). No OPNET
text or code is reproduced; the comparison tables below are in my own words and list names
and sizes only.

## 1. Value types (`mac.hpp`, `ipv4.hpp`, `ipv6.hpp`, `ids.hpp`)

Common contract for every type:

* Plain value, trivially copyable, `constexpr` constructible, parseable and formattable
  (the `.cpp` files hold `static_assert` self-checks that run at compile time in every build).
* `parse(std::string_view) -> std::expected<T, Error>`; `Error{code, pos}` where `pos` is the
  character index of the problem. Parsers are strict: no whitespace, no sign, no leading
  zeros in decimal fields ("01" is ambiguous with octal), no zone suffix, nothing trailing.
* `to_chars()` returns a fixed-capacity `SmallString` (constexpr-friendly, no allocation);
  `to_string()` and a `std::formatter` specialisation wrap it.
* `operator<=>` defaulted or explicit, giving a strict total order (big-endian byte order
  for addresses; `(network, length)` for prefixes, so a prefix sorts before every longer
  prefix it contains).
* `stable_hash()` is FNV-1a 64 over a one-byte domain tag plus the big-endian value bytes,
  finished with the SplitMix64 mixer (`hash.hpp`). It never hashes object memory, so it is
  identical across compilers, architectures and endianness, and it is not `std::hash`.
  Domain tags: `M` MAC, `4` IPv4, `p` IPv4 prefix, `6` IPv6, `q` IPv6 prefix, `P` port,
  `V` VLAN id, `A` ASN, `R` router id. `StableHasher<T>` adapts it for unordered containers
  (iteration order of those still must not influence results).

| Type | Storage | Text in | Text out | Notes |
|---|---|---|---|---|
| `MacAddress` | 6 bytes | `aa:bb:cc:dd:ee:ff`, `aa-bb-...`, `aabb.ccdd.eeff`, `aabbccddeeff` (hex, any case, one separator kind) | colon lowercase; format specs `c C d D . b` | `is_broadcast`, `is_multicast` (I/G bit), `is_locally_administered` (U/L bit), `oui()`, `nic_specific()`, `to_uint64/from_uint64` |
| `Ipv4Address` | host-order `uint32` | strict dotted decimal, 4 groups of 1..3 digits in 0..255 | dotted decimal | RFC 791 classes A..E with classful mask length (the OPNET IP models fall back to the classful mask when an interface mask is "auto"), loopback/multicast/link-local/private/documentation predicates |
| `Ipv4Prefix` | network `uint32` + length | `a.b.c.d/len` or `a.b.c.d/m.m.m.m` (mask must be contiguous); host bits are cleared, `parse_exact` rejects them | `a.b.c.d/len` | `mask`, `wildcard`, `broadcast`, `first_host`/`last_host` (RFC 3021 for /31), `contains(addr|prefix)`, `parent`, `sibling`, `aggregate` (two siblings -> parent), `supernet` (smallest common), `address_count` |
| `Ipv6Address` | 16 bytes | RFC 4291 2.2: full, `::`-compressed (once), embedded dotted quad for the last 32 bits, any case | RFC 5952: lowercase, leading zeros dropped, longest zero run compressed, first run on a tie, never `::` for a single group, `::ffff:a.b.c.d` for IPv4-mapped | `hi()/lo()` 64-bit halves, groups, scope predicates, multicast scope nibble, `interface_id_from_mac` (modified EUI-64), `link_local_from_mac`, `solicited_node` |
| `Ipv6Prefix` | network + length 0..128 | `addr/len` | `addr/len` | same relations as IPv4 incl. `common_prefix_length`; `sibling` works across the 64-bit word boundary |
| `Port` | `uint16` | decimal | decimal | well-known/registered/dynamic ranges; `ports::` constants |
| `VlanId` | 12 bits | decimal 0..4095 | decimal | 0 = priority tag only, 1..4094 usable, 4095 reserved. The reference install's VLAN constants allow 4095 as an id; we keep it reserved per 802.1Q and report it with `is_reserved()` |
| `Asn` | `uint32` | asplain, asdot (`X.Y`, X<=65535) and asdot+ (`0.Y`) | asplain; `{:d}` asdot | RFC 4893/6793 4-byte ASN, `as_trans()` 23456, private/reserved/documentation ranges |
| `RouterId` | `uint32` | dotted quad | dotted quad | 0 = unset |

Also in `ids.hpp`: `ethertype::` (IPv4 0x0800, ARP 0x0806, 802.1Q 0x8100, IPv6 0x86DD, MPLS,
802.1ad, LLDP) and `ipproto::` (IANA protocol numbers).

### Hostile input

`test_fuzz.cpp` runs ~40k random strings, ~80k mutated valid strings, ~30k random byte blobs
and ~60k corrupted valid headers through every parser and decoder under ASan/UBSan with a
fixed seed. Invariant: anything accepted re-serialises and parses back equal; nothing crashes
or reads past its input.

## 2. Longest-prefix-match table (`lpm.hpp`)

`PrefixTable<Prefix, Value>` (aliases `Ipv4PrefixTable<V>`, `Ipv6PrefixTable<V>`) is a
**path-compressed binary trie (Patricia tree)** keyed by prefix, with nodes stored in
fixed-size blocks of 1024 and linked by 32-bit index (a free list recycles erased nodes). A
block is reserved once and only ever appended to, so a node never moves for as long as it is
allocated.

Why this structure and not alternatives:

* The reference OPNET IP forwarding table (`ip_cmn_rte_table`, built on a generic
  `oms_ptree`) is also Patricia-tree based, one tree per address family. Matching the data
  structure keeps per-lookup behaviour (and later statistics such as route counts) comparable.
* Lookup cost is O(address length) node visits worst case and independent of table size; a
  multi-way/level-compressed trie would be faster per lookup but needs rebuilds on insert and
  is harder to keep deterministic; a hash-per-length table needs up to 33/129 probes; a
  sorted vector needs O(log n) per length.
* Insert and erase are local (at most one branching node created or removed), which matters
  for routing protocols that churn prefixes.
* Memory: exactly one node per entry plus at most one value-less branching node per entry
  (`node_count() <= 2*size()+1`).
* **Deterministic iteration**: a pre-order walk yields entries sorted by `(network, length)`.
  The order is a function of the set of entries only, never of insertion order or memory
  addresses (verified by inserting the same set in shuffled orders).

API: `insert(prefix, value) -> bool new`, `erase(prefix) -> bool`, `find(prefix) -> Value*`
(exact match only), `contains`, `lookup(address) -> optional<Match{prefix, const Value*}>`
(longest match, falls back to the default route if present), `size`, `node_count`, `clear`,
range-for iteration producing `Entry{prefix, const Value&}`. Values may be move-only.

**Pointer lifetime rule.** The pointers and references the table hands out (`Match::value`,
`find()`, `Entry::value`) stay valid until the entry they refer to is erased, or the table is
cleared, assigned to or destroyed. Inserting other prefixes, replacing the entry's own value
via `insert()` (assigned in place, same address) and erasing other entries never invalidate
them, so a FIB consumer may cache a lookup result across route churn. A copy of a table owns
its own nodes; pointers into the original do not refer into the copy. `erase()` does not
allocate (the ancestor path lives in a stack array sized by the address length; node lengths
strictly increase along a path so its depth is bounded by `bits + 1`); `insert()` allocates
only when the free list is empty and a new block is needed.

Tests compare 4000 random IPv4 prefixes / 20k queries and 2000 IPv6 prefixes / 10k queries
against a brute-force scan, before and after erasing a third to a half of the entries, and
re-check iteration order and node counts; a 20k-step interleaved insert/erase churn repeats
the comparison; pointer stability is pinned across 100k inserts, mass erase, free-list reuse,
value replacement, copies and moves; erasing everything returns the table to one root node.

### Benchmark (`netlab_netaddr_bench`, Release, sanitizers off, GCC 15, server Xeon shared with other agents)

Random tables with a BGP-like length distribution plus a default route, 1M uniformly random
lookups each (every lookup matches at least the default). Single thread, host load ~1-3 of 32
cores at the time (2026-12-08, after the stable-storage change):

| Table | Entries | Trie nodes | Trie lookup | "ordered map, probe each length" baseline | previous single-vector storage, same run |
|---|---|---|---|---|---|
| IPv4 | 1 001 | 1 983 | 36.3 ns | 298.2 ns | 27.0 ns |
| IPv4 | 99 281 | 186 379 | 90.6 ns | 577.1 ns | 72.0 ns |
| IPv4 | 865 796 | 1 477 529 | 206.6 ns | 793.3 ns | 170.0 ns |
| IPv6 | 100 000 | 199 990 | 135.3 ns | n/a | 112.1 ns |

Build time: 26 ms for 100k IPv4 prefixes, 479 ms for 866k. Reading: with a table that fits
in cache a lookup is ~35 ns; a full-Internet-sized table (1.5M nodes x 24 bytes ≈ 35 MB) is
bound by dependent cache misses (one per trie level visited), which is the expected Patricia
behaviour and still 3.8x faster than the per-length map probe. The last column is the cost of
the pointer-stability guarantee, measured A/B on the same host state: block storage adds one
L1-resident dependent load (block base pointer) per level visited, about 1 ns per level, so
10-40 ns per lookup depending on depth. That is well inside the simulator's per-packet budget
and was judged worth a FIB API whose cached next-hop pointers cannot dangle. If a later wave
needs more, a 16-bit direct-indexed root stride in front of the trie removes most levels
without changing semantics or iteration order.

## 3. Checksums (`checksum.hpp`)

* `InternetChecksum` / `internet_checksum(bytes)`: RFC 1071 ones' complement sum of 16-bit
  big-endian words, odd trailing byte zero-padded, data may be fed in pieces of any length
  (an odd piece carries its half word), `finish()` gives the complement to store;
  `internet_checksum_valid(data)` is true when data including its checksum field sums to
  all ones. Verified against the RFC 1071 section 3 worked example and the widely published
  IPv4 header example (`45 00 00 73 ... c0 a8 00 c7` -> `b861`).
* `Crc32` / `crc32_ieee`: reflected 0xEDB88320, init/xorout 0xFFFFFFFF (IEEE 802.3, zlib,
  PNG). Verified against the catalogue check value `"123456789" -> 0xCBF43926` and values
  computed independently with `zlib.crc32`. Table is built `constexpr`.
* `ethernet_fcs(frame)` returns the four FCS bytes least-significant byte first (as
  transmitted); `ethernet_fcs_valid(frame_with_fcs)`.
* Transport pseudo headers: `transport_checksum(src, dst, proto, header, payload) ->
  Result<uint16>` for IPv4 (RFC 768/793: src, dst, zero, protocol, length) and IPv6 (RFC 8200
  8.1: src, dst, 32-bit length, 3 zero bytes, next header). It fails with `invalid_argument`
  (position = the offending total) when header + payload does not fit the pseudo header's
  length field (65535 bytes for IPv4) instead of wrapping the length. `udp_checksum` /
  `tcp_checksum` (sender side, `Result<uint16>`) encode the header once, clear the checksum
  bytes in place and sum; `udp_checksum` applies the RFC 768 rule that a computed 0 is
  transmitted as 0xFFFF. Receiver side, over the wire bytes of header + payload:
  `udp_checksum_valid` (IPv4: a zero field means "none" and is accepted; IPv6: a zero field is
  invalid), `tcp_checksum_valid`, `icmpv4_checksum_valid`, `icmpv6_checksum_valid`. ICMPv4 has
  no pseudo header; ICMPv6 uses the IPv6 one.
* No checksum helper returns a value on failure: `Ipv4Header::compute_checksum`,
  `transport_checksum`, `udp_checksum` and `tcp_checksum` all return `Result<uint16>`, since 0
  is a legitimate checksum.

A property worth remembering (and tested): the Internet checksum is a commutative word sum,
so swapping source/destination or permuting equal 16-bit words leaves it unchanged.

## 4. Bit-exact header codecs (`headers.hpp`)

Every header is a plain struct with `encode()` (canonical bytes), `encode_into(BitWriter&)`
and `static decode(span) -> expected<H, Error{code, byte pos}>`. All bit packing goes through
the packet module's `BitWriter`/`BitReader` (big-endian, MSB first). Decoders validate
structure and never read past the input.

| Header | Size | Fields (wire order) | Validation / notes |
|---|---|---|---|
| `EthernetHeader` | 14 (18 tagged) | dst 48, src 48, [TPID 0x8100 16, PCP 3, DEI 1, VID 12], EtherType 16 | PCP <= 7; `ethernet_frame()` appends payload, zero pads to 60 bytes (46/42 payload) and the FCS; the body is copied into a buffer reserved once rather than pushed through the bit writer byte by byte |
| `ArpPacket` | 28 | htype 16, ptype 16, hlen 8 (=6), plen 8 (=4), opcode 16, sender MAC 48, sender IP 32, target MAC 48, target IP 32 | only Ethernet/IPv4 lengths (`unsupported` otherwise) |
| `Ipv4Header` | 20..60 | version 4 (=4), IHL 4, DSCP 6, ECN 2, total length 16, id 16, reserved/DF/MF 1+1+1, fragment offset 13, TTL 8, protocol 8, header checksum 16, src 32, dst 32, options (0..40 bytes, padded with End-of-Options to a word) | `encode()` always computes the checksum from the fields (one pass, no second serialisation); `header_checksum` is the *received* value filled by `decode` and never read by `encode`, so decode -> TTL-1 -> encode yields a valid header; `encode(value)` / `encode_into(w, value)` write an explicit checksum (traces, deliberate corruption); `compute_checksum() -> Result<uint16>` fails exactly when `encode` would; decode verifies the checksum unless asked not to; IHL < 5, version != 4, total length < header, truncation are errors with positions |
| `Ipv6Header` | 40 | version 4 (=6), traffic class 8, flow label 20, payload length 16, next header 8, hop limit 8, src 128, dst 128 | flow label <= 0xFFFFF |
| `IcmpHeader` | 8 | type 8, code 8, checksum 16, rest 32 (id 16 + seq 16 for echo) | `checksum` is the received value; `encode_icmpv4(h, body[, checksum])` / `encode_icmpv6(h, body, src, dst[, checksum])` always recompute it over header + body (so a decoded echo request re-encodes as a valid reply after `type` is changed) unless an explicit value is passed; `encode_into` (header bytes only) writes the field verbatim because the checksum covers the body it cannot see; `*_checksum_valid` verify |
| `UdpHeader` | 8 | src port, dst port, length, checksum (16 each) | length >= 8 on decode; `udp_checksum` as above |
| `TcpHeader` | 20..60 | src port 16, dst port 16, seq 32, ack 32, data offset 4, reserved 3, flags 9 (NS CWR ECE URG ACK PSH RST SYN FIN), window 16, checksum 16, urgent 16, options | options: MSS, window scale, SACK-permitted, SACK blocks (<= 4), timestamps, unknown kinds kept raw in `other` (encode rejects `other` entries whose kind is end, nop or one of the typed kinds, since they could not decode back into `other`). Decode accepts any order and NOP padding and canonicalises; `decode_segment(bytes)` additionally returns the wire header length (data offset x 4, which can exceed `encoded_size()` when the sender used NOPs or an early End-of-Options) and a view of the payload. Encode takes a `TcpOptionLayout`: `compact` (default; canonical order MSS, SACK-permitted, WS, TS, SACK, others, End-of-Options padding, no NOPs) or `word_aligned` (leading NOPs so each option ends on a word: NOP NOP SACK-permitted, NOP WS, NOP NOP TS, NOP NOP SACK; the layout common stacks emit and the per-option sizes the reference model accounts). `tcp_checksum(h, ...)` is the sender-side value over the canonical encoding; a received segment is verified with `tcp_checksum_valid` over its wire bytes, because a non-canonical layout sums differently. Option framing errors report `bad_length` at the offending byte |

`tcp_flags::` bit values equal the low byte of the real header (FIN 0x01 .. CWR 0x80, NS
0x100). The reference TCP model's flag constants use the same values, so flag words can be
compared one-to-one with it.

Known-answer vectors in `test_headers.cpp`: Ethernet (hand-built bytes, FCS from zlib), ARP
(hand-built), IPv4 (published checksum example), IPv6 (hand-built), ICMPv4/ICMPv6/UDP(v4 and
v6)/TCP checksums recomputed with an independent Python ones' complement sum over the RFC
pseudo headers, TCP SYN bytes assembled with `struct.pack`, a crafted UDP payload whose sum
is zero (exercises the 0xFFFF rule), and Linux-ordered TCP options decoding to the same
struct as the canonical encoding.

## 5. OPNET-style abstract packet formats (`formats.hpp`)

Simulation models usually do not serialise: they read and write typed fields on a
`packet::Packet` whose format declares field sizes, and the packet's `size_bits()` drives
transmission delay. `formats::` provides one `packet::FormatDef` per header whose field sizes
equal the real header, so a model can set `ttl`, `dst_addr`, `flags`... directly and still
get the right wire size, while `to_record(header, record)` / `from_record<Header>(record)`
convert between the typed fields and the bit-exact structs of section 4 when a real byte
stream is needed (traces, pcap export, hybrid real-mode bridges).

| Format name | Fields (name:bits) | Total | Serializer check |
|---|---|---|---|
| `netaddr.ethernet_ii` | dst_mac:48 src_mac:48 ethertype:16 fcs:32 | 144 | `Packet::to_bytes` == `EthernetHeader::encode` + FCS |
| `netaddr.ethernet_802_1q` | dst_mac:48 src_mac:48 tpid:16 pcp:3 dei:1 vid:12 ethertype:16 fcs:32 | 176 | same |
| `netaddr.arp` | hardware_type:16 protocol_type:16 hardware_len:8 protocol_len:8 opcode:16 sender_mac:48 sender_ip:32 target_mac:48 target_ip:32 | 224 | == `ArpPacket::encode` |
| `netaddr.ipv4` | version:4 ihl:4 dscp:6 ecn:2 total_length:16 identification:16 reserved_flag:1 dont_fragment:1 more_fragments:1 fragment_offset:13 ttl:8 protocol:8 header_checksum:16 src_addr:32 dst_addr:32 options:bytes(variable) | 160 + options | not generically serializable (variable field); use the codec |
| `netaddr.ipv6` | version:4 traffic_class:8 flow_label:20 payload_length:16 next_header:8 hop_limit:8 src_addr:bytes128 dst_addr:bytes128 | 320 | == `Ipv6Header::encode` |
| `netaddr.icmp` | type:8 code:8 checksum:16 rest:32 | 64 | == `IcmpHeader::encode_into` |
| `netaddr.udp` | src_port:16 dst_port:16 length:16 checksum:16 | 64 | == `UdpHeader::encode` |
| `netaddr.tcp` | src_port:16 dst_port:16 seq:32 ack:32 data_offset:4 reserved:3 flags:9 window:16 checksum:16 urgent_pointer:16 options:bytes(variable) | 160 + options | not generically serializable; `options` holds the canonical padded option bytes and `data_offset` must agree |

The Ethernet preamble+SFD (64 bits) and the inter-frame gap (96 bit-times) are not fields of
the netaddr Ethernet formats; they are published as `ethernet::preamble_sfd_bits` /
`ethernet::interframe_gap_bits`. The reference accounts them differently and a MAC model that
wants size parity must know it: the reference frame format carries the preamble as a 64-bit
field that is set at creation, so it is part of every frame's packet size, and the MAC pads
short outgoing frames to 512 + 64 = 576 bits in total (minimum frame including the preamble);
only the inter-frame gap is channel time (96 bit-times), not a field. Hence reference frame
size = 64 + 144 + [32 tag] + data, padded to 576. With netaddr, `ethernet_frame()` pads
header + payload + FCS to 512 bits (64 bytes) and a MAC model derives the transmission time
from `size_bits() + preamble_sfd_bits`, then waits `interframe_gap_bits` of channel time.

`from_record` validates derived fields (`version`, `ihl` vs options, `data_offset` vs
options, ARP address lengths) and returns `packet::Error`. Typed helpers `set_mac/get_mac`,
`set_ipv4/get_ipv4` (any 48-/32-bit UInt field) and `set_ipv6/get_ipv6` (any 128-bit Bytes
field) work on any record.

### Comparison with the reference OPNET packet formats (names and sizes only)

Studied with `strings`/`grep` on the standard model library (`.pk.m` files and the support
headers they point to). The reference formats are mostly a single "structure" field whose
size equals the real header and whose C struct holds both real fields and simulation-only
members; ours declare every real field individually.

| Reference format (used by) | Reference fields (bits) | netaddr format | Match |
|---|---|---|---|
| `ethernet_v2` (`ethernet_mac_v2`, `ethernet_support`, `lacp_l2`, `bridge_layer4_support`, `oms_vlan_support`; the extracted install has no link-model files) | `preamble` 64 (set at creation, so counted in every frame); `fields` structure 144 = dst addr, src addr, type, fcs (+ simulation-only last MAC id, submit time); `tag` structure 32 = TPID 16, priority 3, CFI 1, VID 12; `data` packet | `ethernet_ii` 144, `ethernet_802_1q` 176; preamble published as a constant the MAC adds | header sizes equal (144 / 144+32); whole frame: reference = 64 + 144 [+32] + data padded to 576 bits, ours = 144 [+32] + data padded to 512 bits plus `preamble_sfd_bits` added by the MAC, same total |
| `arp_v2` (`ip_arp_v4`) | hardware type 16, protocol type 16, hardware length 8, protocol length 8, arp opcode 16, src hw addr 48, src protocol addr 32, dest hw addr 48, dest protocol addr 32 | `arp` nine fields, same sizes | 224 = 224 |
| `ip_dgram_v4` (`ip_dispatch`/`ip_encap_v4`/`ip_rte_*`, bridges, MANET, VPN, PIM...) | `fields` structure 160 (the IPv4 header without options; the model resizes it for IPv6); `options` structure 320, unset at creation (the support struct records the actual option list); `data` packet; `MPLS Shim Header` structure 32; `MPLS Info` structure (no size) | `ipv4` 160 fixed + options sized by their real padded length | 160 = 160. Options: the reference header is 20 bytes whenever the options field is unset (its models assume a 20-byte header: TCP MSS = MTU - 40, fragments sized from 20-byte headers), and a flat 40 bytes (320 bits) whenever any option is set, Record Route being the only option its code populates. Ours is exact per packet. Parity shim for the ip wave: when emulating the reference Record Route option, size the option area at 40 bytes |
| `ip_icmp` + `ip_icmp_echo` (`ip_icmp`) | `ip_icmp`: `fields` structure (size computed at run time), `echo_packet` nested; `ip_icmp_echo`: type 8, code 8, checksum 16 (default 0, set), identifier 16, sequence number 16, source module objid (floating point, size 0 bits so it does not count, default -1) | `icmp` type 8, code 8, checksum 16, rest 32 (identifier + sequence) | 64 = 64 |
| `udp_dgram_v2` (`rip_udp_v3`; stored under the RIP model directory in this install) | `fields` structure 64 = src port, dest port, length, checksum (+ simulation-only minor port); `data` packet | `udp` 4 x 16 | 64 = 64 |
| `tcp_seg_v2` (`tcp_conn_v3`, `tcp_manager_v3`) | `fields` structure 160 = src port, dest port, seq, ack, header length 4 (the comment says the model carries the whole segment length in it), reserved/flags 12, receive window, checksum (size only), urgent pointer (size only); option fields: `MSS Option` 32, `SACK-Permitted Option` 32, `Window Scaling Option` 32, `SACK Option` structure 16, `Timestamp Option` structure 96 (two 32-bit unsigned integers, value and echo reply, per the support header; the format file's embedded comment calling them doubles is stale), `CC`/`CC_NEW`/`CC_ECHO Option` 48 each (T/TCP, RFC 1644, obsolete); `data` packet | `tcp` 160 fixed + options bytes: compact layout MSS 32, SACK-permitted 16, WS 24, SACK 16+64n, TS 80, padded to a 32-bit multiple; `word_aligned` layout MSS 32, SACK-permitted 32, WS 32, TS 96, SACK 32+64n | fixed part 160 = 160. Reference byte accounting at send time: TS 12, MSS 4, WS 4, SACK 2 + 8 per block (at most 4 blocks, 3 with timestamps; 8 bytes per included block are added to the segment size), SACK-permitted carried as a 32-bit field but not counted in its window arithmetic. A SYN with MSS+SACKperm+WS+TS is 24 option bytes there; `TcpOptionLayout::compact` gives the exact 20, `TcpOptionLayout::word_aligned` gives the same 24 (and the same MSS 4 / SACKperm 4 / WS 4 / TS 12 per option), so the tcp wave picks the layout per the parity it wants (packet-size parity: `word_aligned`; exact wire bytes: `compact`); SACK segments differ by the two NOPs only |

Other observations relevant to later waves (recorded for the protocol modules, not
implemented here): the reference IP datagram struct carries DF, ECN (CE/ECT) and fragment
offset as separate members, which maps one-to-one onto `Ipv4Header`; the reference TCP flag
constants equal the wire bit values; VLAN ids are carried as a 12-bit integer with a
separate 3-bit priority, as in `VlanTag`.

## 6. Determinism and threading

No global state, no wall clock, no `std::hash`, no unordered iteration anywhere in the
module. `PrefixTable` is a value type; one instance per owning partition, moved or copied
like any other value. The benchmark is the only code using `std::chrono` and is not part of
any simulation path.

## 7. Benchmark output

Raw output of `netlab_netaddr_bench` on the server (Release, `-DNETLAB_SANITIZE=OFF`,
GCC 15.2, 32-core shared host, single thread, 2026-12-08, block node storage). Numbers vary
with host load; the ratio to the baseline is the stable part.

```
IPv4: 1001 prefixes (1983 trie nodes), build 0.1 ms
  trie lookup: 36.3 ns/lookup over 1000000 lookups (1000000 matched)
  map-per-length baseline: 298.2 ns/lookup (1000000 matched)
IPv4: 99281 prefixes (186379 trie nodes), build 26.4 ms
  trie lookup: 90.6 ns/lookup over 1000000 lookups (1000000 matched)
  map-per-length baseline: 577.1 ns/lookup (1000000 matched)
IPv4: 865796 prefixes (1477529 trie nodes), build 478.8 ms
  trie lookup: 206.6 ns/lookup over 1000000 lookups (1000000 matched)
  map-per-length baseline: 793.3 ns/lookup (1000000 matched)
IPv6: 100000 prefixes (199990 trie nodes), build 13.7 ms
  trie lookup: 135.3 ns/lookup over 1000000 lookups (1000000 matched)
```
