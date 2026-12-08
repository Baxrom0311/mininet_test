# netaddr — addressing, header formats and codecs

Library `netlab_netaddr`, namespace `netlab::netaddr`. Depends on `core` and `packet` (public
headers only). Everything here is a building block for the protocol waves (Ethernet/ARP/IP/UDP/TCP,
then the routing protocols): value types for addresses and identifiers, a longest-prefix-match
table, bit-exact wire codecs, and OPNET-style abstract packet formats whose declared bit sizes equal
the real header sizes.

## 1. What was studied on the reference OPNET 14.5 install

Read-only study on the server copy of the standard model library (`~/opnet_std/std/`), using
`xxd`, `strings`, `grep` and a tiny length-prefixed-string extractor over the binary `.pk.m` files
and the public `include/*.h` support headers. No OPNET text or code is reproduced here; the tables
below are names and sizes restated in my own words.

Files inspected:

| Area | Packet format file(s) | Support header(s) |
|---|---|---|
| Ethernet | `ethernet/ethernet_v2.pk.m`, legacy `ethcoax/ethernet.pk.m` | `ethernet_support.h`, `oms_vlan_support.h` |
| ARP | `ip/arp_v2.pk.m` (there is no `arp/` directory; ARP lives under `ip/`) | `ip_arp.h` |
| IP | `ip/ip_dgram_v4.pk.m` (one format serves v4 and v6) | `ip_dgram_sup.h`, `ip_addr_v4.h` |
| ICMP | `ip/ip_icmp.pk.m`, `ip/ip_icmp_echo.pk.m` | `ip_icmp_pk.h` |
| UDP | `rip/udp_dgram_v2.pk.m` (there is no `udp/` directory; the format ships with RIP) | `udp_dgram_sup.h` |
| TCP | `tcp/tcp_seg_v2.pk.m` | `tcp_seg_sup.h` |

### 1.1 How OPNET declares a packet format (observed)

A `.pk.m` is a 512-byte header followed by an ordered list of field records. Each record carries a
field name, a type keyword, an endianness note, a bit size (stored as decimal text), a default and
a "set/unset" flag. Field types seen:

- `integer` (up to 32 bits), `integer (64 bit)`, `floating point`;
- `information` — contributes its size and nothing else (preamble, checksums, urgent pointer);
- `structure` — a pointer to a C struct; only the declared bit size is modelled on the wire, the
  contents live in the struct (that is how IP, TCP, UDP and Ethernet headers carry their fields);
- `packet` — a nested packet whose size is "inherited" (the payload / `data` field).

Consequence for 1:1 parity: OPNET's packet size is the sum of declared field sizes, content is
typed C data, and checksums are size-only. Our `formats::` layer reproduces exactly that
(declared bits = real header bits, typed fields, `Packet::size_bits()` is the wire size), while the
wire codecs add what OPNET does not have: bit-exact serialisation with real checksums.

### 1.2 Address representation (observed in the support headers)

| Concept | Reference model | netaddr |
|---|---|---|
| IPv4 address | 32-bit unsigned integer; router id is the same type | `Ipv4Address` (uint32, host order), `RouterId` |
| "Invalid" IPv4 address | the sentinel value 254.254.254.254; router id 0 = invalid/unassigned | no in-band sentinel (`std::optional`/`std::expected` instead); `RouterId{}.is_unassigned()` is 0 |
| Classful default masks | three constants for class A/B/C (/8, /16, /24) | `Ipv4Address::classful_mask_length()` |
| IPv6 address | four 32-bit words, held behind a pointer inside the dual-stack struct | `Ipv6Address` (16 bytes inline) |
| Dual-stack address | family byte (v4, v6, invalid, unknown) + union | separate types; `Prefix<A>` templated |
| Prefix length / subnet mask | one byte | `Prefix<A>::length()` (uint8 internally) |
| Address string buffers | 32 chars general, 16 for dotted quad, 40 for a dual-stack address, 44 with a mask | `to_string()` returns `std::string` |
| MAC address | plain integer, 48-bit field in a 64-bit integer slot; -1 = unset | `MacAddress` (6 bytes), `zero()` = unset |
| VLAN id | 0 = no VLAN, 1..4095 usable range as declared | `VlanId`: 0 null, 1..4094 usable, 4095 reserved (802.1Q) |
| ARP opcode | request = 1, reply = 2 | `ArpPacket::Op::request/reply` |

