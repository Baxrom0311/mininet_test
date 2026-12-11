#include "netlab/ui/scenario_commands.hpp"

#include <algorithm>
#include <utility>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using model::Model;
using detail::check_name;
using detail::find_by_name;

// An override's identity: the kind of thing it targets, the object, and the attribute. The
// validator refuses two overrides of the same triple, so this is a key and not a convention.
bool same_target(const model::Override& o, model::TargetKind kind, const std::string& target,
                 const std::string& attr) {
    return o.target_kind == kind && o.target == target && o.attr == attr;
}

// Does the object an override names exist? A global override names none.
EditError check_target(const Model& m, const model::Override& o) {
    switch (o.target_kind) {
        case model::TargetKind::Node:
            return find_by_name(m.nodes, o.target) == nullptr ? EditError::NoSuchObject
                                                              : EditError::Ok;
        case model::TargetKind::Link:
            return find_by_name(m.links, o.target) == nullptr ? EditError::NoSuchObject
                                                              : EditError::Ok;
        case model::TargetKind::Global:
            return o.target.empty() ? EditError::Ok : EditError::ValueInvalid;
    }
    return EditError::KindInvalid;
}

}  // namespace

// --- AddScenario -------------------------------------------------------------------------

AddScenario::AddScenario(std::string name, std::uint64_t seed, SimTime duration,
                         std::string description) {
    sc_.name = std::move(name);
    sc_.description = std::move(description);
    sc_.seed = seed;
    sc_.duration = duration;
}

std::string AddScenario::describe() const { return "add the scenario " + sc_.name; }

EditError AddScenario::apply(Model& m) {
    if (EditError e = check_name(sc_.name); e != EditError::Ok) return e;
    if (sc_.duration.ps() <= 0) return EditError::ValueInvalid;
    if (find_by_name(m.scenarios, sc_.name) != nullptr) return EditError::NameInUse;
    m.scenarios.push_back(sc_);
    return EditError::Ok;
}

void AddScenario::revert(Model& m) {
    // The appended scenario is the last one, because `revert` is only ever called while this
    // command's effects are the most recent on the model; the name is checked anyway, so a
    // misuse removes nothing rather than removing somebody else's scenario.
    if (!m.scenarios.empty() && m.scenarios.back().name == sc_.name) m.scenarios.pop_back();
}

// --- DeleteScenario ----------------------------------------------------------------------

DeleteScenario::DeleteScenario(std::string name) : name_(std::move(name)) {}

std::string DeleteScenario::describe() const { return "delete the scenario " + name_; }

EditError DeleteScenario::apply(Model& m) {
    const model::Scenario* s = find_by_name(m.scenarios, name_);
    if (s == nullptr) return EditError::NoSuchObject;
    index_ = static_cast<std::size_t>(s - m.scenarios.data());
    removed_ = *s;
    m.scenarios.erase(m.scenarios.begin() + static_cast<std::ptrdiff_t>(index_));
    return EditError::Ok;
}

void DeleteScenario::revert(Model& m) {
    m.scenarios.insert(
        m.scenarios.begin() + static_cast<std::ptrdiff_t>(std::min(index_, m.scenarios.size())),
        removed_);
}

// --- SetScenarioSeed ---------------------------------------------------------------------

SetScenarioSeed::SetScenarioSeed(std::string scenario, std::uint64_t seed)
    : scenario_(std::move(scenario)), seed_(seed) {}

std::string SetScenarioSeed::describe() const {
    return "set the seed of " + scenario_ + " to " + std::to_string(seed_);
}

EditError SetScenarioSeed::apply(Model& m) {
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return EditError::NoSuchObject;
    old_seed_ = s->seed;
    s->seed = seed_;
    return EditError::Ok;
}

void SetScenarioSeed::revert(Model& m) {
    if (model::Scenario* s = find_by_name(m.scenarios, scenario_); s != nullptr) s->seed = old_seed_;
}

// --- SetScenarioDuration -----------------------------------------------------------------

SetScenarioDuration::SetScenarioDuration(std::string scenario, SimTime duration)
    : scenario_(std::move(scenario)), duration_(duration) {}

std::string SetScenarioDuration::describe() const { return "set the duration of " + scenario_; }

EditError SetScenarioDuration::apply(Model& m) {
    if (duration_.ps() <= 0) return EditError::ValueInvalid;
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return EditError::NoSuchObject;
    old_duration_ = s->duration;
    s->duration = duration_;
    return EditError::Ok;
}

void SetScenarioDuration::revert(Model& m) {
    if (model::Scenario* s = find_by_name(m.scenarios, scenario_); s != nullptr) {
        s->duration = old_duration_;
    }
}

// --- AddOverride -------------------------------------------------------------------------

AddOverride::AddOverride(std::string scenario, model::Override ov)
    : scenario_(std::move(scenario)), ov_(std::move(ov)) {}

AddOverride AddOverride::node(std::string scenario, std::string node, std::string attr,
                              model::Value value) {
    model::Override o;
    o.target_kind = model::TargetKind::Node;
    o.target = std::move(node);
    o.attr = std::move(attr);
    o.value = std::move(value);
    return AddOverride(std::move(scenario), std::move(o));
}

