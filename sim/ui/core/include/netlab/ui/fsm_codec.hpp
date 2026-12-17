// The seam between the process editor and the engine: how a `process::FsmDef` is carried inside
// `model::ProcessModel::state_table`, which the model format defines as an opaque `Value` tree.
//
// WHY A CODEC AT ALL. The engine's state machine is `process::FsmDef` - states, transitions in
// declaration order, conditions and executives bound by name. The document format stores a
// process model's machine as one generic `Value`, deliberately: the format was fixed before the
// FSM module existed and must not have to change every time the engine's table grows a field.
// So the editor needs one agreed encoding, in one place, with a test that a machine survives the
// round trip. Everything else in the interface then works on `FsmDef` and never on raw `Value`s.
//
// THE ENCODING. The state table is a compound whose fields are, in this order:
//
//   fsm_version     Int     the version this table is written in. This build WRITES 3 and READS
//                           1, 2 and 3; anything else is refused by name rather than guessed at.
//   model           String  FsmDef::model
//   initial         String  FsmDef::initial ("" = the first state)
//   doc             String  FsmDef::doc
//   subqueue_count  Int     FsmDef::subqueue_count
//   states          List of compound { name, forced, enter_exec, exit_exec, doc }
//                           and, from version 2, { enter_code, exit_code }
//                           and, from version 3, { x, y, has_position }
//   transitions     List of compound { from, to, condition, executive, name }
//                           and, from version 2, { condition_code, executive_code }
//   attributes      List of compound { name, kind, int, double, string, units, doc,
//                                      symbols: List of compound { name, value } }
//   state_vars      List of String
//   temp_vars       List of String
//   header_block       String  version 2 only
//   function_block     String  version 2 only
//   diagnostic_block   String  version 2 only
//   termination_block  String  version 2 only
//   intrpts         compound { begsim, endsim, failure, recovery, interval_ps, priority,
//                              super_priority }
//
// Decisions worth knowing, each with its reason:
//
//  * VERSION 3 ADDED WHERE EACH STATE IS DRAWN, and nothing else: `x`, `y` and `has_position`
//    beside the state's name. `sim/docs/model-authoring.md` 4a is the decision - a machine of
//    more than about twenty states is better arranged by its author than by any algorithm, and
//    an author can now build one. The three fields are read together: a version-3 table carrying
//    `x` but not `has_position` is refused, exactly as a version-2 table missing `enter_code` is.
//    Versions 1 and 2 decode with every state unplaced, which is what they mean, and
//    `ui::layout_fsm` is what answers for such a machine - at creation, and for every model this
//    build compiles in, none of which has a coordinate and none of which ever will.
//
//    `has_position` is a field of its own rather than a sentinel coordinate for the reason the
//    node model's is: (0, 0) is a position an author can choose, and `model::validate` refuses a
//    non-finite double inside a `Value`, so there is no spare value to mean "unset".
//
//    THE BYTES OF EVERY DOCUMENT HOLDING A PROCESS MODEL CHANGE because of this, whether or not
//    anybody ever dragged a state. That is the version bump's whole cost and it was priced in 4a:
//    one model still produces one byte sequence, and the writer's canonical-bytes promise is
//    untouched; what changed is which bytes.
//
//  * VERSION 2 ADDED THE CODE a user writes, and nothing else. `sim/docs/model-authoring.md` has
//    the design: a state's executive is a NAME the engine binds, and the body behind that name
//    could only come from C++ until now. The bodies live beside the names - `enter_code` beside
//    `enter_exec` - so that the engine's wiring and the user's text stay separate things.
//    Version 1 is still read, because a document that predates authoring is not a broken one;
//    its machines decode with every code field empty, which is exactly what they mean. This is
//    the one place where "if absent" reasoning is allowed, and it is keyed on the version rather
//    than on whether a field happens to be there - a version-2 table missing `enter_code` is
//    refused, not patched.
//  * EVERY field OF ITS VERSION is written, even at its default. The encoding is then one shape, a decoder
//    needs no "if absent" rules, and `.nlm` stays canonical: the same machine always produces
//    the same bytes, which is what the format's writer promises and what a diff of two saved
//    documents depends on.
//  * Names are `String`, never `Enum`, even where the value is a word from a fixed set. The
//    validator checks an `Enum` with `check_name`, which refuses the empty string - and an
//    optional executive, an unnamed transition and an unset initial state are all legitimately
//    empty. `FailMode` is the one fixed set, and it is written with the engine's own spelling
//    ("disabled" / "local only" / "network wide") through `process::to_string`.
//  * A transition's condition and executive are TEXT, not identifiers. The specification's note
//    about the code path says the first wave must not assume an executive name is a C++
//    identifier chosen by a programmer, because once a user types them they will not be. Nothing
//    here parses them.
//  * An EMPTY compound decodes to an empty `FsmDef`, because that is exactly what a freshly
//    created `ProcessModel` holds (`state_table = Value::compound({})`): a process model with no
//    machine drawn yet is not a corrupt one.
//  * The decoder never throws and never partially fills: on any problem it returns the path of
//    the field it refused, in the same dotted form `model::Error::path` uses, so a view can say
//    where the trouble is.
#pragma once