### 1.3 Packet-format comparison table (names and sizes only)

"Ref." columns are the reference model's field names and declared bit sizes, restated. "netaddr"
columns are our abstract format (`formats.hpp`). Payload fields (`data`, type packet, inherited
size) are omitted: we carry payloads with `Packet::encapsulate`.

**Ethernet** — ref. format `ethernet_v2` (240 bits with tag, 208 without); ours `eth_frame` (208) and `eth_frame_tagged` (240).

| Ref. field | Ref. bits | netaddr field(s) | bits |
|---|---|---|---|
| preamble (information) | 64 | `preamble` | 64 |
| fields (structure: dst, src, type, fcs + two bookkeeping members) | 144 | `dst_addr`, `src_addr`, `type`, `fcs` | 48+48+16+32 |
| tag (structure: TPID, priority, CFI, VID) | 32 | `tpid`, `pcp`, `dei`, `vid` | 16+3+1+12 |

The legacy `ethcoax/ethernet` format declares the same header as separate integer fields
(dst_addr 48, src_addr 48, type 16, fcs 32, plus a zero-size bookkeeping field) — the layout we use.

**ARP** — ref. `arp_v2` (224 bits); ours `arp` (224).

| Ref. field | Ref. bits | netaddr field | bits |
|---|---|---|---|
| hardware type | 16 | `hardware_type` | 16 |
| protocol type | 16 | `protocol_type` | 16 |
| hardware length (default 6) | 8 | `hardware_length` | 8 |
| protocol length (default 4) | 8 | `protocol_length` | 8 |
| arp opcode | 16 | `opcode` | 16 |
| src hw addr | 48 | `sender_hw_addr` | 48 |
| src protocol addr | 32 | `sender_proto_addr` | 32 |
| dest hw addr | 48 | `target_hw_addr` | 48 |
| dest protocol addr | 32 | `target_proto_addr` | 32 |

**IP** — ref. `ip_dgram_v4` (one format for both versions; its `fields` structure is 160 bits for
IPv4 and resized to 320 bits for IPv6 at runtime; the constants 20/160 and 40/320 are in the
support header). Ours: `ip_dgram` (160 + options) and `ipv6_dgram` (320).

| Ref. field | Ref. bits | netaddr format/field(s) | bits |
|---|---|---|---|
| fields (structure; v4: ident, frag_len, ttl, src, dest, protocol, tos, offset, DF, ECT/CE + simulation-only members) | 160 | `ip_dgram`: `version 4, ihl 4, dscp 6, ecn 2, total_length 16, identification 16, flags 3, fragment_offset 13, ttl 8, protocol 8, header_checksum 16, src_addr 32, dst_addr 32` | 160 |
| fields (v6: same struct, members reinterpreted as hop_limit, next_hdr, traffic_class, payload_length) | 320 | `ipv6_dgram`: `version 4, traffic_class 8, flow_label 20, payload_length 16, next_header 8, hop_limit 8, src_addr 128, dst_addr 128` | 320 |
| options (structure, default size = maximum options) | 320 | `options` (variable bytes, 0..320) | 0..320 |
| MPLS Shim Header (structure) | 32 | not in netaddr (MPLS wave) | — |
| MPLS Info (structure, bookkeeping) | 0 | not in netaddr | — |

Note the reference keeps `options` at a fixed 320 bits unless a model resizes it; our `options`
field is variable so the abstract size tracks the real IHL.

**ICMP** — ref. `ip_icmp` (a zero-size `fields` structure sized dynamically, plus an `echo_packet`
nested packet) and `ip_icmp_echo` (type 8, code 8, checksum 16, identifier 16, sequence number 16,
plus a zero-size source-module field). The reference type enumeration uses the ICMPv6 numbering
(echo 128/129, router/neighbor solicit/advertise 133..136) plus destination unreachable 3; the
echo format's own `type` field, however, is documented with the ICMPv4 numbers (8 = request,
0 = reply), so the two numberings coexist in the reference model (enum for the message struct,
v4 values in the echo packet). Ours: `icmp` = `type 8, code 8, checksum 16, rest 32` (64 bits),
identical for v4 and v6, with the real per-version type constants in `icmpv4::` / `icmpv6::` and
`IcmpHeader::identifier()/sequence()` views of `rest` for echo.

