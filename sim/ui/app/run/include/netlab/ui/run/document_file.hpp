// The one thing a run needs that `DocumentHost` deliberately does not say: where the document
// is on disk.
//
// `sim/docs/ui-frame.md` section 1 is clear that an editor "never learns where one is", and that
// rule is right for every editor that edits the model - a canvas that knew the file name would
// be a canvas that could save, and then saving would be implemented twice. But a RUN reads a
// FILE: `netlab run <model.nlm>` is another process, and a model that is only in this process's
// memory is a model it cannot see. So the run editor needs three facts, and it gets them
// INJECTED rather than taken:
//
//   * where the document was saved,
//   * whether what is in memory still matches it,
//   * and a way to ask the frame to save it - which is the frame's own `File > Save` path,
//     dialogs and error reporting included, not a second writer.
//
// They are `std::function`s for the same reason `MainWindow`'s choosers are (ui-frame.md 5.1):
// a headless test replaces them, and nothing here reaches a modal dialog by any other route.
// The default refuses, with a sentence, so a run editor someone forgot to wire up says why
// instead of running a file that is not there.
#pragma once

#include <functional>
#include <string>

namespace netlab::ui::run {

struct DocumentFile {
    // The path the document was last saved to, or "" when it has never been saved.
    std::function<std::string()> path = [] { return std::string(); };
    // Whether the document in memory differs from that file. A document that has never been
    // saved is modified by definition.
    std::function<bool()> modified = [] { return true; };
    // Save it. True means the document is on disk and matches memory afterwards; false means the
    // user cancelled or the save failed, and the caller must not run. The frame's `do_save()`
    // has exactly this shape, which is not a coincidence.
    std::function<bool()> save = [] { return false; };
    // Why a save is impossible, for the editor to show when `save` keeps returning false and
    // there is nothing else to say. Empty = the frame reported it itself.
    std::string cannot_save_reason;
};

}  // namespace netlab::ui::run
