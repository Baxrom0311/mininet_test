#include "netlab/ui/document.hpp"

#include <utility>
#include <vector>

#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_layout.hpp"
#include "netlab/ui/node_layout.hpp"

namespace netlab::ui {
namespace {

// Gives every module that has no stored position the one the layout engine computes for it.
//
// This is the second half of the geometry decision of `sim/docs/model-authoring.md` 4a: the
// computed layout is the arrangement a model read out of a document that predates positions is
// GIVEN, once, so that from the moment the document exists in memory every module it holds has a
// position of its own and the author starts from a readable diagram rather than from nothing.
//
// It is here rather than in `model::load_file` because the arrangement belongs to the editor: the
// simulator, `netlab dump` and `netlab pack` have no use for a coordinate, and nothing in
// `sim/modules/model` should know how a module is drawn. It is a free function in this
// translation unit rather than anything public, because `sim/ui/core` hands no editor a non-const
// `model::Model`: an editor that wants this runs `ui::ArrangeNodeModel`.
//
// Modules that ALREADY carry a position keep it, which is what makes the arrangement per module.
std::size_t arrange_unpositioned(model::Model& m) {
    std::size_t given = 0;
    for (model::NodeModel& nm : m.node_models) {
        bool any = false;
        for (const model::Module& mod : nm.modules) {
            if (!mod.has_position) { any = true; break; }
        }
        if (!any) continue;
        const std::vector<Point> want = computed_module_positions(m, nm.name);
        if (want.size() != nm.modules.size()) continue;  // cannot happen; not worth guessing at
        for (std::size_t i = 0; i < nm.modules.size(); ++i) {
            if (nm.modules[i].has_position) continue;
            nm.modules[i].x = want[i].x;
            nm.modules[i].y = want[i].y;
            nm.modules[i].has_position = true;
            ++given;
        }
    }
    // The in-memory document now holds what only a minor-1 file can carry, so it says so. The
    // writer stamps the current minor whatever this field holds; what this keeps honest is
    // `netlab dump` of such a model and the loader's own version-and-fields agreement rule.
    if (given > 0 && m.format_minor < model::kModulePositionMinor) {
        m.format_minor = model::kFormatMinor;
    }

    // And the same for a state machine, out of the same decision. The state table is a value tree
    // rather than a record, so this goes through the codec: decode, fill, encode.
    for (model::ProcessModel& pm : m.process_models) {
        const auto def = decode_fsm(pm);
        // A table this build cannot read is LEFT ALONE. It is the editor's business to complain
        // about it, and re-encoding what was not understood would destroy it - which is the same
        // reason the codec refuses a version it does not know instead of guessing.
        if (!def.has_value()) continue;
        // No states is either an empty compound - a process model with no machine at all, whose
        // bytes must not change - or a machine with nothing in it. Neither has anything to place.
        if (def->states.empty()) continue;
        bool any = false;
        for (const process::StateDef& s : def->states) {
            if (!s.has_position) { any = true; break; }
        }
        if (!any) continue;
        process::FsmDef placed = *def;
        const std::vector<Point> want = computed_state_positions(placed);
        if (want.size() != placed.states.size()) continue;
        for (std::size_t i = 0; i < placed.states.size(); ++i) {
            if (placed.states[i].has_position) continue;
            placed.states[i].x = want[i].x;
            placed.states[i].y = want[i].y;
            placed.states[i].has_position = true;
            ++given;
        }
        pm.state_table = encode_fsm(placed);
    }
    return given;
}

}  // namespace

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
    // A document written before module positions existed is given the computed arrangement here,
    // ONCE, on the way in. The document is NOT marked modified by it: opening a file is not an
    // edit, and a tool that claims unsaved changes because somebody looked at a diagram is the
    // defect `sim/docs/ui-process.md` 3 named when it refused stored geometry in the first place.
    // The arrangement rides along with the next save the user makes for a reason of their own.
    const std::size_t given = arrange_unpositioned(*m);
    Document d(std::move(*m), path);
    d.arranged_on_open_ = given;
    return d;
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
