// The text of ONE author block while it is being edited, and its own undo stack.
//
// WHY THIS EXISTS AT ALL, AND WHY IT IS NOT THE DOCUMENT'S UNDO STACK. A block of an authored
// process model reaches the model as ONE command - `SetStateCode`, `SetTransitionCode`,
// `SetModelBlock` - when the editor commits. Typing in the window does not touch the document:
// four hundred keystrokes would be four hundred `Command`s on the stack that owns the whole
// project, each of them carrying a copy of the process model's previous state table (measured at
// 334 KiB on a 200-state machine, `ui-core.md` section 9), and an undo of the user's last edit
// would undo one character. So character-level history lives HERE, in the editor, and the
// document learns about the block once. It is the same separation the project canvas already
// makes for a drag, arrived at for the same reason.
//
// WHAT IT IS NOT. It is not a text widget and it is not a rope: it is a `std::string` plus a
// list of the spans that were replaced in it. An author block is the body of one state's
// executive - tens of lines in the reference's own library, 270 on the largest state of its
// Ethernet MAC - so an O(n) splice per keystroke is a few microseconds and a data structure that
// hid that would be a data structure nobody could check. Section 9 of `ui-core.md` carries the
// measurement for a block two orders of magnitude larger than any real one.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace netlab::ui {

// One replacement, which is the only edit there is: `removed` was at `pos` and `inserted` is
// there now. An insert is `removed` empty, an erase is `inserted` empty. Undoing it puts
// `removed` back; redoing it puts `inserted` back.
struct CodeChange {
    std::size_t pos = 0;
    std::string removed;
    std::string inserted;

    std::size_t footprint() const {
        return sizeof(CodeChange) + removed.capacity() + inserted.capacity();
    }
};

class CodeBuffer {
public:
    CodeBuffer() = default;
    explicit CodeBuffer(std::string text) { load(std::move(text)); }

    // --- the document's value --------------------------------------------------------------

    // Puts the document's text in. This is NOT an edit: the history is cleared, the buffer is
    // not dirty, and nothing here can be undone back to what was shown before. It is what the
    // window does when it opens, and what it does when the document changed under a buffer that
    // had nothing uncommitted in it.
    void load(std::string text);

    // The document now holds exactly what this buffer holds. Clears the dirty flag and KEEPS the
    // undo history: an author who commits and then presses undo means "take that back", and
    // losing the history at a commit would make the one gesture that is safe the one that costs
    // the most.
    void mark_committed() { committed_ = text_; }

    const std::string& text() const { return text_; }
    const std::string& committed() const { return committed_; }
    // Whether the buffer holds something the document does not. The commit path asks this first:
    // text equal to what is stored is not an edit, which is the rule every field in this
    // interface obeys.
    bool dirty() const { return text_ != committed_; }

    // --- editing -----------------------------------------------------------------------------

    // All three clamp rather than refuse: a position past the end is the end, and a length past
    // the end is the rest. A caller is a text widget reporting what it already did, so refusing
    // would leave the widget and the buffer disagreeing - which is the one state neither of them
    // can recover from.
    void insert(std::size_t pos, std::string_view s) { replace(pos, 0, s); }
    void erase(std::size_t pos, std::size_t len) { replace(pos, len, {}); }
    void replace(std::size_t pos, std::size_t len, std::string_view s);

    // Takes a whole new text - which is what a text widget can report - and records the ONE
    // minimal span that differs: the common prefix and the common suffix are found and what is
    // between them is the change. False when nothing differs, and then nothing is recorded.
    //
    // One span and not a diff: two edits in one notification (a replace-all, a paste over a
    // selection in two places) collapse into the single span that covers both, which is correct
    // and merely coarse. A real diff would buy a tidier undo for a gesture no editor makes.
    bool set_text(std::string_view next);

    // --- undo --------------------------------------------------------------------------------

    bool can_undo() const { return done_ > 0; }
    bool can_redo() const { return done_ < history_.size(); }
    // True when something was undone (redone). The caret is then where the reinstated text ends.
    bool undo();
    bool redo();
    std::size_t undo_depth() const { return done_; }
    std::size_t redo_depth() const { return history_.size() - done_; }

    // Where the caret belongs after the last edit, undo or redo: the end of what was put in.
    // A text widget that has just been handed `text()` moves its cursor here, so that an undo of
    // a word typed ten lines up scrolls to that word rather than leaving the view where it was.
    std::size_t caret() const { return caret_; }

    // Ends the current run of typing, so that the next keystroke starts a new undo entry. The
    // window calls it when the caret is moved by hand, when the window loses the focus and at a
    // commit: a run is "characters typed at one place without interruption", and the interruption
    // is the only thing this buffer cannot see for itself.
    void break_run() { open_ = false; }

    // --- what the history costs ----------------------------------------------------------------

    // The sum of the spans the history is holding, plus the text itself. The window shows nothing
    // of this; it is here because an editor that runs out of memory because of its own undo stack
    // is the failure this number exists to prevent, and because `ui::Document` already answers the
    // same question the same way.
    std::size_t footprint() const;
    // 8 MiB, which is about 130 copies of the largest author block in the reference's own library
    // and about 8000 of a typical one. The OLDEST entries are forgotten when it is exceeded, the
    // way the document's own history budget works, and `forgotten()` counts them.
    static constexpr std::size_t kDefaultBudgetBytes = 8u << 20;
    void set_budget(std::size_t bytes);
    std::size_t budget() const { return budget_; }
    std::size_t forgotten() const { return forgotten_; }

    // --- lines ----------------------------------------------------------------------------------
    //
    // 1-based, because every compiler, every `#line` directive and every status bar in this
    // product counts lines from one. A text with no newline in it is one line; a text ending in a
    // newline has an empty last line, which is what a text widget shows and what a compiler counts.

    std::size_t line_count() const;
    std::size_t line_of(std::size_t offset) const;
    std::size_t column_of(std::size_t offset) const;
    // The offset the given line starts at; the text's size for a line past the end.
    std::size_t offset_of_line(std::size_t line) const;
    // The offset of (line, column), clamped into the line: this is how a diagnostic at
    // "line 3, column 16" becomes a place a widget can put a mark.
    std::size_t offset_of(std::size_t line, std::size_t column) const;

private:
    void push(CodeChange c);
    void trim();

    std::string text_;
    std::string committed_;
    std::vector<CodeChange> history_;
    // How many entries of `history_` have been applied: everything before it can be undone,
    // everything from it can be redone. A new edit truncates the rest, which is what every undo
    // stack in this product does.
    std::size_t done_ = 0;
    // Whether the newest entry is still taking keystrokes. A run merges a typed character into
    // the entry before it; `break_run` and anything that is not a continuation closes it.
    bool open_ = false;
    std::size_t caret_ = 0;
    std::size_t budget_ = kDefaultBudgetBytes;
    std::size_t forgotten_ = 0;
};

}  // namespace netlab::ui
