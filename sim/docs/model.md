# netlab_model: model / scenario file format

Library `netlab_model`, namespace `netlab::model`, module dir `sim/modules/model`.

The simulator's own model format. Canonical encoding is binary FlatBuffers (`.nlm`, schema
`schema/nlm.fbs`, FlatBuffers v24.3.25 via FetchContent; `flatc` is built from source and code is
generated at build time into the build tree; `-DNETLAB_USE_SYSTEM_FLATBUFFERS=ON` uses a system
install instead). FlatBuffers headers are private to the library; the public API is plain C++.

## Content

| Record | Notes |
|---|---|
| `Model` | name, description, all lists below, `extensions` (generic name/value bag) |
| `NodeModel` | attribute interface (`AttrDef`), module graph (`Module`: processor/queue/transmitter/receiver/generator/sink/other), `Connection`s (stream = packet flow with indices, statwire = statistic wire) |
| `ProcessModel` | name, attribute interface, `state_table` as an opaque generic `Value` tree (the FSM tables are owned by a later module), packet-format references, `extensions` |
| `LinkModel` | kind, rate (bit/s), delay (`SimTime`, ps), error model (none / BER / PER + rate), attribute interface |
| `PacketFormat` | typed fields (integer 1..64 bits, float 32/64, bytes, nested packet), defaults; containment cycles rejected |
| `Subnet`/`Node`/`Link` | hierarchy by parent name; nodes reference a node model; links reference a link model and two nodes (+ optional tx/rx module at each end) |
| `Scenario` | seed (u64), duration (`SimTime`), attribute `Override`s (node/link/global), statistics selection (scope, name, mode, enabled) |

### Attribute type system