AddOverride AddOverride::link(std::string scenario, std::string link, std::string attr,
                              model::Value value) {
    model::Override o;
    o.target_kind = model::TargetKind::Link;
    o.target = std::move(link);
    o.attr = std::move(attr);
    o.value = std::move(value);
    return AddOverride(std::move(scenario), std::move(o));
}

std::string AddOverride::describe() const {
    return ov_.target.empty() ? "override " + ov_.attr
                              : "override " + ov_.attr + " on " + ov_.target;
}

EditError AddOverride::apply(Model& m) {
    if (EditError e = check_name(ov_.attr); e != EditError::Ok) return e;
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return EditError::NoSuchObject;
    if (EditError e = check_target(m, ov_); e != EditError::Ok) return e;
    for (const model::Override& o : s->overrides) {
        if (same_target(o, ov_.target_kind, ov_.target, ov_.attr)) return EditError::NameInUse;
    }
    s->overrides.push_back(ov_);
    return EditError::Ok;
}

void AddOverride::revert(Model& m) {
    if (model::Scenario* s = find_by_name(m.scenarios, scenario_); s != nullptr) {
        s->overrides.pop_back();
    }
}

// --- DeleteOverride ----------------------------------------------------------------------

DeleteOverride::DeleteOverride(std::string scenario, model::TargetKind kind, std::string target,
                               std::string attr)
    : scenario_(std::move(scenario)), kind_(kind), target_(std::move(target)),
      attr_(std::move(attr)) {}

std::string DeleteOverride::describe() const {
    return target_.empty() ? "remove the override of " + attr_
                           : "remove the override of " + attr_ + " on " + target_;
}

EditError DeleteOverride::apply(Model& m) {
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return EditError::NoSuchObject;
    auto it = std::find_if(s->overrides.begin(), s->overrides.end(), [&](const model::Override& o) {
        return same_target(o, kind_, target_, attr_);
    });
    if (it == s->overrides.end()) return EditError::NoSuchObject;
    removed_ = *it;
    index_ = static_cast<std::size_t>(it - s->overrides.begin());
    s->overrides.erase(it);
    return EditError::Ok;
}

void DeleteOverride::revert(Model& m) {
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return;
    s->overrides.insert(s->overrides.begin() +
                            static_cast<std::ptrdiff_t>(std::min(index_, s->overrides.size())),
                        removed_);
}

// --- SetStatSelection --------------------------------------------------------------------

SetStatSelection::SetStatSelection(std::string scenario, model::StatSelection selection)
    : scenario_(std::move(scenario)), sel_(std::move(selection)) {}

std::string SetStatSelection::describe() const {
    return "record " + sel_.name + " on " + sel_.scope;
}

EditError SetStatSelection::apply(Model& m) {
    if (EditError e = check_name(sel_.scope); e != EditError::Ok) return e;
    if (EditError e = check_name(sel_.name); e != EditError::Ok) return e;
    if (static_cast<std::uint8_t>(sel_.mode) > static_cast<std::uint8_t>(model::StatMode::Disabled)) {
        return EditError::KindInvalid;
    }
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return EditError::NoSuchObject;
    auto it = std::find_if(s->statistics.begin(), s->statistics.end(),
                           [&](const model::StatSelection& x) {
                               return x.scope == sel_.scope && x.name == sel_.name;
                           });
    if (it == s->statistics.end()) {
        existed_ = false;
        index_ = s->statistics.size();
        s->statistics.push_back(sel_);
        return EditError::Ok;
    }
    existed_ = true;
    index_ = static_cast<std::size_t>(it - s->statistics.begin());
    old_ = *it;
    *it = sel_;
    return EditError::Ok;
}

void SetStatSelection::revert(Model& m) {
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr || index_ >= s->statistics.size()) return;
    if (existed_) {
        s->statistics[index_] = old_;
    } else {
        s->statistics.erase(s->statistics.begin() + static_cast<std::ptrdiff_t>(index_));
    }
}

// --- DeleteStatSelection -----------------------------------------------------------------

DeleteStatSelection::DeleteStatSelection(std::string scenario, std::string scope, std::string name)
    : scenario_(std::move(scenario)), scope_(std::move(scope)), name_(std::move(name)) {}

std::string DeleteStatSelection::describe() const {
    return "stop recording " + name_ + " on " + scope_;
}

EditError DeleteStatSelection::apply(Model& m) {
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return EditError::NoSuchObject;
    auto it = std::find_if(s->statistics.begin(), s->statistics.end(),
                           [&](const model::StatSelection& x) {
                               return x.scope == scope_ && x.name == name_;
                           });
    if (it == s->statistics.end()) return EditError::NoSuchObject;
    index_ = static_cast<std::size_t>(it - s->statistics.begin());
    removed_ = *it;
    s->statistics.erase(it);
    return EditError::Ok;
}

void DeleteStatSelection::revert(Model& m) {
    model::Scenario* s = find_by_name(m.scenarios, scenario_);
    if (s == nullptr) return;
    // At the position it held: `.nlm` is written canonically, so a selection restored to the end
    // of the list is a document that no longer compares equal to the one it was loaded from.
    s->statistics.insert(s->statistics.begin() +
                             static_cast<std::ptrdiff_t>(std::min(index_, s->statistics.size())),
                         removed_);
}

}  // namespace netlab::ui
