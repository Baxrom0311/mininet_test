// An edit to a model, and the stack that remembers them.
//
// Nothing outside this layer mutates a `model::Model`. The app layer holds a `const Model&` and
// a `Document`, and every change it wants goes through a `Command`. That is not about the undo
// menu: a command that can revert itself is a command a test can check, by applying it,
// reverting it, and requiring the model to compare equal to what it started as. Every structure
// in `model.hpp` has `operator==` defaulted, so that check is exact and costs one line.
#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"

namespace netlab::ui {

// Why a command did not apply. A command that returns anything but `Ok` must leave the model
// EXACTLY as it found it - half-applied commands are what make an undo stack lie.
enum class EditError : std::uint8_t {
    Ok = 0,
    NoSuchObject,     // the node, link, subnet, module or state named is not in the model
    NameInUse,        // a sibling of the same kind already has that name
    NameInvalid,      // empty, too long, or otherwise not a name this format can carry
    EndpointInvalid,  // a link whose endpoints are the same object, or are not nodes
    WouldCycle,       // a subnet moved inside itself or one of its own descendants
    IndexOutOfRange,  // a stream index or list position outside what the object has
    KindInvalid,      // this kind of module or field cannot do what the edit asks of it
    InUse,            // something else still refers to it, and the edit would leave that dangling
    ValueInvalid,     // a width, a duration or a seed outside what the format can carry
    // The DEFINITION offered - a process model, a node model, a packet format - carries
    // something the file format refuses, and the command says what in `problem()`.
    //
    // It is its own value rather than one of the per-field ones above because of what the
    // commands that return it accept: a whole definition, not one field of one object. The
    // refusal comes from `model::validate_process_model` and its two siblings, which run the
    // loader's OWN checks on one definition, so the complaint arrives with the loader's path and
    // wording ("attributes[1].enum_values: enum needs at least one value") - strictly more than
    // any enum value could say, and incapable of drifting from what the loader does. A view
    // shows `problem()`; `describe()` alone is not a usable message here.
    DefinitionInvalid,
    DuplicateDefault, // a state may have only one default transition out of it
    // The edit is legal and there is nothing to do: the node is already at that position, the
    // attribute already holds that value, the list entry is already where it would be moved to.
    //
    // It is an error value rather than a successful no-op because of what `Ok` costs: a command
    // that returns `Ok` joins the undo stack, discards the redo branch, marks the document
    // modified and triggers a revalidation. A canvas produces one of these on every plain click
    // of a node - a mouse-down and a mouse-up at the same place is a move to where the node
    // already is - so without this a click would offer an undo entry that does nothing and
    // leave the document claiming unsaved changes. The contract is the same as every other
    // refusal: the model is untouched and nothing is announced.
    //
    // Treat it as success, not as failure, in a view: nothing is wrong and there is nothing to
    // tell the user.
    NothingToDo,
};

const char* describe(EditError e);

class Command {
public:
    virtual ~Command() = default;

    // Shown in the undo menu, so it is written for a user: "delete node_4", not "DeleteNode".
    virtual std::string describe() const = 0;

    // Applies the edit. On anything but `Ok` the model is untouched. On `Ok` the command has
    // stored whatever `revert` will need - a deleted node's attributes, the links that went with
    // it, the position a list entry came from.
    virtual EditError apply(model::Model& m) = 0;

    // Undoes exactly what `apply` did. Only ever called on a command whose `apply` returned `Ok`
    // and whose effects are still the most recent on the model.
    virtual void revert(model::Model& m) = 0;

    // Takes `next` into this command, so that a stream of them is one entry in the history:
    // true when it did. `next` has ALREADY been applied to the model when this is called, so a
    // command that absorbs it must end up describing the result of both - and its `revert` must
    // then go back to before the first of them.
    //
    // The default is false: absorbing is for the commands a GESTURE produces, which is dragging
    // and little else. `Document::run_coalescing` is the only caller, and only a caller that
    // knows a gesture is in progress should use it.
    virtual bool absorb(const Command& next) {
        (void)next;
        return false;
    }

    // Roughly how much memory this command is holding on to so that it can revert itself, in
    // bytes. It is an ESTIMATE and nothing is correct or incorrect because of it: the document
    // uses it to decide how far back its history is worth keeping, and a command that does not
    // override it is assumed to be small, which almost all of them are.
    //
    // It exists because the sizes are not comparable. `MoveNode` remembers two doubles.
    // `FsmCommand` remembers a process model's entire previous state table, which on a
    // 200-state machine was measured at 334 KiB, so a thousand of those is 334 MB of an
    // editor's memory spent on history nobody will ask for.
    virtual std::size_t footprint() const { return 256; }
};

using CommandPtr = std::unique_ptr<Command>;

}  // namespace netlab::ui
