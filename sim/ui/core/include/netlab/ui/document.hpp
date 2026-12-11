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

    bool can_undo() const { return !done_.empty(); }
    bool can_redo() const { return !undone_.empty(); }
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

    // A document is "clean" when what is on disk matches what is in memory. Undoing back to the
    // point the document was last saved at makes it clean again rather than leaving it modified,
    // which is what a user means by undoing their way back to where they started.
    void mark_saved();

private:
    void revalidate();

    model::Model model_;
    std::string path_;
    bool modified_ = false;
    Validity validity_;
    Selection selection_;
    std::vector<CommandPtr> done_;
    std::vector<CommandPtr> undone_;
    // How many commands deep the stack was when the document was last saved. `-1` means the
    // document has never been saved and never matched a file.
    std::ptrdiff_t saved_depth_ = 0;
};

}  // namespace netlab::ui
