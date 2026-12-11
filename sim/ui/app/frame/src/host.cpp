#include "netlab/ui/frame/host.hpp"

#include <utility>

namespace netlab::ui::frame {

Document new_document() {
    model::Model m;
    m.name = "untitled";
    return Document(std::move(m));
}

void FrameHost::announce(ChangeScope scope) const {
    if (observer_) observer_(scope);
}

EditError FrameHost::submit(CommandPtr command) {
    const EditError e = doc_.run(std::move(command));
    // A refused edit changed nothing, so nothing is announced: an editor that has just been told
    // "no" by the return value should not also be told to rebuild itself.
    if (e == EditError::Ok) announce(ChangeScope::Edited);
    return e;
}

EditError FrameHost::submit_coalescing(CommandPtr command) {
    const EditError e = doc_.run_coalescing(std::move(command));
    // Exactly `submit`'s rule: a refused edit changed nothing, so nothing is announced. An
    // absorbed edit DID change the model even though it added no entry to the history, so it is
    // announced like any other - every other view has to see the node move.
    if (e == EditError::Ok) announce(ChangeScope::Edited);
    return e;
}

bool FrameHost::undo() {
    if (!doc_.undo()) return false;
    announce(ChangeScope::Edited);
    return true;
}

bool FrameHost::redo() {
    if (!doc_.redo()) return false;
    announce(ChangeScope::Edited);
    return true;
}

void FrameHost::reset(Document doc) {
    doc_ = std::move(doc);
    announce(ChangeScope::Reloaded);
}

std::expected<void, model::Error> FrameHost::save() {
    std::expected<void, model::Error> r = doc_.save();
    if (r.has_value()) announce(ChangeScope::Metadata);
    return r;
}

std::expected<void, model::Error> FrameHost::save_as(const std::string& path) {
    std::expected<void, model::Error> r = doc_.save_as(path);
    if (r.has_value()) announce(ChangeScope::Metadata);
    return r;
}

}  // namespace netlab::ui::frame
