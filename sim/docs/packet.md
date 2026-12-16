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

## Benchmark
`netlab_packet_bench` (Release, sanitizers off, Apple clang, arm64): default allocator 72.7 ns/packet, pool 54.9 ns/packet (1.32x). Fields are held in a pmr vector so the body, control block and values all come from the pool; individual String/Bytes values still use the heap.
