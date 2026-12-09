#pragma once
// The model registry: what the simulator can instantiate.
//
// Every module that ships models (a protocol module, a model library, a test fixture) publishes
// them here. The CLI itself knows nothing about them: it lists what the registry holds (`netlab
// info`) and hands the registry's factories to netmodel::instantiate (`netlab run`).
//
// A module registers by defining one function
//
//     void netlab_register_<module>(netlab::cli::Registry& r);
//
// and naming it in its CMakeLists.txt:
//
//     set_property(GLOBAL APPEND PROPERTY NETLAB_CLI_PLUGINS "netlab_<module>:netlab_register_<module>")
//
// (see sim/modules/cli/CMakeLists.txt). Registry::global() calls every such function once, in
// an order fixed by sorting, so listings and diagnostics never depend on link or build order.
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/cli/common.hpp"
#include "netlab/model/model.hpp"
#include "netlab/netmodel/instantiate.hpp"

namespace netlab::cli {

// One statistic a process model records, for `netlab info` (the authoritative set is whatever
// the process registers at run time; this is documentation).
struct StatInfo {
    std::string name;
    std::string units;
    std::string description;
};

struct ProcessModelInfo {
    std::string name;  // key used by model::Module::process_model
    std::string provider;
    std::string description;
    std::vector<model::AttrDef> attributes;
    std::vector<StatInfo> statistics;
    // Builds the behaviour for one module instance. Required for `netlab run`; a registration
    // without a factory is listed by `netlab info` and rejected by `netlab verify`.
    netmodel::ProcessFactory factory;
    // JSON of the FSM table (netlab::process::to_json), when the model is an FSM process model.
    std::function<std::string()> fsm_json;
};

struct NodeModelInfo {
    std::string name;
    std::string provider;
    std::string description;
    // Library node model, ready to be inserted into a model::Model.
    std::function<model::NodeModel()> make;
};

struct LinkModelInfo {
    std::string name;
    std::string provider;
    std::string description;
    std::function<model::LinkModel()> make;
};

struct DistributionInfo {
    std::string name;
    std::string signature;  // "exponential(mean)"
    std::string description;
    // How the reference tool parameterises the same distribution, when it differs ("op_dist_load
    // order: (scale, shape)"). Printed by `netlab info` as the `opnet` column, so a parameter
    // order copied out of an OPNET model is not pasted into a netlab model unnoticed; empty when
    // the two agree.
    std::string opnet_note;
};

class Registry {
public:
    Registry() = default;
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    // The process-wide registry: built once, on first use, from the built-in models plus every
    // plugin named in NETLAB_CLI_PLUGINS. Commands take a `const Registry&` argument, so tests
    // can use their own.
    static const Registry& global();

    // Each add_* refuses a duplicate name (same kind) and an empty name; the rejection is
    // recorded in problems() so a misconfigured build is visible in `netlab info`.
    bool add_process_model(ProcessModelInfo info);
    bool add_node_model(NodeModelInfo info);
    bool add_link_model(LinkModelInfo info);
    bool add_distribution(DistributionInfo info);

    // All listings are sorted by name.
    std::vector<const ProcessModelInfo*> process_models() const;
    std::vector<const NodeModelInfo*> node_models() const;
    std::vector<const LinkModelInfo*> link_models() const;
    std::vector<const DistributionInfo*> distributions() const;
    // Every statistic any registered process model declares, sorted by (process model, name).
    struct StatEntry {
        std::string process_model;
        StatInfo stat;
    };
    std::vector<StatEntry> statistics() const;

    const ProcessModelInfo* find_process_model(std::string_view name) const;
    const NodeModelInfo* find_node_model(std::string_view name) const;
    const LinkModelInfo* find_link_model(std::string_view name) const;

    const std::vector<std::string>& problems() const { return problems_; }

    // A netmodel::ProcessRegistry with every registered factory. `kind_fallbacks` additionally
    // maps the module-kind keys ("Generator", "Sink", "Queue", "Processor", "Other") that
    // netmodel uses for modules without a process model onto inert behaviours, which is what
    // `netlab run --allow-missing-processes` wants.
    netmodel::ProcessRegistry netmodel_registry(bool kind_fallbacks = false) const;

private:
    std::map<std::string, ProcessModelInfo, std::less<>> processes_;
    std::map<std::string, NodeModelInfo, std::less<>> nodes_;
    std::map<std::string, LinkModelInfo, std::less<>> links_;
    std::map<std::string, DistributionInfo, std::less<>> dists_;
    std::vector<std::string> problems_;
};

// Built-in registrations (always present): the small demo process models of the CLI itself and
// the distribution table of netlab::rng.
void register_builtins(Registry& r);

namespace detail {
// Defined by the generated registrations.cpp (empty when no plugin is built).
void register_plugins(Registry& r);
}  // namespace detail

// Helpers for process factories: effective module attribute lookup with a default.
std::optional<double> attr_number(const netmodel::ProcessSpec& spec, std::string_view name);
std::optional<std::int64_t> attr_int(const netmodel::ProcessSpec& spec, std::string_view name);
std::optional<std::string> attr_text(const netmodel::ProcessSpec& spec, std::string_view name);

}  // namespace netlab::cli
