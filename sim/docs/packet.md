# packet module (netlab::packet)

Depends only on `core` (SimTime). Behaviour requirements only were taken from the study notes; no OPNET material is reproduced.

## Pieces
- `FormatDef` / `Format` / `FormatRegistry` (format.hpp): plain-data format definitions. Field kinds: UInt/Int (1..64 bits), Double (64), String/Bytes (fixed multiple-of-8 bits, or 0 = variable), Packet (nested, variable). `Format::make` validates; the registry is a value type (not global) iterating in registration order.
- `Record` (record.hpp): typed values for one format, validated on every set. Shared by packet headers and ICI.
- `Packet` (packet.hpp): COW handle. `size_bits()` = own size + payload size; own size = sum of field sizes, or the abstract override (replaces this layer's sum only). Encapsulation via `encapsulate/payload/decapsulate/depth`. Optional trace, optional attached `Ici`.
- `Ici` (ici.hpp): typed bag with COW copy, attachable to packets (and later interrupts).
- `PacketPool` (pool.hpp): size-class free-list arena used as a `pmr::memory_resource` for packet bodies and their value vectors.
- `BitWriter/BitReader` (bitio.hpp): big-endian, MSB-first bit packing.

## Rules
- Ids: `PacketIdGenerator(stream)` yields `(stream<<48)|seq`, seq from 1. One generator per partition; never pointer/time derived. A plain copy keeps its id (same logical packet); `clone(ids)` gets a new id and records `parent_id`.
- Threading: a packet is owned by one partition at a time and transferred by move. Handle refcounts are atomic (shared_ptr) but concurrent access to one Packet, or concurrent mutation via two handles, is unsupported. The pool is mutex-guarded so a moved packet may be freed by another thread; the pool must outlive its packets.
- Serialization: `to_bytes` writes header fields then payload, bit-concatenated, zero padded at the end. Fails with `not_serializable` for abstract-size packets, variable-width fields, or Packet-kind fields. `from_bytes(fmt, data, ids, now, bit_offset)` decodes one header and returns `end_bit` so the caller can decode the payload with its own format. Fixed strings are zero padded (trailing NULs trimmed on decode). Truncation returns `truncated` and consumes no id.
- Errors are `std::expected<_, Error>`; no exceptions cross the API.
- Registration: `FormatRegistry::add` refuses any duplicate name. `add_shared` is for a format
  that more than one module of a stack declares, because neither may depend on the other — the
  ICIs between a transport and the network layer are the case this was written for. It registers
  a free name, returns the registered format when the declaration is identical, and fails with
  `conflicting_format` when it differs, naming the first field that disagrees. Field order is part
  of the comparison: the same fields in a different order pack to different bytes.

  The alternative a module reaches for instead — "if someone already registered that name, say
  nothing and use theirs" — is silent and wrong the moment two declarations disagree. The yielding
  module then writes fields the registered format does not have, every write fails, and the reader
  reads a field that was never set; a destination address lost that way is indistinguishable from
  one never written. Three modules had that bug on 2026-12-17; see
  `sim/modules/validate/tests/test_format_agreement.cpp`, which holds every module's declarations
  of a shared name to the same rule and pins the ones still disagreeing.

- **Bulk size.** A packet's own size is its *structural* size -- the abstract override if one is
  installed, else the sum of its format's field sizes -- **plus** a separate bulk size. The
  reference's `op_pk_bulk_size_set` adds unstructured bulk to the declared fields rather than
  replacing them, and `ip/ip_encap_v4.pr.c:494-549` depends on exactly that: the IP datagram's
  `data` field is declared zero-sized "in order to allow breaking of the packet into
  pre-determined arbitrarily small sizes", and the bulk size then carries the payload's size while
  the 160-bit header field still counts. Matching that also needs a nested-packet field to be able
  to declare its own width, so `FieldDef` carries `PacketFieldSize`: `Inherited` charges the packet
  the field holds (`tcp_seg_v2.pk.m`, `ethernet_v2.pk.m`), `Declared` charges the declared width
  whatever it holds, zero included (`ip_dgram_v4.pk.m`). An unformatted packet has no fields, so its
  whole size is its bulk size. Finding K4. What `op_pk_total_size_set` solves for still differs
  from the reference and is finding K10.
- **Declared defaults.** A `FieldDef` carries `std::optional<FieldDefault> initial` — the value the
- A field also carries a **set flag**, and it is not derived from the value. The reference's format files declare it per field as a `set` or `unset` token after the size (778 `set`, 475 `unset` across `*/*.pk.m`); any setter raises it, a strip or a destructive get lowers it, and a field that declares a default starts set because the default is its value. A legal zero therefore reads back as SET -- `tcp/tcp_seg_v2.pk.m` declares `Window Scaling Option` `unset` and `tcp_conn_v3.pr.c:3440-3447` writes a shift of exactly 0 at the default receive buffer, which `:6227` must still see as set. Recomputing the flag from the value was finding K3.
  field holds before anything writes it — and `Record`'s constructor uses it. This mirrors the
  reference, whose format files declare one per attribute or field: read one with
  `strings -n 1 ip/ip_encap_req_v4.ic.m` and each record comes out as
  `@@@<name>@<type>@<default>@<flag>@`, that file declaring `TTL@integer@32` and
  `out_intf_index@integer@-50`.

  Added 2026-12-18, closing finding K1. Before it, every field started at the kind's zero. A
  higher layer that sets only the attributes it cares about and leaves the rest to the format —
  which is what the reference's own TCP does, setting five of thirteen — therefore handed `ip` a
  TTL of 0 and an `out_intf_index` of 0; the first passes `ip_encap`'s own range test and goes on
  the wire, and the second is not `kIfaceInvalid`, so **every TCP datagram in the simulator was
  pinned to interface 0 with no route lookup**. `udp` had worked around it with a module-local
  default table applied at ICI-create time, which is now deleted.

  `FieldDefault` is deliberately narrower than `Value`: no nested packet and no byte string,
  because the reference declares only integer, real, string and `OPC_NIL` defaults, and because
  `Value` would make `format.hpp` depend on `Packet`. `Format::make` refuses a default whose
  alternative does not match the field's kind, and the default is part of the signature
  `test_format_agreement.cpp` compares, so two modules declaring one shared ICI must agree about
  its defaults as well as its fields.

  One thing this does **not** express: an *empty* declared default in a reference format file is a
  third state — the attribute exists but has no value until written, and `op_ici_attr_get` fails
  for it, which is how `ip_encap_v4` tells "the higher layer named no multicast major port" from a
  port it did name. That needs a per-field written flag and is finding K2, which is also what K3
  (`op_pk_nfd_is_set` as a flag rather than a test against zero) needs.

## Benchmark
`netlab_packet_bench` (Release, sanitizers off, Apple clang, arm64): default allocator 72.7 ns/packet, pool 54.9 ns/packet (1.32x). Fields are held in a pmr vector so the body, control block and values all come from the pool; individual String/Bytes values still use the heap.
