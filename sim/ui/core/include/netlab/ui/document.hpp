// The thing an editor has open: a model, where it came from, whether it has been changed, what
// is selected in it, and the stack of edits that can be taken back.
#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/model/model.hpp"
#include "netlab/ui/command.hpp"
#include "netlab/ui/selection.hpp"

namespace netlab::ui {

// What the model validator says about the document as it stands. Recomputed after every edit,
// because telling a user at save time that the last hour's work is invalid is the failure mode
// that makes a modelling tool unpleasant to use. An invalid document is NOT a refused edit: a
// link cannot be drawn before the node it ends on exists, so the model is allowed to be invalid
// while it is being built, and it is the document that carries the complaint.
struct Validity {
    bool valid = true;
    std::string message;  // empty when valid
    std::string object;   // where it complained, as model::Error::path gives it ("nodes[12].x")

    bool operator==(const Validity&) const = default;
};

// How much memory the undo history may hold on to before the document starts forgetting its
// OLDEST edits.
//
// Most commands remember a handful of bytes and this never comes near being reached: a thousand
// node additions and moves were measured at well under a megabyte of history. An FSM command is
// different - it keeps the process model's whole previous state table, 334 KiB of it on a
// 200-state machine - so a long afternoon in the process editor was measured at 334 MB of
// history per thousand edits, growing without end. Forgetting the oldest edits of a very long
// session is what every editor does; running out of memory because of them is not.
inline constexpr std::size_t kDefaultHistoryBudgetBytes = 256u * 1024u * 1024u;

class Document {
public:
    // An empty document, which is NOT a valid one: `model::validate` requires a model name, so
    // `validity()` says so from the start rather than from the first edit. A default-constructed
    // document that called itself valid was a flag that lied for exactly as long as the user had
    // not touched anything - the one moment they are most likely to believe it.
    Document();
    explicit Document(model::Model m, std::string path = {});

    const model::Model& model() const { return model_; }
    const std::string& path() const { return path_; }
    bool modified() const { return modified_; }
    const Validity& validity() const { return validity_; }

    // What is selected. A selection is not an edit - it goes on no undo stack, because undoing
    // a click is not something a user asks for - so a view changes it directly. What the
    // document guarantees is the other half: after every command, undo and redo, the selection
    // is pruned of objects the model no longer holds, so nothing can stay selected that is not
    // there. `prune_selection` is called for you; it is public because a view that rebuilds the
    // model some other way (a reload) wants it too.
    const Selection& selection() const { return selection_; }
    Selection& selection() { return selection_; }
    std::size_t prune_selection() { return selection_.prune(model_); }

    // Applies `c`. On success the command joins the undo stack, the redo stack is discarded, the
    // document is marked modified and validity is recomputed. On failure NOTHING changes - not
    // the model, not the stacks, not the modified flag - and the reason is returned.
    EditError run(CommandPtr c);

    // The same, for the moves AFTER the first of one gesture: a drag of a node produces a
    // command per mouse event, and a hundred undo steps for one drag is not what a user means by
    // "undo that". When the command already on top of the stack can absorb this one
    // (`Command::absorb`), the two become one entry whose revert goes back to where the gesture
    // started; otherwise this is exactly `run`.
    //
    // It is a SEPARATE entry point rather than something `run` does by itself, because only the
    // caller knows where a gesture begins: two deliberate drags of one node a minute apart are
    // two edits, and collapsing them because they happen to be adjacent on the stack would take
    // an undo step away that the user does want. A canvas calls `run` on mouse-down's first
    // move and this for the rest of the drag.
    EditError run_coalescing(CommandPtr c);

    bool can_undo() const { return !done_.empty(); }
    bool can_redo() const { return !undone_.empty(); }
    // What the history is holding, and how much it is allowed to hold. A document whose oldest
    // edits have been forgotten reports `history_forgotten() > 0`, so a view can say so rather
    // than leaving a user to wonder why undo stopped. Setting the budget applies immediately.
    std::size_t history_bytes() const;
    std::size_t history_budget() const { return history_budget_; }
    void set_history_budget(std::size_t bytes);
    std::size_t history_forgotten() const { return forgotten_; }
    // The text of the edit that undo/redo would act on, for a menu item. Empty if there is none.
    std::string undo_text() const;
    std::string redo_text() const;
    bool undo();
    bool redo();

    // Loading and saving go through `model::io`, so the file this writes is the file the
    // simulator reads: there is no second representation of a network anywhere in the interface.
    static std::expected<Document, model::Error> open(const std::string& path);
    std::expected<void, model::Error> save();
    std::expected<void, model::Error> save_as(const std::string& path);

    // How many modules were given a starting arrangement when this document was opened, because
    // the file carried no position for them (`sim/docs/model-authoring.md` 4a). Zero for a
    // document written by this build, and zero for a document that was never read from a file. A
    // view can say so; a test asserts it. It is NOT a modification - see `open`.
    std::size_t arranged_on_open() const { return arranged_on_open_; }

    // A document is "clean" when what is on disk matches what is in memory. Undoing back to the
    // point the document was last saved at makes it clean again rather than leaving it modified,
    // which is what a user means by undoing their way back to where they started.
    void mark_saved();

private:
    void revalidate();
    void push(CommandPtr c);                      // an applied command joins the history
    void after_edit(std::ptrdiff_t depth_before); // what every edit does to the rest of the state
    // Drops the oldest edits until the history fits its budget. The newest are kept: undo is
    // asked for backwards from now.
    void trim_history();

    model::Model model_;
    std::string path_;
    bool modified_ = false;
    Validity validity_;
    Selection selection_;
    // A command and what it was measured to be holding. They are one object rather than two
    // parallel lists on purpose: nothing can push to one and forget the other, and what the
    // history costs is then a sum over the stacks rather than a running total that could drift
    // away from them. The footprint is taken once, when the command is pushed - asking a command
    // again after its revert has handed its contents back would give a different answer.
    struct Entry {
        CommandPtr command;
        std::size_t cost = 0;
    };
    std::vector<Entry> done_;
    std::vector<Entry> undone_;
    std::size_t history_budget_ = kDefaultHistoryBudgetBytes;
    std::size_t forgotten_ = 0;
    // How many commands deep the stack was when the document was last saved. `-1` means the
    // document has never been saved and never matched a file.
    std::ptrdiff_t saved_depth_ = 0;
    std::size_t arranged_on_open_ = 0;
};

}  // namespace netlab::ui
