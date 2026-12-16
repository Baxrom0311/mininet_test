// Lookups the command sets share. Private to this library: a caller needs the commands, not the
// searching behind them. Everything here is a pure function of a model - no state, no ordering
// assumptions - so a command stays a thing that can be read top to bottom.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/ui/command.hpp"

namespace netlab::ui::detail {

template <typename T>
T* find_by_name(std::vector<T>& v, std::string_view name) {
    auto it = std::find_if(v.begin(), v.end(), [&](const T& e) { return e.name == name; });
    return it == v.end() ? nullptr : &*it;
}

template <typename T>
const T* find_by_name(const std::vector<T>& v, std::string_view name) {
    auto it = std::find_if(v.begin(), v.end(), [&](const T& e) { return e.name == name; });
    return it == v.end() ? nullptr : &*it;
}

// A by-name index over one of the model's lists, built once and then searched by binary search.
//
// WHY THIS EXISTS. `find_by_name` is a linear scan, which is the right thing for a command: a
// command does a handful of lookups and the model is the thing it is about to change, so an
// index built beside it could only go stale. A QUERY is different. Hit-testing resolves both
// ends of every link, so a linear scan there is nodes x links: on a project of 2000 nodes and
// 4000 links that measured 35 ms for one click, which is a pointer that stutters (the paired
// before-and-after numbers are in sim/docs/ui-core.md section 9.1). Every function that walks a
// whole list against another one builds this first.
//
// It holds a pointer to the vector, so it must not outlive it, and nothing may change the
// vector while it exists. Both are easy to honour because it is built inside one query.
template <typename T>
class ByName {
public:
    explicit ByName(const std::vector<T>& v) : items_(&v) {
        order_.reserve(v.size());
        for (std::size_t i = 0; i < v.size(); ++i) order_.push_back(i);
        // STABLE, so that among entries of the same name the first in LIST order comes first:
        // two objects of one name is a model the validator refuses but an editor can hold, and
        // an index that picked a different one from `find_by_name` would make a query and a
        // command disagree about which object the user meant.
        std::stable_sort(order_.begin(), order_.end(),
                         [&v](std::size_t a, std::size_t b) { return v[a].name < v[b].name; });
    }

    // The position of the entry called `name`, or the list's size when there is none.
    std::size_t index_of(std::string_view name) const {
        const std::vector<T>& v = *items_;
        auto it = std::lower_bound(order_.begin(), order_.end(), name,
                                   [&v](std::size_t i, std::string_view n) {
                                       return std::string_view(v[i].name) < n;
                                   });
        if (it == order_.end() || std::string_view(v[*it].name) != name) return v.size();
        return *it;
    }

    const T* get(std::string_view name) const {
        const std::size_t i = index_of(name);
        return i == items_->size() ? nullptr : &(*items_)[i];
    }

    std::size_t size() const { return items_->size(); }

private:
    const std::vector<T>* items_;
    std::vector<std::size_t> order_;
};

// The index of the entry called `name`, or the list's size when there is none. Commands record
// an index so that a revert puts an entry back where it was: `.nlm` is written canonically and
// two models that differ only in list order are not equal.
template <typename T>
std::size_t index_of(const std::vector<T>& v, std::string_view name) {
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i].name == name) return i;
    }
    return v.size();
}

// A name has to survive a round trip through the file format, so the format's own limits are
// the ones checked here rather than limits of this layer's choosing: not empty, not longer than
// `kMaxNameLength`, no control characters - the first three things the validator's own
// `check_name` requires. Its fourth, that the name is valid UTF-8, is NOT checked here: a
// malformed name from a text field is reported by the document's continuous validation like any
// other invalid state, rather than making a keystroke disappear.
inline EditError check_name(std::string_view n) {
    if (n.empty() || n.size() > model::kMaxNameLength) return EditError::NameInvalid;
    for (char ch : n) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7f) return EditError::NameInvalid;
    }
    return EditError::Ok;
}

// What a value tree costs to keep: its own nodes, the strings in them, and the vectors they
// hold. The walk is bounded by the nesting the loader allows (32), and a state table this layer
// encoded is four deep.
//
// It is here rather than beside its first caller because two command sets now hold a `Value` big
// enough to matter to the history budget: an `FsmCommand` keeps a process model's whole previous
// state table (334 KiB on a 200-state machine), and a delete of a process model keeps the model
// itself, state table included. Both measure it the same way, which is the point of one copy.
inline std::size_t value_bytes(const model::Value& v) {
    std::size_t total = sizeof(model::Value) + v.s.capacity();
    for (const model::Value& item : v.items) total += value_bytes(item);
    for (const model::NamedValue& nv : v.fields) {
        total += sizeof(model::NamedValue) + nv.name.capacity() + value_bytes(nv.value);
    }
    return total;
}

// True when `candidate` is `root` or lies below it in the subnet tree. Walks the parent chain
// rather than comparing names once, because a one-level check lets A be moved into B while B
// sits under A, which loses both of them from every view that descends from the top.
inline bool is_at_or_below(const model::Model& m, std::string_view candidate, std::string_view root) {
    std::string cur(candidate);
    for (std::size_t guard = 0; guard <= m.subnets.size(); ++guard) {
        if (cur.empty()) return false;
        if (cur == root) return true;
        const model::Subnet* s = find_by_name(m.subnets, cur);
        if (s == nullptr) return false;
        cur = s->parent;
    }
    return false;  // a parent chain longer than the subnet count is already a cycle
}

// The module kinds a stream may leave and enter. These are the engine's own rule, which the
// model validator states as `is_source`/`is_sink`: a transmitter has no output stream and a
// receiver has no input stream, so a connection that claims otherwise is a model the engine
// refuses to instantiate rather than a matter of taste.
inline bool can_source_stream(model::ModuleKind k) {
    return k == model::ModuleKind::Receiver || k == model::ModuleKind::Processor ||
           k == model::ModuleKind::Queue || k == model::ModuleKind::Generator;
}
inline bool can_sink_stream(model::ModuleKind k) {
    return k == model::ModuleKind::Transmitter || k == model::ModuleKind::Processor ||
           k == model::ModuleKind::Queue || k == model::ModuleKind::Sink;
}

// Which kinds may name a process model, and which must. The validator enforces both; a command
// that lets a user build the refused combination would be an edit whose only effect is to make
// the document unsaveable.
inline bool may_have_process(model::ModuleKind k) {
    return k == model::ModuleKind::Processor || k == model::ModuleKind::Queue ||
           k == model::ModuleKind::Generator;
}
inline bool must_have_process(model::ModuleKind k) { return k == model::ModuleKind::Processor; }

}  // namespace netlab::ui::detail
