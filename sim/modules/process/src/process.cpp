#include "netlab/process/process.hpp"

namespace netlab::process {

std::unique_ptr<Process> ProcessModelRegistry::create(std::string_view name) const {
    auto it = factories_.find(name);
    if (it == factories_.end()) return nullptr;
    return it->second();
}

std::vector<std::string> ProcessModelRegistry::names() const {
    std::vector<std::string> out;
    for (const auto& [k, v] : factories_) out.push_back(k);
    return out;
}

void ProcessRegistry::set(Prohandle h, std::string name, std::string value) {
    entries_[h][std::move(name)] = std::move(value);
}

std::optional<std::string> ProcessRegistry::get(Prohandle h, std::string_view name) const {
    auto it = entries_.find(h);
    if (it == entries_.end()) return std::nullopt;
    auto jt = it->second.find(name);
    if (jt == it->second.end()) return std::nullopt;
    return jt->second;
}

void ProcessRegistry::erase(Prohandle h) { entries_.erase(h); }

std::vector<Prohandle> ProcessRegistry::discover(std::string_view name, std::string_view value) const {
    std::vector<Prohandle> out;
    for (const auto& [h, attrs] : entries_) {
        auto it = attrs.find(name);
        if (it != attrs.end() && it->second == value) out.push_back(h);
    }
    return out;  // map order == (module, id)
}

}  // namespace netlab::process
