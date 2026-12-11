// Editing a scenario: the seed, the duration, the attribute overrides and the statistic
// selection.
//
// A scenario is what makes a document hold several experiments instead of several copies of the
// same network. The overrides are the whole point of it: they say "this run, that attribute of
// that object has this value", and the network itself is untouched. So an override's identity is
// the pair it targets - the object and the attribute - and that is how these commands address
// one, rather than by a position in a list that a later edit can move.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "netlab/core/time.hpp"
#include "netlab/ui/command.hpp"

namespace netlab::ui {

// Adds a scenario. A document with no scenario cannot be RUN - `netlab run` takes the duration
// and the seed from one, and `frame::new_document()` starts with none - so without this command
// a brand-new document is a document the run dialog can do nothing with, and nothing else in the
// interface can create one.
//
// A duration of zero or less is `ValueInvalid`, exactly as `SetScenarioDuration` has it: the
// validator refuses it, and a scenario that cannot be run is not a scenario worth adding. The
// seed is unconstrained (zero is a seed like any other).
class AddScenario final : public Command {
public:
    AddScenario(std::string name, std::uint64_t seed, SimTime duration,
                std::string description = {});
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    model::Scenario sc_;
};

// Removes a scenario, with everything in it - its overrides and its statistic selections come
// back with it, in the positions they held, which is why the whole record is kept rather than
// its name.
//
// Nothing in the model refers to a scenario by name, so unlike `DeleteNode` this cascades
// nowhere and can never leave a dangling reference behind.
class DeleteScenario final : public Command {
public:
    explicit DeleteScenario(std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string name_;
    model::Scenario removed_;
    std::size_t index_ = 0;
};

class SetScenarioSeed final : public Command {
public:
    SetScenarioSeed(std::string scenario, std::uint64_t seed);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string scenario_;
    std::uint64_t seed_ = 0;
    std::uint64_t old_seed_ = 0;
};

// A duration of zero or less is `EditError::ValueInvalid`: the validator refuses it, and a run
// of no simulated time is not something a user means to ask for.
class SetScenarioDuration final : public Command {
public:
    SetScenarioDuration(std::string scenario, SimTime duration);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string scenario_;
    SimTime duration_;
    SimTime old_duration_;
};

// Adds an override of one attribute of one object, or of a global attribute (`TargetKind::Global`,
// which takes no target). An override of a pair that is already overridden is `NameInUse` - the
// format cannot carry two, and the validator calls it a duplicate - so changing an existing
// override's value is a delete and an add, which is also what a user sees in the undo menu.
//
// What this does NOT check is whether the attribute exists on the object's model and is promoted.
// The validator does, and the document reports it: an override typed before the attribute it
// names is a model that is invalid for a moment, exactly like a link drawn before its second
// node, and refusing it would make the table unusable while it is being filled in.
class AddOverride final : public Command {
public:
    AddOverride(std::string scenario, model::Override ov);
    static AddOverride node(std::string scenario, std::string node, std::string attr,
                            model::Value value);
    static AddOverride link(std::string scenario, std::string link, std::string attr,
                            model::Value value);

    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string scenario_;
    model::Override ov_;
};

class DeleteOverride final : public Command {
public:
    DeleteOverride(std::string scenario, model::TargetKind kind, std::string target,
                   std::string attr);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string scenario_;
    model::TargetKind kind_{};
    std::string target_, attr_;
    model::Override removed_;
    std::size_t index_ = 0;
};

// Sets how one statistic of one scope is recorded, inserting the selection if the scenario does
// not have one for that (scope, name) pair and overwriting it if it does. One command for both,
// because to a user there is one thing on screen - a row with a mode on it - and a tool that
// made "add a row" and "change a row" different undo entries would be describing its own data
// structure rather than what the user did.
//
// `scope` is a node name or "*". `StatMode::Disabled` and `enabled = false` are both carried
// because they are different things in the format: a disabled mode records nothing, while an
// entry that is not enabled is one the run skips entirely.
class SetStatSelection final : public Command {
public:
    SetStatSelection(std::string scenario, model::StatSelection selection);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string scenario_;
    model::StatSelection sel_;
    bool existed_ = false;
    model::StatSelection old_;
    std::size_t index_ = 0;
};

// Removes the statistic selection for one (scope, name) pair.
//
// `SetStatSelection` can disable a selection two different ways and REMOVE it neither: a
// `Disabled` mode records nothing and an entry that is not `enabled` is one the run skips, but
// both leave the row in the saved document. A user who typed a scope wrong needs the row gone,
// and until this command existed nothing in the interface could take one out again.
class DeleteStatSelection final : public Command {
public:
    DeleteStatSelection(std::string scenario, std::string scope, std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string scenario_, scope_, name_;
    model::StatSelection removed_;
    std::size_t index_ = 0;
};

}  // namespace netlab::ui
