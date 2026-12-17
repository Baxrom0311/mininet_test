#include "netlab/ui/code_buffer.hpp"

#include <algorithm>

namespace netlab::ui {
namespace {

// Whether `next` continues the run that `prev` is: one more character typed where the last one
// went, or one more character rubbed out immediately before the last one that went.
//
// A newline never continues a run, in either direction. That is a deliberate choice and the one
// an author notices: it makes an undo of a paragraph of typing stop at the end of each line
// rather than swallowing the whole block, which is what every editor a person has used does.
bool continues(const CodeChange& prev, const CodeChange& next) {
    const bool typing = prev.removed.empty() && next.removed.empty() && next.inserted.size() == 1 &&
                        next.inserted[0] != '\n' && !prev.inserted.empty() &&
                        prev.inserted.back() != '\n' && next.pos == prev.pos + prev.inserted.size();
    const bool rubbing_out = prev.inserted.empty() && next.inserted.empty() &&
                             next.removed.size() == 1 && next.removed[0] != '\n' &&
                             !prev.removed.empty() && next.pos + next.removed.size() == prev.pos;
    return typing || rubbing_out;
}

}  // namespace

void CodeBuffer::load(std::string text) {
    text_ = std::move(text);
    committed_ = text_;
    history_.clear();
    done_ = 0;
    open_ = false;
    forgotten_ = 0;
    caret_ = 0;
}

void CodeBuffer::replace(std::size_t pos, std::size_t len, std::string_view s) {
    pos = std::min(pos, text_.size());
    len = std::min(len, text_.size() - pos);
    if (len == 0 && s.empty()) return;  // nothing happened, so nothing is recorded

    CodeChange c;
    c.pos = pos;
    c.removed = text_.substr(pos, len);
    c.inserted = std::string(s);
    text_.replace(pos, len, s);
    caret_ = pos + s.size();
    push(std::move(c));
}

bool CodeBuffer::set_text(std::string_view next) {
    if (next == text_) return false;
    const std::size_t old_n = text_.size();
    const std::size_t new_n = next.size();
    std::size_t head = 0;
    while (head < old_n && head < new_n && text_[head] == next[head]) ++head;
    std::size_t tail = 0;
    while (tail < old_n - head && tail < new_n - head &&
           text_[old_n - 1 - tail] == next[new_n - 1 - tail]) {
        ++tail;
    }
    replace(head, old_n - head - tail, next.substr(head, new_n - head - tail));
    return true;
}

void CodeBuffer::push(CodeChange c) {
    history_.resize(done_);  // a new edit discards the redo branch
    if (open_ && !history_.empty() && continues(history_.back(), c)) {
        CodeChange& prev = history_.back();
        if (c.removed.empty()) {
            prev.inserted += c.inserted;
        } else {
            prev.pos = c.pos;
            prev.removed.insert(prev.removed.begin(), c.removed.begin(), c.removed.end());
        }
        return;
    }
    history_.push_back(std::move(c));
    done_ = history_.size();
    open_ = true;
    trim();
}

void CodeBuffer::trim() {
    std::size_t total = footprint();
    std::size_t drop = 0;
    // Never forget the newest entry: a budget smaller than one edit would otherwise leave a
    // buffer that cannot undo the keystroke just typed, which is worse than being over budget.
    while (total > budget_ && drop + 1 < history_.size()) {
        total -= history_[drop].footprint();
        ++drop;
    }
    if (drop == 0) return;
    history_.erase(history_.begin(), history_.begin() + static_cast<std::ptrdiff_t>(drop));
    done_ -= std::min(done_, drop);
    forgotten_ += drop;
}

bool CodeBuffer::undo() {
    if (!can_undo()) return false;
    const CodeChange& c = history_[done_ - 1];
    text_.replace(c.pos, c.inserted.size(), c.removed);
    caret_ = c.pos + c.removed.size();
    --done_;
    open_ = false;
    return true;
}

bool CodeBuffer::redo() {
    if (!can_redo()) return false;
    const CodeChange& c = history_[done_];
    text_.replace(c.pos, c.removed.size(), c.inserted);
    caret_ = c.pos + c.inserted.size();
    ++done_;
    open_ = false;
    return true;
}

void CodeBuffer::set_budget(std::size_t bytes) {
    budget_ = bytes;
    trim();
}

std::size_t CodeBuffer::footprint() const {
    std::size_t total = sizeof(CodeBuffer) + text_.capacity() + committed_.capacity();
    for (const CodeChange& c : history_) total += c.footprint();
    return total;
}

// --- lines ----------------------------------------------------------------------------------

std::size_t CodeBuffer::line_count() const {
    return 1 + static_cast<std::size_t>(std::count(text_.begin(), text_.end(), '\n'));
}

std::size_t CodeBuffer::line_of(std::size_t offset) const {
    offset = std::min(offset, text_.size());
    return 1 + static_cast<std::size_t>(
                   std::count(text_.begin(), text_.begin() + static_cast<std::ptrdiff_t>(offset),
                              '\n'));
}

std::size_t CodeBuffer::column_of(std::size_t offset) const {
    offset = std::min(offset, text_.size());
    const std::size_t nl = text_.rfind('\n', offset == 0 ? 0 : offset - 1);
    if (nl == std::string::npos || offset == 0) return offset + 1;
    return offset - nl;
}

std::size_t CodeBuffer::offset_of_line(std::size_t line) const {
    if (line <= 1) return 0;
    std::size_t at = 0;
    for (std::size_t n = 1; n < line; ++n) {
        const std::size_t nl = text_.find('\n', at);
        if (nl == std::string::npos) return text_.size();
        at = nl + 1;
    }
    return at;
}

std::size_t CodeBuffer::offset_of(std::size_t line, std::size_t column) const {
    const std::size_t start = offset_of_line(line);
    const std::size_t nl = text_.find('\n', start);
    const std::size_t end = nl == std::string::npos ? text_.size() : nl;
    if (column <= 1) return start;
    return std::min(start + column - 1, end);
}

}  // namespace netlab::ui
