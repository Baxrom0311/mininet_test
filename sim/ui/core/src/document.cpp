#include "netlab/ui/document.hpp"

#include <utility>

namespace netlab::ui {

Document::Document() { revalidate(); }

Document::Document(model::Model m, std::string path)
    : model_(std::move(m)), path_(std::move(path)) {
    revalidate();
}

void Document::revalidate() {
    const std::expected<void, model::Error> r = model::validate(model_);
    if (r.has_value()) {
        validity_ = Validity{};
        return;
    }
    validity_.valid = false;
    validity_.message = r.error().message;
    validity_.object = r.error().path;
}

EditError Document::run(CommandPtr c) {
    if (!c) return EditError::NoSuchObject;
    const EditError e = c->apply(model_);
    if (e != EditError::Ok) return e;  // the command left the model alone, so nothing else moves
    push(std::move(c));
    return EditError::Ok;
}

EditError Document::run_coalescing(CommandPtr c) {
    if (!c) return EditError::NoSuchObject;
    const EditError e = c->apply(model_);
    if (e != EditError::Ok) return e;
    if (!done_.empty() && done_.back().command->absorb(*c)) {
        // The model already holds what `c` did, and the entry under it now describes the whole
        // gesture, so `c` itself is dropped instead of becoming a second undo step. The depth
        // below the top is what a save has to be compared against: the command at the top is not
        // the one that was there when the save happened.
        done_.back().cost = done_.back().command->footprint();  // it carries more now
        after_edit(static_cast<std::ptrdiff_t>(done_.size()) - 1);
        return EditError::Ok;
    }
    push(std::move(c));
    return EditError::Ok;
}

void Document::push(CommandPtr c) {
    // Measured BEFORE the push: the new command will sit at this depth, so a save recorded any
    // deeper than it was on the branch this edit has just discarded and can never be undone back
    // to. A save at exactly this depth is the state we are editing from and survives. Comparing
    // after the push instead is off by one, and the document then calls itself unmodified while
    // holding something no file contains - which the test for it caught.
    const std::ptrdiff_t depth_before = static_cast<std::ptrdiff_t>(done_.size());
    const std::size_t cost = c->footprint();
    done_.push_back(Entry{std::move(c), cost});
    after_edit(depth_before);
}

void Document::after_edit(std::ptrdiff_t depth_before) {
    undone_.clear();  // a new edit discards the branch the redo stack was on
    if (saved_depth_ > depth_before) saved_depth_ = -1;
    trim_history();
    modified_ = saved_depth_ != static_cast<std::ptrdiff_t>(done_.size());
    revalidate();
    prune_selection();
}

std::size_t Document::history_bytes() const {
    std::size_t total = 0;
    for (const Entry& e : done_) total += e.cost;
    for (const Entry& e : undone_) total += e.cost;
    return total;
}

void Document::trim_history() {
    std::size_t total = history_bytes();
    // The oldest end goes first, and at least one edit always stays: a document that could not
    // undo the edit just made would be worse than one that forgets this morning's.
    while (total > history_budget_ && done_.size() > 1) {
        total -= done_.front().cost;
        done_.erase(done_.begin());
        ++forgotten_;
        // Every depth in the history has just moved down by one. The save point moves with it,
        // and a save point that falls off the bottom can never be returned to, which is exactly
        // what `-1` means.
        if (saved_depth_ >= 0) --saved_depth_;
    }
    // Then the far end of the redo branch, which is the least likely to be asked for.
    while (total > history_budget_ && !undone_.empty()) {
        total -= undone_.front().cost;
        undone_.erase(undone_.begin());
        ++forgotten_;
    }
}

void Document::set_history_budget(std::size_t bytes) {
    history_budget_ = bytes;
    trim_history();
    modified_ = saved_depth_ != static_cast<std::ptrdiff_t>(done_.size());
}

std::string Document::undo_text() const {
    return done_.empty() ? std::string{} : done_.back().command->describe();
}

std::string Document::redo_text() const {
    return undone_.empty() ? std::string{} : undone_.back().command->describe();
}

bool Document::undo() {
    if (done_.empty()) return false;
    Entry e = std::move(done_.back());
    done_.pop_back();
    e.command->revert(model_);
    undone_.push_back(std::move(e));  // the same command on the other stack: the total is the same
    modified_ = saved_depth_ != static_cast<std::ptrdiff_t>(done_.size());
    revalidate();
    prune_selection();
    return true;
}

bool Document::redo() {
    if (undone_.empty()) return false;
    Entry e = std::move(undone_.back());
    undone_.pop_back();
    // This command applied once already at this exact point in the history, so it applies again.
    // If it somehow does not, the stack would be lying about what the model holds, so the
    // command is dropped rather than pushed back onto the done stack.
    if (e.command->apply(model_) != EditError::Ok) {
        // The whole redo stack goes, not just this command. The commands still on it were
        // recorded AFTER this one, so re-applying any of them now would put the model through a
        // history it never had - and a stack that is wrong about what the model holds is worse
        // than a Redo menu item that has gone grey.
        undone_.clear();
        revalidate();
        return false;
    }
    done_.push_back(std::move(e));
    modified_ = saved_depth_ != static_cast<std::ptrdiff_t>(done_.size());
    revalidate();
    prune_selection();
    return true;
}

void Document::mark_saved() {
    saved_depth_ = static_cast<std::ptrdiff_t>(done_.size());
    modified_ = false;
}

std::expected<Document, model::Error> Document::open(const std::string& path) {
    std::expected<model::Model, model::Error> m = model::load_file(path);
    if (!m.has_value()) return std::unexpected(m.error());
    return Document(std::move(*m), path);
}

std::expected<void, model::Error> Document::save() {
    const std::expected<void, model::Error> r = model::write_file(model_, path_);
    if (!r.has_value()) return r;
    mark_saved();
    return {};
}

std::expected<void, model::Error> Document::save_as(const std::string& path) {
    const std::expected<void, model::Error> r = model::write_file(model_, path);
    if (!r.has_value()) return r;
    path_ = path;
    mark_saved();
    return {};
}

}  // namespace netlab::ui
