#include "netlab/cli/registry.hpp"

#include <memory>
#include <utility>

namespace netlab::cli {
namespace {

template <class Map>
bool insert_unique(Map& m, std::string name, typename Map::mapped_type info, const char* what,
                   std::vector<std::string>& problems) {
    if (name.empty()) {
        problems.push_back(std::string(what) + " registered with an empty name");
        return false;
    }
    if (m.find(name) != m.end()) {
        problems.push_back(std::string(what) + " '" + name + "' registered twice (the second registration was ignored)");
        return false;
    }
    m.emplace(std::move(name), std::move(info));
    return true;
}

template <class Map>
std::vector<const typename Map::mapped_type*> sorted_values(const Map& m) {
    std::vector<const typename Map::mapped_type*> out;
    out.reserve(m.size());
    for (const auto& [k, v] : m) out.push_back(&v);  // std::map: already sorted by name
    return out;
}

}  // namespace

bool Registry::add_process_model(ProcessModelInfo info) {
    std::string name = info.name;
    return insert_unique(processes_, std::move(name), std::move(info), "process model", problems_);
}

bool Registry::add_node_model(NodeModelInfo info) {
    std::string name = info.name;
    return insert_unique(nodes_, std::move(name), std::move(info), "node model", problems_);
}

bool Registry::add_link_model(LinkModelInfo info) {
    std::string name = info.name;
    return insert_unique(links_, std::move(name), std::move(info), "link model", problems_);
}

bool Registry::add_distribution(DistributionInfo info) {
    std::string name = info.name;
    return insert_unique(dists_, std::move(name), std::move(info), "distribution", problems_);
}

std::vector<const ProcessModelInfo*> Registry::process_models() const { return sorted_values(processes_); }
std::vector<const NodeModelInfo*> Registry::node_models() const { return sorted_values(nodes_); }
std::vector<const LinkModelInfo*> Registry::link_models() const { return sorted_values(links_); }
std::vector<const DistributionInfo*> Registry::distributions() const { return sorted_values(dists_); }

std::vector<Registry::StatEntry> Registry::statistics() const {
    std::vector<StatEntry> out;
    for (const auto& [name, info] : processes_)
        for (const auto& s : info.statistics) out.push_back(StatEntry{name, s});
    return out;  // map order by process model, declaration order within one model
}

const ProcessModelInfo* Registry::find_process_model(std::string_view name) const {
    const auto it = processes_.find(name);
    return it == processes_.end() ? nullptr : &it->second;
}

const NodeModelInfo* Registry::find_node_model(std::string_view name) const {
    const auto it = nodes_.find(name);
    return it == nodes_.end() ? nullptr : &it->second;
}

const LinkModelInfo* Registry::find_link_model(std::string_view name) const {
    const auto it = links_.find(name);
    return it == links_.end() ? nullptr : &it->second;
}

netmodel::ProcessRegistry Registry::netmodel_registry(bool kind_fallbacks) const {
    netmodel::ProcessRegistry out;
    for (const auto& [name, info] : processes_)
        if (info.factory) out.add(name, info.factory);
    if (kind_fallbacks) {
        static constexpr std::string_view kKinds[] = {"Processor", "Queue", "Generator", "Sink", "Other"};
        for (const auto k : kKinds) {
            if (processes_.find(k) != processes_.end()) continue;  // a real model owns that key
            out.add(std::string(k), [](const netmodel::ProcessSpec&) {
                return std::make_unique<netmodel::ProcessBehaviour>();  // inert
            });
        }
    }
    return out;
}

// --- attribute helpers --------------------------------------------------------------------------
namespace {

const model::Value* find_attr(const netmodel::ProcessSpec& spec, std::string_view name) {
    for (const auto& nv : spec.attrs)
        if (nv.name == name) return &nv.value;
    return nullptr;
}

}  // namespace

std::optional<double> attr_number(const netmodel::ProcessSpec& spec, std::string_view name) {
    const model::Value* v = find_attr(spec, name);
    if (!v) return std::nullopt;
    switch (v->kind) {
        case model::ValueKind::Double: return v->d;
        case model::ValueKind::Int: return static_cast<double>(v->i);
        case model::ValueKind::Bool: return v->b ? 1.0 : 0.0;
        default: return std::nullopt;
    }
}

std::optional<std::int64_t> attr_int(const netmodel::ProcessSpec& spec, std::string_view name) {
    const model::Value* v = find_attr(spec, name);
    if (!v) return std::nullopt;
    switch (v->kind) {
        case model::ValueKind::Int: return v->i;
        case model::ValueKind::Bool: return v->b ? 1 : 0;
        case model::ValueKind::Double: {
            const double d = v->d;
            if (d < -9.2e18 || d > 9.2e18) return std::nullopt;
            const auto as_int = static_cast<std::int64_t>(d);
            return static_cast<double>(as_int) == d ? std::optional<std::int64_t>(as_int) : std::nullopt;
        }
        default: return std::nullopt;
    }
}

std::optional<std::string> attr_text(const netmodel::ProcessSpec& spec, std::string_view name) {
    const model::Value* v = find_attr(spec, name);
    if (!v) return std::nullopt;
    if (v->kind == model::ValueKind::String || v->kind == model::ValueKind::Enum) return v->s;
    return std::nullopt;
}

}  // namespace netlab::cli
