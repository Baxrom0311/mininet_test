// Editing the state machine of a process model.
//
// DECLARATION ORDER IS EVALUATION ORDER. `FsmEngine` tries the transitions out of a state in the
// order they appear in `FsmDef::transitions` and takes the first whose condition is true; it
// counts the times more than one was true (`ambiguous_transitions`) but it does not complain.
// So the order is not presentation: it is the behaviour, which is why there is a command for it
// and why a new transition is appended rather than inserted - appended means "evaluated last",
// which is the only position that cannot change what an existing machine does.
//
// HOW REVERT WORKS HERE, AND WHY IT IS DIFFERENT. Every other command in this layer records the
// smallest thing it needs to undo itself. An FSM command instead keeps the process model's
// previous `state_table` value verbatim and puts it back. Two reasons:
//   * the table is one `Value` tree, so "verbatim" is exact by construction - a deleted state's
//     transitions come back in the positions they held because nothing was recomputed;
//   * this layer does not author every table it edits. A table written by another tool, or by a
//     later version of the encoding, may hold fields this build does not know about. Restoring
//     the bytes we were given cannot lose them; re-encoding a decoded machine could.
// The forward direction is still explicit: each command changes a decoded `process::FsmDef` and
// says what it refused, so what an edit DOES is testable without going near a `Value`.
#pragma once

#include <cstddef>
#include <string>

#include "netlab/process/fsm.hpp"
#include "netlab/ui/code_block.hpp"
#include "netlab/ui/command.hpp"
#include "netlab/ui/fsm_codec.hpp"

namespace netlab::ui {

// The shape every FSM command shares: find the process model, decode its machine, change it,
// encode it back. A table this build cannot read is `EditError::ValueInvalid`, and the codec's
// own complaint - with the path of the field it refused - is available for a view to show.
class FsmCommand : public Command {
public:
    EditError apply(model::Model& m) final;
    void revert(model::Model& m) final;
    // The previous state table, which is what this command is carrying. Measured rather than
    // guessed, because it is the one command in this layer whose cost depends on the size of the
    // machine being edited rather than on the edit.
    std::size_t footprint() const final;

    const FsmCodecError& codec_error() const { return codec_error_; }
    const std::string& process_model() const { return pm_; }

protected:
    explicit FsmCommand(std::string process_model) : pm_(std::move(process_model)) {}
    // Changes the machine, or returns why it would not. Called on a decoded copy: on anything
    // but `Ok` the document is not touched at all.
    virtual EditError edit(process::FsmDef& def) = 0;

    std::string pm_;

private:
    model::Value old_table_;
    FsmCodecError codec_error_;
};

// --- states ------------------------------------------------------------------------------

class AddState final : public FsmCommand {
public:
    AddState(std::string process_model, process::StateDef state);
    AddState(std::string process_model, std::string name, bool forced);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    process::StateDef state_;
};

// Deleting a state takes every transition into or out of it with it, because a transition whose
// endpoint is gone is a machine the engine refuses to compile (`FsmErrc::UnknownState`).
//
// It REFUSES to delete the state the machine starts in while other states remain, with
// `EditError::InUse`: the alternative is choosing a new initial state on the user's behalf, and
// the state a machine starts in is not a detail an editor should pick. Note that an empty
// `FsmDef::initial` means "the first state", so the first state is protected the same way until
// the user names an initial state explicitly.
class DeleteState final : public FsmCommand {
public:
    DeleteState(std::string process_model, std::string name);
    std::string describe() const override;

    std::size_t transitions_removed() const { return transitions_removed_; }

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string name_;
    std::size_t transitions_removed_ = 0;
};

// A state's name is how its transitions and the initial-state field refer to it; the rename
// follows into both.
class RenameState final : public FsmCommand {
public:
    RenameState(std::string process_model, std::string from, std::string to);
    std::string describe() const override;

