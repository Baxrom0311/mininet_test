// What the frame offers an editor, and nothing else.
//
// `DocumentHost` is the whole of an editor's access to the document, and it is deliberately
// three functions wide: read the model, read what the validator says about it, and submit an
// edit. There is no non-const `model::Model&` anywhere in this interface, and no way to reach
// the `ui::Document` behind it, so "an editor must not mutate the model" is not a rule an editor
// author has to remember - it is a thing the type system does not let them express.
//
// Nothing in this header is Qt, so an editor's rules can be tested without a widget and the
// frame's own test host (tests/test_inspector.cpp) is eleven lines.
#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <utility>

#include "netlab/model/model.hpp"
#include "netlab/ui/command.hpp"
#include "netlab/ui/document.hpp"

namespace netlab::ui::frame {

// How much moved under an editor. An editor is told which, because repainting a canvas of ten
// thousand items for every keystroke in a property sheet is the difference between a tool that
// feels alive and one that does not.
enum class ChangeScope : std::uint8_t {
    // One command was applied, undone or redone. The model is the same model it was: object
    // identities and everything an editor cached about them still mean what they meant.
    Edited = 0,
    // The document itself was replaced - a file was opened, or a new one started. Every cached
    // index, name and item an editor holds is stale and must be rebuilt from scratch.
    Reloaded,
    // Nothing in the model changed; only what is saved to disk did (the path, or the modified
    // flag). An editor almost always ignores this.
    Metadata,
};

// A brand-new, empty document. Not a default-constructed `model::Model`: the validator requires
// a model to have a name, so an unnamed one would open already complaining, which is exactly the
// nagging the status area exists to avoid.
Document new_document();

class DocumentHost {
public:
    virtual ~DocumentHost() = default;

    DocumentHost() = default;
    DocumentHost(const DocumentHost&) = delete;
    DocumentHost& operator=(const DocumentHost&) = delete;

    // The document as it stands. The REFERENCE is stable for the host's whole lifetime, across
    // File > Open included, so an editor may hold on to it; the model it refers to is not, so an
    // editor may not hold on to anything inside it across a `ChangeScope::Reloaded`.
    virtual const model::Model& model() const = 0;

    // What the model validator says right now. Recomputed after every edit by the document, so
    // an editor can mark the offending object without running the validator itself.
    virtual const Validity& validity() const = 0;

    // The only way to change anything. Returns `EditError::Ok`, or why the edit did not happen;
    // on anything but `Ok` the model is exactly as it was. The editor does NOT then update
    // itself: the host calls `Editor::document_changed` on every editor, including the one that
    // submitted, so an edit looks the same whoever made it.
    virtual EditError submit(CommandPtr command) = 0;

    // The same, for every edit of one GESTURE after its first: a drag of a node emits a move per
    // mouse event, and a hundred undo steps for one drag is not what a user means by "undo
    // that". When the command already on top of the history can take this one into itself
    // (`ui::Command::absorb`), the two become one entry whose revert goes back to where the
    // gesture started.
    //
    // It is a second entry point and not something `submit` works out for itself because only
    // the view knows where a gesture begins: two deliberate drags of one node a minute apart are
    // two edits, and collapsing them because they are adjacent on the stack would take away an
    // undo step the user does want. `ui::Document::run_coalescing` is what this reaches, and the
    // decision about where a gesture starts stays with the editor that is tracking the pointer -
    // which is the only piece of the undo history an editor has any say over.
    //
    // The default is `submit`, so a host that does not want to coalesce (and every host written
    // before this existed) still compiles and still behaves: a drag is then many undo entries,
    // which is worse but never wrong.
    virtual EditError submit_coalescing(CommandPtr command) { return submit(std::move(command)); }
};

// The frame's implementation, which owns the document. An editor never sees this type: the frame
// hands it out as `DocumentHost&`. Undo, redo, save and open live here rather than on the editor
// interface because they belong to the window's menus, not to a view.
//
// Created by the owner of the window and OUTLIVING it: `main()` and every test construct the
// host first and pass it to `MainWindow`, so a widget destructor can never run against a host
// that has already gone.
class FrameHost final : public DocumentHost {
public:
    using Observer = std::function<void(ChangeScope)>;

    FrameHost() = default;
    explicit FrameHost(Document doc) : doc_(std::move(doc)) {}

    const model::Model& model() const override { return doc_.model(); }
    const Validity& validity() const override { return doc_.validity(); }
    EditError submit(CommandPtr command) override;
    EditError submit_coalescing(CommandPtr command) override;

    // --- the frame's own surface ---------------------------------------------------------

    const Document& document() const { return doc_; }

    bool undo();
    bool redo();
    // Replaces the document wholesale and announces `Reloaded`.
    void reset(Document doc);

    // Saving goes through the host rather than the window because it moves the document's
    // modified flag, which the window may not touch: the window holds a `const Document&` for
    // the same reason an editor holds a `const Model&`. Announces `Metadata` on success, which
    // changes no model data but does change the title.
    std::expected<void, model::Error> save();
    std::expected<void, model::Error> save_as(const std::string& path);

    // One observer: the window, which fans the notification out to its editors, the inspector,
    // the title and the status area. Editors do not subscribe - they are called by the frame -
    // because an observer list whose entries are widgets is a lifetime problem for no gain.
    void set_observer(Observer o) { observer_ = std::move(o); }

private:
    void announce(ChangeScope scope) const;

    Document doc_;
    Observer observer_;
};

}  // namespace netlab::ui::frame
