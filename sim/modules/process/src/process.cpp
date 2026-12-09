#include "netlab/process/process.hpp"

#include <algorithm>

#include "netlab/process/module.hpp"

namespace netlab::process {

ProId Process::id() const {
    if (!self_.valid()) return kInvalidProId;
    return (static_cast<ProId>(self_.module) << 20) | static_cast<ProId>(self_.slot);
}

const Interrupt& Process::intrpt() const {
    static const Interrupt none{};
    if (!module_ || !module_->current_interrupt()) return none;
    return *module_->current_interrupt();
}

KpStatus ProcessModelRegistry::add(std::string name, ProcessFactory f) {
    if (name.empty() || !f) return kp_fail(KpError::InvalidArgument);
    if (!m_.emplace(std::move(name), std::move(f)).second) return kp_fail(KpError::Duplicate);
    return {};
}

const ProcessFactory* ProcessModelRegistry::find(std::string_view name) const {
    auto it = m_.find(name);
    return it == m_.end() ? nullptr : &it->second;
}

std::vector<std::string> ProcessModelRegistry::names() const {
    std::vector<std::string> out;
    out.reserve(m_.size());
    for (const auto& [k, v] : m_) out.push_back(k);
    return out;
}

void ProcessRegistry::register_process(ObjId node, ObjId module_id, ProHandle h, std::string name) {
    std::lock_guard lk(mu_);
    auto& e = entries_[h];
    e.handle = h;
    e.node = node;
    e.module = module_id;
    e.name = std::move(name);
}

bool ProcessRegistry::set_attr(ProHandle h, std::string_view attr, AttrValue v) {
    std::lock_guard lk(mu_);
    auto it = entries_.find(h);
    if (it == entries_.end()) return false;
    it->second.attrs[std::string(attr)] = std::move(v);
    return true;
}

std::optional<AttrValue> ProcessRegistry::get_attr(ProHandle h, std::string_view attr) const {
    std::lock_guard lk(mu_);
    auto it = entries_.find(h);
    if (it == entries_.end()) return std::nullopt;
    auto a = it->second.attrs.find(attr);
    if (a == it->second.attrs.end()) return std::nullopt;
    return a->second;
}

std::vector<ProHandle> ProcessRegistry::discover(ObjId node, std::string_view name,
                                                 const std::vector<std::pair<std::string, AttrValue>>& match) const {
    std::lock_guard lk(mu_);
    std::vector<ProHandle> out;
    for (const auto& [h, e] : entries_) {
        if (node != kInvalidObjId && e.node != node) continue;
        if (!name.empty() && e.name != name) continue;
        bool ok = true;
        for (const auto& [k, v] : match) {
            auto a = e.attrs.find(k);
            if (a == e.attrs.end() || a->second != v) {
                ok = false;
                break;
            }
        }
        if (ok) out.push_back(h);
    }
    return out;  // map order == handle order
}

std::optional<ProcessRegistry::Entry> ProcessRegistry::entry(ProHandle h) const {
    std::lock_guard lk(mu_);
    auto it = entries_.find(h);
    if (it == entries_.end()) return std::nullopt;
    return it->second;
}

std::vector<ProcessRegistry::Entry> ProcessRegistry::entries_of(ObjId node) const {
    std::lock_guard lk(mu_);
    std::vector<Entry> out;
    for (const auto& [h, e] : entries_)
        if (node == kInvalidObjId || e.node == node) out.push_back(e);
    return out;
}

void ProcessRegistry::unregister(ProHandle h) {
    std::lock_guard lk(mu_);
    entries_.erase(h);
}

std::vector<ProcessRegistry::Entry> ProcessRegistry::entries() const {
    std::lock_guard lk(mu_);
    std::vector<Entry> out;
    out.reserve(entries_.size());
    for (const auto& [h, e] : entries_) out.push_back(e);
    return out;
}

std::size_t ProcessRegistry::size() const {
    std::lock_guard lk(mu_);
    return entries_.size();
}

}  // namespace netlab::process
