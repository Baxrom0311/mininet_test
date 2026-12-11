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
//   fsm_version     Int     1. Refuse anything else rather than guess.
//   model           String  FsmDef::model
//   initial         String  FsmDef::initial ("" = the first state)
//   doc             String  FsmDef::doc
//   subqueue_count  Int     FsmDef::subqueue_count
//   states          List of compound { name, forced, enter_exec, exit_exec, doc }
//   transitions     List of compound { from, to, condition, executive, name }
//   attributes      List of compound { name, kind, int, double, string, units, doc,
//                                      symbols: List of compound { name, value } }
//   state_vars      List of String
//   temp_vars       List of String
//   intrpts         compound { begsim, endsim, failure, recovery, interval_ps, priority,
//                              super_priority }
//
// Decisions worth knowing, each with its reason:
//
//  * EVERY field is written, even at its default. The encoding is then one shape, a decoder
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

inline constexpr std::int64_t kFsmEncodingVersion = 1;

struct FsmCodecError {
    std::string path;     // e.g. "states[3].name", relative to the state table
    std::string message;
    std::string to_string() const;
};

// Encodes a machine as a state table. Total: any `FsmDef` can be written, including an empty one
// (which produces the full shape with empty lists, not an empty compound).
model::Value encode_fsm(const process::FsmDef& def);

// Decodes a state table. An empty compound is an empty machine; anything else must carry
// `fsm_version` 1 and the fields above with the kinds above.
std::expected<process::FsmDef, FsmCodecError> decode_fsm(const model::Value& table);

// Reads the machine of the named process model out of a document, which is what every FSM
// command does first. `NoSuchObject` cases are the caller's to report; this returns the codec's
// own complaint only.
std::expected<process::FsmDef, FsmCodecError> decode_fsm(const model::ProcessModel& pm);

}  // namespace netlab::ui