**UDP** — ref. `udp_dgram_v2`: one `fields` structure of 64 bits (src_port, dest_port, length,
checksum, plus a non-wire "minor port"). Ours `udp_dgram`: `src_port 16, dst_port 16, length 16,
checksum 16` (64).

**TCP** — ref. `tcp_seg_v2`: `fields` structure 160 bits (ports, seq, ack, header length, flags
struct, window, checksum and urgent pointer as size-only) and one field per option, each declared
at its 4-byte-padded on-wire size:

| Ref. field | Ref. bits | netaddr |
|---|---|---|
| fields | 160 | `tcp_seg`: `src_port 16, dst_port 16, seq 32, ack 32, data_offset 4, reserved 3, flags 9, window 16, checksum 16, urgent_pointer 16` (160) |
| MSS Option | 32 | part of `options` (4 bytes) |
| SACK-Permitted Option | 32 | part of `options` (2 bytes + padding) |
| Window Scaling Option | 32 | part of `options` (3 bytes + padding) |
| SACK Option (structure) | 16 | part of `options` (2 + 8 per block) |
| CC / CC_NEW / CC_ECHO Option (T/TCP) | 48 each | decoded as `TcpOptionUnknown` kinds 11/12/13 |
| Timestamp Option (structure of two values) | 96 | part of `options` (10 bytes + 2 NOPs = 12) |

Observations recorded for the TCP wave: the reference's header-length member is documented as
carrying the whole segment length rather than the 4-bit data offset; flags are a struct, not a
bit field; option presence is modelled by setting the option field (adding its padded size). Our
`tcp_seg.options` is the encoded option area, so the abstract size equals `data_offset*32` exactly.

## 2. Value types (`mac.hpp`, `ipv4.hpp`, `ipv6.hpp`, `prefix.hpp`, `ids.hpp`)

All types are `constexpr`-friendly, trivially copyable, totally ordered via defaulted `<=>`
(numeric order; prefixes by (network, length)), and hashed by `hash_value()` through
`StableHasher` (FNV-1a over network-order bytes + splitmix64 finaliser, tagged per type). Nothing
uses `std::hash`, so a container keyed on `StableHash<T>` behaves identically on every platform.

| Type | Parse grammar (strict; no whitespace; `std::expected<T, ParseError{code, offset}>`) | Format |
|---|---|---|
| `MacAddress` | `aa:bb:cc:dd:ee:ff`, `aa-bb-cc-dd-ee-ff`, `aabb.ccdd.eeff`, `aabbccddeeff`; the form is chosen by the first non-hex character; mixed separators are `bad_separator` | `{}`, `{-}`, `{.}`, `{b}` bare, `{X}` upper case |
| `Ipv4Address` | dotted quad, no leading zeros, no shorthand | dotted quad |
| `Ipv6Address` | RFC 4291 2.2 forms: 8 groups of 1–4 hex digits, one `::`, optional trailing dotted quad; zone ids, brackets rejected | RFC 5952 canonical (`{}`) or full 8 groups (`{f}`) |
| `Prefix<A>` | `addr/len` (decimal, no leading zeros); IPv4 also `addr/m.m.m.m` with a contiguous mask; host bits set is an error (constructor normalises instead) | `addr/len` |
| `Port` | 0..65535 decimal | decimal |
| `VlanId` | 0..4095 decimal | decimal |
| `Asn` | asplain or asdot `hi.lo` | asplain (`{}`) or asdot+ (`{d}`) |
| `RouterId` | dotted quad | dotted quad |

`MacAddress` offers broadcast/multicast/locally-administered tests, OUI/NIC split and the IPv4/IPv6
multicast group-range tests. `Ipv4Address` has RFC 1918/loopback/link-local/multicast tests, the
classful view (still needed for legacy default masks), and the bit helpers used by the trie.
`Ipv6Address` has scope/type classification, IPv4-mapped/compatible/6to4 embedding, modified
EUI-64 and solicited-node derivation, and the 33:33 multicast MAC mapping. `Prefix<A>` has
`contains`, `aggregate` (two siblings to their parent), `common`, `parent`/`child`, and the
`MoreSpecificFirst` comparator for "longest prefix wins" containers.

