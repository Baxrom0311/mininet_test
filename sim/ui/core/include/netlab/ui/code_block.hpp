// WHICH block of an authored process model an editor window is open on, how its text is read out
// of the document, and what committing it costs.
//
// Everything here is Qt-free and tested headlessly. The window in `sim/ui/app/process` owns the
// widget, the gutter and the colours; it owns none of the rules below, which is what keeps "an
// editor that loses an author's work" a thing a test can catch.
//
// A BLOCK IS NAMED, NEVER POINTED AT. `CodeBlockRef` carries the process model's name and the
// state's name, the way every selection in this interface does, because the thing the window is
// open on can be deleted from the diagram behind it while it is open. A transition has no name
// to carry - `TransitionDef::name` is optional and the command set addresses a transition by its
// position - so it is held by index AND by a fingerprint of what it looked like, and the commit
// refuses when the index no longer points at that transition. That is the same handle, and the
// same check, that the process editor's panel already uses for the transition it is loaded for.
#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

#include "netlab/model/model.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/process/generate.hpp"
#include "netlab/ui/command.hpp"

namespace netlab::ui {

// The ten places an author's code lives in a process model: the four that belong to one state or
// one transition, and the six model-wide ones the reference's own editor carries a button each
// for (state variables, temporary variables, header, function, diagnostic, termination).
enum class CodeBlock : std::uint8_t {
    StateEnter = 0,
    StateExit,
    TransitionCondition,
    TransitionExecutive,
    Header,
    StateVars,
    TempVars,
    Function,
    Diagnostic,
    Termination,
};

// For a window title and a status line: "enter", "state variables", "termination block".
std::string_view to_string(CodeBlock b);

bool is_state_block(CodeBlock b);
bool is_transition_block(CodeBlock b);
bool is_model_block(CodeBlock b);

// The generator's own name for the same place, which is what a `BlockSpan` carries and therefore
// what a compiler diagnostic resolves to. Not every `BlockKind` has a `CodeBlock`: they are the
// same ten today, and the conversion is total in both directions, but it is a function rather
// than a cast so that a kind added to the generator does not silently become the wrong block.
process::BlockKind kind_of(CodeBlock b);
// The block a generated span belongs to.
CodeBlock block_of(process::BlockKind k);

struct CodeBlockRef {
    std::string process_model;
    CodeBlock block = CodeBlock::Header;
    // The state, for a state block. Empty is a legal state name in the format (`check_name` will
    // not make one, but a table another tool wrote can hold one), so emptiness never means "no
    // state" here: the block kind says which fields are read.
    std::string state;
    // The transition's position, for a transition block, and what it looked like when the window
    // was opened. An empty fingerprint means "do not check", which only a test wants.
    std::size_t transition = 0;
    std::string fingerprint;

    // Fingerprint EXCLUDED, on purpose: two windows on the same transition of the same model are
    // the same window, even if one of them was opened before an edit that changed its condition.
    bool same_block(const CodeBlockRef& o) const {
        return process_model == o.process_model && block == o.block && state == o.state &&
               (!is_transition_block(block) || transition == o.transition);
    }
};

// What identifies a transition when it has no name: its endpoints, its condition and its
// executive. Not unique - two identical transitions out of one state are a legal table - and it
// does not need to be: it is used to notice that the index now points at something ELSE, and two
// transitions that are equal in every field are interchangeable for every purpose an editor has.
std::string transition_fingerprint(const process::TransitionDef& t);

// THE ARROW ALONE: where the transition goes from and to, which is what an author is looking at
// on the diagram. A code window open on a transition is REBOUND by this rather than orphaned when
// its fingerprint stops matching: renaming the transition's condition in the panel changes the
// fingerprint and leaves the arrow exactly where it was, and orphaning a window because of that
// would be the editor losing work over a rename. Two transitions with the same endpoints are the
// same arrow to this function, which is as much as a picture can distinguish.
std::string transition_arrow(const process::TransitionDef& t);
// The arrow part of a fingerprint, so that a ref whose fingerprint has gone stale can still say
// which arrow it was taken on.
std::string arrow_of_fingerprint(std::string_view fingerprint);

// "my_mac / idle / enter" - model, then owner, then block, which is the order the reference's own
// window titles its blocks in and the only thing that keeps several open windows apart.
std::string code_block_title(const CodeBlockRef& ref);

// Why a block could not be read or committed. `error` is the document layer's own vocabulary so
// that a caller can treat it like any other refusal; `message` is the sentence a person reads,
// and it NAMES THE STATE, because "no such object" does not tell an author which of their three
// open windows is the orphaned one.
struct CodeBlockError {
    EditError error = EditError::Ok;
    std::string message;
};

// The text the document holds for this block. Fails when the process model, the state or the
// transition is not there - which is exactly the window's "the state I am open on has gone".
std::expected<std::string, CodeBlockError> read_code_block(const model::Model& m,
                                                           const CodeBlockRef& ref);

// The ONE command that puts an edited block into the document, or why it cannot be put there.
//
// THE HOLE CASE. A state can be deleted in the diagram while an editor on its enter block is
// open. The commit is then refused, with the state named, and the caller keeps the window open
// and the text in it: the alternative - recreating the state, or dropping the text - is either a
// change the author did not ask for or work lost in silence. This is the check the design asks
// for, and it is here rather than in the command because the command's answer (`NoSuchObject`)
// cannot say which name it did not find.
//
// It returns a command even when the text equals what the document holds; the command then
// answers `EditError::NothingToDo`, which is success with nothing to report. The caller may ask
// `CodeBuffer::dirty()` first and save itself the allocation.
std::expected<CommandPtr, CodeBlockError> commit_code_block(const model::Model& m,
                                                            const CodeBlockRef& ref,
                                                            const std::string& text);

// --- when a block is committed --------------------------------------------------------------
//
// OPEN ITEM 7 OF sim/docs/model-authoring.md, DECIDED: ALL THREE GESTURES COMMIT, AND A REFUSED
// COMMIT NEVER CLOSES THE WINDOW. The reasoning is in that document; the two answers are here,
// as functions, so that the rule is tested rather than spread through a widget's event handlers.
enum class CommitTrigger : std::uint8_t {
    // The author asked: the Apply action, or Ctrl+Return.
    Apply = 0,
    // The window stopped being the active one - the author went back to the diagram, or to
    // another block of the same model.
    FocusLost,
    // The window is closing.
    WindowClosing,
};

std::string_view to_string(CommitTrigger t);

// True for all three. See the decision above.
bool commits_on(CommitTrigger t);

// Whether the gesture may still complete when the commit was REFUSED. False for all three, which
// only `WindowClosing` can act on: a window whose commit was refused stays open, holding the
// text, with the reason in its status bar.
bool proceeds_after_refusal(CommitTrigger t);

}  // namespace netlab::ui