    std::size_t transitions_rewritten() const { return rewritten_; }

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string from_, to_;
    std::size_t rewritten_ = 0;
};

// Forced or unforced. A forced state runs and leaves in the same invocation; an unforced one
// blocks in the middle of its code and is where the next interrupt resumes. Changing this is
// the single biggest change a user can make to what a machine does, which is why it is its own
// command and its own undo entry rather than a checkbox that edits the model in place.
class SetStateForced final : public FsmCommand {
public:
    SetStateForced(std::string process_model, std::string name, bool forced);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string name_;
    bool forced_ = false;
};

// An empty name means "the first state", which is what `FsmDef::initial` means to the engine.
class SetInitialState final : public FsmCommand {
public:
    SetInitialState(std::string process_model, std::string name);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string name_;
};

// A state's ENTER and EXIT executives: the user's own code, run when the machine arrives in the
// state and when it leaves it. They are TEXT and nothing here parses them - `fsm_codec.hpp` says
// why, and the engine binds them by name at compile time, so a name this build cannot bind is a
// `FsmErrc::UnboundExecutive` from the engine and not an edit this layer can refuse.
//
// They are two commands and not one because they are two undo entries: a user who types an enter
// executive and then an exit executive has made two edits and expects two undos. Setting one to
// the text it already holds is `EditError::NothingToDo` - the same answer `MoveNode` gives for a
// click that moves nothing, and for the same reason: `Ok` would cost an undo entry, a discarded
// redo branch, a modified flag and a revalidation for an edit that changed nothing.
class SetStateEnterExec final : public FsmCommand {
public:
    SetStateEnterExec(std::string process_model, std::string state, std::string code);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string state_, code_;
};

class SetStateExitExec final : public FsmCommand {
public:
    SetStateExitExec(std::string process_model, std::string state, std::string code);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string state_, code_;
};

// --- transitions -------------------------------------------------------------------------

// Appended, so it is evaluated last out of its source state. A second transition out of the
// same state with the condition "default" is `EditError::DuplicateDefault`, which is what
// `FsmEngine::compile` reports for it.
class AddTransition final : public FsmCommand {
public:
    AddTransition(std::string process_model, process::TransitionDef transition);
    AddTransition(std::string process_model, std::string from, std::string to, std::string condition);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    process::TransitionDef t_;
};

// Transitions are addressed by position, not by name: a name is optional in `FsmDef` and the
// position is the thing that matters, so a command that took a name would be a command that
// cannot delete the second of two unnamed transitions.
class DeleteTransition final : public FsmCommand {
public:
    DeleteTransition(std::string process_model, std::size_t index);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::size_t index_ = 0;
};

class SetTransitionCondition final : public FsmCommand {
public:
    SetTransitionCondition(std::string process_model, std::size_t index, std::string condition);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::size_t index_ = 0;
    std::string condition_;
};

class SetTransitionExecutive final : public FsmCommand {
public:
    SetTransitionExecutive(std::string process_model, std::size_t index, std::string executive);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::size_t index_ = 0;
    std::string executive_;
};

// --- the author's own code ---------------------------------------------------------------
//
// THE WHOLE OF A BLOCK, AS ONE EDIT. These three are what a code window commits through, and
// each of them is one undo entry for however much was typed: the character-level history lives
// in `CodeBuffer` and never reaches this stack (`code_buffer.hpp` says why, with the measurement
// that makes it necessary rather than tidy).
//
// They are three commands and not one because they address three different things - a state by
// name, a transition by position, the model itself - and because an author editing a state's
// enter block and then the model's function block has made two edits and expects two undos.
//
// None of them parses the text. `generate.hpp` refuses five structural things about a model and
// nothing about the author's code, for the reason this layer refuses nothing about it either:
// checking it here would mean a second C++ front end that disagrees with the one that compiles
// it. Text equal to what is stored is `EditError::NothingToDo`.

// A state's enter or exit body. `block` must be `StateEnter` or `StateExit`; anything else is
// `EditError::KindInvalid` rather than a guess at what the caller meant.
class SetStateCode final : public FsmCommand {
public:
    SetStateCode(std::string process_model, std::string state, CodeBlock block, std::string code);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::string state_;
    CodeBlock block_ = CodeBlock::StateEnter;
    std::string code_;
};

// A transition's condition or executive body. `block` must be `TransitionCondition` or
// `TransitionExecutive`. Addressed by position, like every other transition command.
class SetTransitionCode final : public FsmCommand {
public:
    SetTransitionCode(std::string process_model, std::size_t index, CodeBlock block,
                      std::string code);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::size_t index_ = 0;
    CodeBlock block_ = CodeBlock::TransitionCondition;
    std::string code_;
};

// One of the six model-wide blocks. Four of them (`Header`, `Function`, `Diagnostic`,
// `Termination`) are one string in `FsmDef` and are stored exactly as typed.
//
// THE OTHER TWO ARE A LIST, AND THAT COSTS A NORMALISATION. `state_vars` and `temp_vars` are a
// `std::vector<std::string>`, one declaration per entry, because that is what the generator
// emits one member from. A window edits them as text, so the text is split at newlines and the
// lines that hold nothing but whitespace are DROPPED - an empty entry would be an empty
// declaration, which the generator would emit as a blank line in a class body and which no
// author means by pressing Return twice. The consequence to know: the blank lines an author
// leaves between groups of declarations do not survive a commit, and the window shows that the
// moment the document answers. Nothing else about the text is touched - not the indentation, not
// a trailing comment, not the order.
class SetModelBlock final : public FsmCommand {
public:
    SetModelBlock(std::string process_model, CodeBlock block, std::string code);
    std::string describe() const override;

    // The text as it will be STORED, which for the two list blocks is not the text that was
    // given. A window puts this back into its buffer after a commit so that what it shows is
    // what the document holds - the rule every field in this interface obeys.
    static std::string normalised(CodeBlock block, const std::string& code);

protected:
    EditError edit(process::FsmDef& def) override;

private:
    CodeBlock block_ = CodeBlock::Header;
    std::string code_;
};

// Moves one transition to another position in the evaluation order. `to` is the index the
// transition ends up at AFTER the move, which is what a list widget reports when a row is
// dragged, and it is its own inverse: moving it back from `to` to `from` restores the order.
class ReorderTransition final : public FsmCommand {
public:
    ReorderTransition(std::string process_model, std::size_t from, std::size_t to);
    std::string describe() const override;

protected:
    EditError edit(process::FsmDef& def) override;

private:
    std::size_t from_ = 0, to_ = 0;
};

}  // namespace netlab::ui