## 3. Longest-prefix-match table (`lpm.hpp`)

`LpmTable<A, V>` is a path-compressed binary trie (Patricia tree) over `Prefix<A>` keys, with nodes
in one `std::vector` (indices, not pointers) and a free list. Every node is either a stored prefix
or a branching point joining two prefixes where they first diverge, so there are at most 2N-1
nodes. Lookup walks at most `A::bits` levels and is independent of N; insert/erase touch one path
and are cheap, which matters for FIBs that churn. `for_each`/`entries()` walk in order (network
bits lexicographic, shorter prefix first), identical to sorting by `Prefix<A>::operator<=>`, so
iteration is deterministic without any extra index. `lookup_all` returns every covering prefix,
shortest first, for route recursion and policy.

Why not a level-compressed (LC) or stride-8 multibit trie: those are ~2x faster per IPv4 lookup
but need prefix expansion on update, are awkward for 128-bit keys, and the simulator's bottleneck
is event processing, not FIB lookups.

Benchmark (`netlab_netaddr_bench`, Release, sanitizers off, Apple Silicon, 1,000,000 random
lookups per row, single thread):

| Table | Entries | Nodes | ns/lookup | lookups/s |
|---|---|---|---|---|
| IPv4, /16../24 + default (internet-like) | 460,689 | 690,302 | 382 | 2.6 M |
| IPv4, /8../32 | 84,113 | 132,545 | 153 | 6.6 M |
| IPv4, enterprise FIB | 994 | 1,774 | 74 | 13.6 M |
| IPv6, /32../64 + default | 200,000 | 399,992 | 140 | 7.1 M |

Large tables are cache-miss bound (one miss per trie level); small tables stay in L2.

## 4. Wire codecs (`ethernet.hpp`, `arp.hpp`, `ip.hpp`, `icmp.hpp`, `udp.hpp`, `tcp.hpp`, `checksum.hpp`)

Every header type `H` has `encode(const H&, packet::BitWriter&)`, `encode(const H&) -> Bytes`
and `decode<H>(ByteSpan, bit_offset) -> Decoded<H>{header, end_bit}`, using the packet module's
`bitio`. Errors reuse `packet::Errc` (`truncated`, `invalid_format`, `not_serializable`) so a
header decode composes with a packet decode.

- **Ethernet II + 802.1Q**: one optional tag (TPID 0x8100); `append_fcs`/`verify_fcs` use CRC-32
  (reflected 0xEDB88320, init/xorout all ones, FCS sent LSB first; residue 0x2144DF1C).
- **ARP**: RFC 826 for Ethernet/IPv4 only (28 bytes); other lengths are `not_serializable`.
- **IPv4**: options 0..40 bytes padded to 4 with EOL; `ihl` and header checksum derived on encode;
  `encode_ipv4(header, payload)` also derives `total_length` (plain `encode` writes it as given, and a
  value below the header size yields bytes the decoder rejects). On decode `checksum_ok` reports a
  bad checksum instead of failing, so corrupted datagrams can be counted the way OPNET's error
  statistics do; it is verified at any bit offset, not only byte-aligned ones. Rejects version != 4,
  ihl < 5, truncated headers, total_length < header. Datagrams > 65535 bytes are `out_of_range`.
- **IPv6**: 40-byte base header; extension headers belong to the IPv6 wave.
- **ICMPv4/v6**: shared 8-byte header (type, code, checksum, rest) with echo/pointer/MTU views of
  `rest`; `encode_icmpv4` checksums header + body, `encode_icmpv6` includes the IPv6 pseudo-header.
- **UDP**: `encode_udp`/`verify_udp` over v4 (zero checksum = absent; computed 0 sent as 0xFFFF)
  and v6 (zero checksum illegal).
- **TCP**: 9 flag bits (incl. NS), options MSS, window scale, SACK-permitted, SACK (1..4 blocks),
  timestamps, NOP, and unknown kinds kept verbatim; the option area is padded to 4 bytes with EOL;
  `data_offset` and checksum derived; `encode_tcp`/`verify_tcp` over v4 and v6 pseudo-headers;
  header + payload > 65535 bytes is `out_of_range` (the pseudo-header length is 16 bits).
