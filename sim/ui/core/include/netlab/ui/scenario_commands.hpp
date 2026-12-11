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

}  // namespace netlab::ui