`Value` is typed: bool, int (i64), double (finite), string (UTF-8), enum (member of the definition's
`enum_values`), list (homogeneous, `element_kind`), compound (ordered named fields following the
definition's `fields`; fields with a default may be omitted). `AttrDef` carries default, optional
numeric range, units/group/description and two flags:

* **promoted** — exposed at instance level: only promoted attributes can be assigned on a node/link
  instance or in a scenario override. Effective value = override > definition default.
* **derived** — non-empty `derived` expression (opaque to this module); read-only, cannot be assigned,
  and cannot also be promoted.

Limits: value nesting <= 32, attribute-schema nesting <= 16, names <= 256 bytes with no control
characters, all strings valid UTF-8, doubles finite.

## API (`netlab/model/model.hpp`, `netlab/model/io.hpp`)

* `ModelBuilder` — fluent builder (`node_model`, `node`, `link`, `node_attr`, `scenario`, ...); `build()`
  validates and returns `std::expected<Model, Error>`. `raw()` gives direct access for bulk generation.
* `validate(const Model&)` — names unique, references resolve, types/ranges/enum membership, module
  graph rules (stream direction, tx/rx endpoints), subnet cycles, packet-format cycles, override
  targets.
* `validate_process_model(pm, context)` / `validate_node_model(nm, context)` /
  `validate_packet_format(pf, context)` — **one definition at a time**, for an editor that builds a
  document a piece at a time. Each runs the very functions `validate` runs over a whole document
  (`check_process_model`, `check_node_model`, `check_one_packet_format` and the cycle walk are
  shared, not restated), against a `context` model that supplies the definitions a reference may
  resolve to. Nothing else about the context is validated: a document under construction is allowed
  to be invalid elsewhere while one definition is being made. Paths are relative to the definition
  (`fields[2].bits`, `modules[0].process_model`), and the definition's name is checked but its
  uniqueness is NOT — only the caller knows whether the definition is joining the document or
  replacing the entry of that name in it. They exist so that `ui::core`'s creation commands can
  refuse exactly what a save would refuse without a second copy of these rules in the editor
  (`sim/docs/ui-core.md` 2.2, `sim/docs/model-authoring.md` 3.5).
* `load(span)` / `load_file(path)` — `std::expected<Model, Error>`; never throws, never crashes.
* `write(model)` / `write_file(model, path)` — validates, then writes canonical bytes.
* `Error{code, path, message}`; `path` is a precise location such as
  `nodes[12].attrs[3].value.fields[1].name` or `scenarios[0].overrides[2].target`.
  Codes: `Io, TooLarge, NotNlm, UnsupportedVersion, Malformed, LimitExceeded, Invalid`.
  `Malformed` (FlatBuffers structural failure) has no path because the verifier cannot attribute one.

## Determinism

Same `Model` => byte-identical file. The writer uses a single FlatBuffers builder with
`ForceDefaults(true)` (every scalar always stored, so `-0.0` survives), no string sharing, entity lists
in model order, and **name-keyed lists (`attrs`, `extensions`) sorted by name**. Compound-value fields
and schema fields keep their order (it is meaningful). `write(load(write(m))) == write(m)`.
A loaded model has name-keyed lists in file (= sorted) order.

## Loader hardening

1. Size cap 256 MiB; identifier `NLM1` at offset 4 required; unaligned input is copied to an aligned buffer.
2. FlatBuffers `Verifier` with `max_tables = size/4 + 16` (defeats DAG "billion laughs" where one table
   is referenced many times) and depth 128.
3. Conversion with a string-byte budget of `2 * size + 64 KiB` (defeats a shared string referenced
   from many records) and explicit depth limits.
4. Full semantic validation. Anything accepted is guaranteed writable.

Tests include every truncation of a valid file, 60k random/byte-flip inputs (fixed seeds) under
ASan+UBSan, a string-amplification file and a DAG bomb.

## Versioning and forward compatibility

Two levels, both in the file:

* **Major** — the 4-byte FlatBuffers file identifier is `NLM<major>` (`NLM1`) and `Model.format_major`
  repeats it. A reader accepts exactly its own major; any other yields `UnsupportedVersion` (checked
  from the identifier *before* verification, since a new major may change the layout). A major bump is
  required for removing/reordering/retyping a field, changing semantics of an existing field, or
  tightening validation so previously valid files break.
* **Minor** (`format_minor`, currently **1**) — backwards-compatible additions only: new table fields
  appended at the end of a table, new enum values appended, new tables. FlatBuffers ignores unknown
  fields, so an older reader of a newer minor loads what it understands. Consequences, by design:
  - unknown fields are dropped when such a file is re-written (the writer always emits the *current*
    minor); use a same-or-newer tool to edit newer files;
  - a new enum value an old reader does not know is rejected with a path (`...kind: unknown enum value`),
    never silently remapped.

**What minor 1 added (2026-12-17):** `Module.x`, `Module.y` and `Module.has_position` — where a
module is drawn, the centre of its box in layout units. `sim/docs/model-authoring.md` 4a is the
decision and `sim/docs/ui-node.md` 3 is what the editor does with it. A module of a minor-0 file
simply has no position, which is the correct reading of an absent scalar here. The *other*
direction cannot be read that way, and so is **refused rather than patched**: a file that declares
a minor below 1 and carries `has_position: true` on some module is `UnsupportedVersion` with the
path of the field, from the loader and from the JSON decoder alike. FlatBuffers cannot tell an
absent scalar from one written at its default, so "the version and the fields must agree" is only
checkable in that direction — and it is the direction that catches a hand-edited or
wrongly-generated file. `kModulePositionMinor` in `model.hpp` is the constant.

Extension points that need no version bump: `Model.extensions`, `ProcessModel.extensions` and the
opaque `ProcessModel.state_table` / module `attrs` value trees.

Schema rules: never reuse or reorder field slots; deprecate instead of deleting; append only.

## CLI tools

* `nlmdump file.nlm [-o out.json]` — validated load, prints JSON.
* `nlmpack in.json -o out.nlm` — strict JSON parse (unknown keys/wrong types are errors with a JSON
  path), validation, canonical write. `nlmpack(nlmdump(x))` is byte-identical to `x`.

nlohmann/json is used only by these tools (and the tests that cover them) through the internal
`netlab_model_json` static library; `netlab_model` does not depend on it.

JSON conventions: values are `{"t": "<kind>", "v": ...}`; compound `v` is an ordered array of
`{"name","value"}`; enums are lowercase strings; times are integer picoseconds (`delay_ps`,
`duration_ps`); `default` is `null` for "no default". `tests/data/sample.json` is a complete example
and is checked against the in-code sample model.

## Performance

5000 nodes + 10000 links (2.4 MB file), best of 7 loads (parse + verify + convert + validate):

| build | load |
|---|---|
| Release, no sanitizers | ~4.6 ms |
| default build (ASan+UBSan, library at `-O2`) | ~90 ms (sanitizer allocation overhead) |

The library is compiled `-O2` unless `CMAKE_BUILD_TYPE=Debug`; the test asserts < 100 ms for
non-sanitized builds and < 300 ms under ASan.

## Not in scope

No importer of any third-party/OPNET model file (clean-room rule). FSM tables, process-model code and
the kernel live in other modules; this module only references process models by name.
