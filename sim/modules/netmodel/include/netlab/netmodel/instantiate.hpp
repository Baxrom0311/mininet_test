#pragma once
// Builds a Network from a loaded .nlm model: attribute lookup (defaults + instance values +
// scenario overrides + module promotion), transceiver/link construction, statistic selection.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/netmodel/common.hpp"
#include "netlab/netmodel/network.hpp"

namespace netlab::netmodel {

struct ProcessSpec {
    std::string process_model;  // may be empty for Generator/Sink/Queue modules
    std::string node;
    std::string module;
    model::ModuleKind kind = model::ModuleKind::Processor;
    std::vector<model::NamedValue> attrs;  // effective module attributes
    const model::ProcessModel* definition = nullptr;  // null when process_model is empty
};

using ProcessFactory = std::function<std::unique_ptr<ProcessBehaviour>(const ProcessSpec&)>;

class ProcessRegistry {
public:
    void add(std::string process_model, ProcessFactory f) { factories_[std::move(process_model)] = std::move(f); }
    const ProcessFactory* find(std::string_view process_model) const;

private:
    std::map<std::string, ProcessFactory, std::less<>> factories_;
};

struct InstantiateOptions {
    std::string scenario;                  // empty: first scenario if any
    bool allow_missing_processes = false;  // inert behaviour instead of an error
    std::optional<std::uint64_t> seed;     // overrides the scenario seed
};

struct Instance {
    std::unique_ptr<Network> network;
    std::uint64_t seed = 0;
    SimTime duration;  // scenario duration (0 when the model has no scenario)
    std::string scenario;
};

Result<Instance> instantiate(const model::Model& m, const ProcessRegistry& processes, const InstantiateOptions& opt = {});

// ---- attribute lookup (exposed for tests and other modules) -----------------------------------

// Effective value of a node attribute: scenario override > node instance value > node-model default.
std::optional<model::Value> effective_node_attr(const model::Model& m, const model::Node& node, const model::Scenario* scenario,
                                                std::string_view attr);
// Effective value of a link attribute: override > link instance value > link-model default.
std::optional<model::Value> effective_link_attr(const model::Model& m, const model::Link& link, const model::Scenario* scenario,
                                                std::string_view attr);
// Effective value of a module attribute: node-level "<module>.<attr>" (promotion) > module attr.
std::optional<model::Value> effective_module_attr(const model::Model& m, const model::Node& node, const model::Module& module,
                                                  const model::Scenario* scenario, std::string_view attr);

}  // namespace netlab::netmodel