- **Checksums**: `InternetChecksum` is a streaming RFC 1071 ones'-complement sum that handles odd
  chunk boundaries; `Crc32` is table-driven and `constexpr`.

How the known-answer vectors were verified: the IPv4 header is the widely published 20-byte
example whose checksum is 0xB861; CRC-32 uses the standard check value 0xCBF43926 for "123456789"
and the FCS residue; UDP/TCP/ICMP vectors marked `[py]` in `tests/test_codecs.cpp` were produced
independently with Python (`struct` + `socket.inet_pton` + a 10-line RFC 1071 implementation) and
re-checked during this session (IPv4 0xB861, UDP/IPv4 0x156D, UDP/IPv6 0x3DFC, CRC 0xCBF43926).
Every codec also round-trips and the fuzz test decodes random buffers under ASan/UBSan.

## 5. Abstract formats and bridges (`formats.hpp`)

`formats::all()` returns the eight `packet::FormatDef`s (names `eth_frame`, `eth_frame_tagged`,
`arp`, `ip_dgram`, `ipv6_dgram`, `icmp`, `udp_dgram`, `tcp_seg`); `register_all` adds them to a
`packet::FormatRegistry`. A model that works OPNET-style sets typed fields by name and never
serialises; `Packet::size_bits()` then equals the wire size, including options (variable `bytes`
fields for the IPv4 option area and the TCP option area).

`store(header, record)` and `load<Header>(record)` bridge between the wire structs and a record of
the matching format, so a model can decide per link whether to serialise. Derived fields (`ihl`,
`data_offset`, `flags`) are stored as the encoder would compute them; checksums are stored as
carried by the struct (0 unless received). Loading from a record of the wrong format fails with
`unknown_field`; a malformed TCP option area fails with `invalid_format`; a short IPv6 address
field fails with `type_mismatch`.

## 6. Tests (`netlab_netaddr_tests`, 73 cases)

- parsers/formatters: every accepted form, strict rejections with offsets, RFC 5952 cases, a
  hostile-input fuzz loop (random bytes, mutated valid strings, separator/digit runs) that must never
  crash and must be idempotent (`parse(to_string(x)) == x`);
- ordering/hash: total order for every type, pinned hash values (platform independence), no
  trivial collisions on a random sample;
- LPM: textbook table, deterministic iteration under shuffled insertion, random cross-check
  against a brute-force reference for IPv4 and IPv6 (insert/erase/lookup/lookup_all), node bound;
- checksums: RFC 1071 worked example, IPv4 header example, odd-length/chunked equivalence, CRC-32
  check value and residue;
- codecs: round trips and known-answer byte vectors for every header, pseudo-header checksums,
  padding and validation paths, fuzzed decoders and verifiers;
- formats: declared bit sizes, bridges for every header, a stacked Ethernet/IP/TCP packet whose
  abstract size equals the real datagram;
- review (`tests/test_review.cpp`, adversarial): `encode_ipv4` length derivation and the 65535
  limits for IPv4/TCP/UDP, IPv4 checksum verification at a non-byte bit offset, short-buffer safety
  of `ipv4_header_checksum`, tag/TCI corner cases (bijection over all 65536 TCIs, truncated tags,
  legacy Q-in-Q, 0x88A8 not treated as a tag), TCP option-area corners (EOL mid-area, 40-byte
  area, 4-block SACK, unknown kinds), text forms not pinned before (single-group `::` on input,
  mapped/non-mapped mixed notation, dotted masks of all zeros/ones, signed prefix lengths), hash
  tagging per type, prefix child/parent/aggregate inverses at every length, and LPM stress: a
  33-deep nested chain erased in random orders with lookups checked after every step, the 2N-1 node
  bound through 20k interleaved inserts/erases, /0 and /128 keys on all-ones addresses, and
  history-independent iteration order.

Note on the LPM API: pointers returned by `lookup`, `lookup_all` and `find` point into the node
vector and are invalidated by the next `insert`/`erase`/`clear`, like `std::vector` iterators.

## 7. Not covered (deferred to later waves)

IPv6 extension headers and fragmentation, ICMP message bodies beyond the fixed header, MPLS shim
fields of the reference IP format, T/TCP options (decoded as unknown), 802.1ad Q-in-Q double tags,
Ethernet 802.3/LLC framing, and any importer for the binary `.pk.m` files.