#include <expected>
#include <string>

#include "netlab/model/model.hpp"
#include "netlab/process/fsm.hpp"

namespace netlab::ui {

// What this build writes. Raised to 2 when the state table learnt to carry the user's code, and
// to 3 when it learnt where each state is drawn.
inline constexpr std::int64_t kFsmEncodingVersion = 3;
// The first version in which a state carries a position. A table that declares an older version
// and holds one is impossible rather than refused - an older version simply has no such field,
// and a decoder of this encoding reads the fields OF ITS VERSION and no others.
inline constexpr std::int64_t kFsmStatePositionVersion = 3;
// The oldest it reads. Every version in [kFsmEncodingVersionMin, kFsmEncodingVersion] decodes;
// the fields a newer version added come out empty, which is their meaning in an older document.
inline constexpr std::int64_t kFsmEncodingVersionMin = 1;

struct FsmCodecError {
    std::string path;     // e.g. "states[3].name", relative to the state table
    std::string message;
    std::string to_string() const;
};

// Encodes a machine as a state table. Total: any `FsmDef` can be written, including an empty one
// (which produces the full shape with empty lists, not an empty compound).
model::Value encode_fsm(const process::FsmDef& def);

// Decodes a state table. An empty compound is an empty machine; anything else must carry an
// `fsm_version` this build reads and that version's fields, with the kinds above.
std::expected<process::FsmDef, FsmCodecError> decode_fsm(const model::Value& table);

// Reads the machine of the named process model out of a document, which is what every FSM
// command does first. `NoSuchObject` cases are the caller's to report; this returns the codec's
// own complaint only.
std::expected<process::FsmDef, FsmCodecError> decode_fsm(const model::ProcessModel& pm);

// Moves the process-model NAME a state table carries from `from` to `to`, in place, and says
// whether it found it there. False when the table is not a compound, carries no `model` field,
// or carries a different name - all of which leave it untouched.
//
// WHY A RENAME HAS TO DO THIS. `FsmDef::model` is not a label: `process::load_model` registers an
// authored model under it and `netmodel` instantiates a module by looking its `process_model` up
// in that registry by name. A rename that moved `ProcessModel::name` and every module's
// reference and left the state table saying the old name would produce a document that validates,
// saves and loads, and whose authored model registers under a name nothing asks for - the module
// then finds no model at run time. Nothing the loader checks would catch it, because a state
// table is an opaque `Value` tree to `model::validate`.
//
// It edits the one field rather than decoding and re-encoding the machine, for two reasons: a
// table this build cannot decode still gets its name moved, and a version-1 table is not silently
// rewritten in the version this build writes by an edit that was only supposed to change a name.
bool retarget_fsm_model(model::Value& table, const std::string& from, const std::string& to);

}  // namespace netlab::ui
