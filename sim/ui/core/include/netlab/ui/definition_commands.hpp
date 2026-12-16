// Making, removing and renaming the DEFINITIONS a document holds: process models, node models
// and packet formats. Section 3.5 of `sim/docs/model-authoring.md`.
//
// Everything else in this layer edits a definition the document already has. Until these
// commands there was no way to make one at all: a user could rewire the modules of `station` and
// could not create a second node model, so the only way to get one into a document was to import
// it from a library (`palette.hpp`) or to write the file by hand. That is the gap, and it is why
// these are creation commands rather than a dialog's business - a document is a model, the model
// is what the simulator runs, and nothing but a `Command` may change it.
//
// HOW THEY ARE VALIDATED, and why it is not a list of rules written out here. A creation command
// takes a WHOLE definition, so it can be handed anything a dialog can build: an attribute whose
// enum has no values, a field 37 bits wide, a module of a kind that cannot run the process model
// it names. Restating the loader's rules for all of that here would be a second copy of them,
// and a second copy drifts - the one in `packet_commands.cpp` already had to be kept in step by
// hand. So each `Add` command calls `model::validate_process_model`, `model::validate_node_model`
// or `model::validate_packet_format`, which run the loader's OWN checks on one definition against
// the document it is joining. A refusal is `EditError::DefinitionInvalid` and `problem()` carries
// the loader's own path and wording.
//
// WHAT A DELETE DOES WHEN SOMETHING STILL USES IT: it refuses, with `EditError::InUse`, and
// `blocked_by()` names the first thing that refers to it. The reasoning is in
// `sim/docs/ui-core.md` 2.1.2; the short form is that this layer cascades a delete only INSIDE
// the editor the user is looking at. A process model is named by modules of node models, a node
// model by nodes on the project canvas, a packet format by other formats and by process models -
// all of them in editors the user does not have open. Clearing a module's `process_model` is not
// even possible for a processor (the validator requires one), and clearing a `format_ref` is not
// possible at all, so a cascade here would have to delete modules, change module kinds or delete
// fields of other formats to keep the document valid: damage out of sight of the gesture that
// caused it. Refusing is reversible by the user in one step - change what refers to it first -
// and `references()` tells them how many there are.
//
// A RENAME MOVES THE NAME, everywhere it is written, and records every place it wrote so that the
// undo rewrites exactly those. That is the rule of `sim/docs/ui-core.md` 2.1.1, and one of the
// places is not obvious: a process model's name is also inside its own state table, where
// `process::load_model` reads it as the name an authored model registers under
// (`retarget_fsm_model` in `fsm_codec.hpp` says what goes wrong without it).
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ui/command.hpp"

namespace netlab::ui {

// --- process models -----------------------------------------------------------------------

// Appended, like every other `Add` in this layer: `.nlm` keeps list order, and a definition
// inserted in the middle would make a document that no longer matches the file it came from.
class AddProcessModel final : public Command {
public:
    // A new, empty process model: no attributes, no packet formats, and a state table holding an
    // empty machine whose `model` is this name.
    //
    // The state table is NOT left as the default empty compound, and that is the one thing about
    // this command worth knowing. An empty compound decodes to an empty `process::FsmDef` whose
    // `model` is the empty string, and the first `AddState` on it would re-encode exactly that -
    // so a model authored from scratch in the process editor would register itself under no name
    // at all and no module would find it. Writing the name in at creation is what stops that, and
    // `RenameProcessModel` keeps it in step afterwards.
    explicit AddProcessModel(std::string name, std::string description = {});
    // A definition built elsewhere - a template, a duplicate of another model, a dialog that
    // fills in more than a name. Whatever it carries is validated.
    explicit AddProcessModel(model::ProcessModel pm);

    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;
    std::size_t footprint() const override;

    // Why the definition was refused, as the loader words it ("attributes[1].enum_values: enum
    // needs at least one value"). Non-empty exactly when `apply` answered `DefinitionInvalid`.
    const std::string& problem() const { return problem_; }

private:
    model::ProcessModel pm_;
    std::string problem_;
};

// Refused while any module of any node model runs it. Nothing else in a `.nlm` can name a
// process model.
class DeleteProcessModel final : public Command {
public:
    explicit DeleteProcessModel(std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;
    std::size_t footprint() const override;

    // What stopped it, ready to put in a sentence: "the module 'proc' of node model 'station'".
    // Empty unless `apply` answered `InUse`.
    const std::string& blocked_by() const { return blocked_by_; }
    // How many modules run it, counted whether or not the delete was refused - a view can say
    // "4 modules still run this" rather than naming one of them.
    std::size_t references() const { return references_; }

private:
    std::string name_;
    model::ProcessModel removed_;
    std::size_t index_ = 0;
    std::string blocked_by_;
    std::size_t references_ = 0;
};

// Follows into every module that runs it and into the name inside its own state table.
class RenameProcessModel final : public Command {
public:
    RenameProcessModel(std::string from, std::string to);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    // What the rename rewrote, for a view that wants to say so. Valid after a successful apply.
    std::size_t modules_rewritten() const { return module_refs_.size(); }
    // True when the name inside the state table was the old one and was moved with it.
    bool state_table_rewritten() const { return table_; }

private:
    // (node model, module) of every module that named `from_`, so that the undo rewrites the
    // places this rename wrote and not the ones that happen to match its new name - the rule of
    // `sim/docs/ui-core.md` 2.1.1.
    struct ModuleRef {
        std::size_t node_model = 0;
        std::size_t module = 0;
    };

    std::string from_, to_;
    std::vector<ModuleRef> module_refs_;
    bool table_ = false;
};

// --- node models --------------------------------------------------------------------------

class AddNodeModel final : public Command {
public:
    // A node model with no modules and no connections: the state a user starts the node editor
    // in. An empty node model is valid - the validator asks nothing of a module list - so this
    // is a document that still saves and loads while it is being built.
    explicit AddNodeModel(std::string name, std::string description = {});
    explicit AddNodeModel(model::NodeModel nm);

    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    const std::string& problem() const { return problem_; }

private:
    model::NodeModel nm_;
    std::string problem_;
};

// Refused while any node is built from it. A cascade here is `DeleteObjects` over every node of
// that model, with the links and scenario overrides each of them takes with it - a project-wide
// edit that a user asks for on the canvas, where they can see what it costs, and not a side
// effect of deleting a type in a list.
class DeleteNodeModel final : public Command {
public:
    explicit DeleteNodeModel(std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    const std::string& blocked_by() const { return blocked_by_; }
    std::size_t references() const { return references_; }

private:
    std::string name_;
    model::NodeModel removed_;
    std::size_t index_ = 0;
    std::string blocked_by_;
    std::size_t references_ = 0;
};

// Follows into every node built from it.
class RenameNodeModel final : public Command {
public:
    RenameNodeModel(std::string from, std::string to);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    std::size_t nodes_rewritten() const { return node_refs_.size(); }

private:
    std::string from_, to_;
    std::vector<std::size_t> node_refs_;  // indices into Model::nodes
};

// --- packet formats -----------------------------------------------------------------------

class AddPacketFormat final : public Command {
public:
    // An empty header. A format with no fields is valid and has width zero, which is what the
    // field editor's ruler shows until the first `AddField`.
    explicit AddPacketFormat(std::string name, std::string description = {});
    explicit AddPacketFormat(model::PacketFormat pf);

    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    const std::string& problem() const { return problem_; }

private:
    model::PacketFormat pf_;
    std::string problem_;
};

// Refused while another format carries it or a process model names it. The two refusals are the
// same value with different text: a field of another header cannot be left pointing at nothing
// (a `Packet` field without a `format_ref` is invalid), and a process model's list is in an
// editor of its own.
class DeletePacketFormat final : public Command {
public:
    explicit DeletePacketFormat(std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    const std::string& blocked_by() const { return blocked_by_; }
    std::size_t references() const { return references_; }

private:
    std::string name_;
    model::PacketFormat removed_;
    std::size_t index_ = 0;
    std::string blocked_by_;
    std::size_t references_ = 0;
};

// Follows into the `format_ref` of every field that carries it and into every process model that
// names it.
class RenamePacketFormat final : public Command {
public:
    RenamePacketFormat(std::string from, std::string to);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    std::size_t fields_rewritten() const { return field_refs_.size(); }
    std::size_t process_models_rewritten() const { return process_refs_.size(); }

private:
    struct FieldRef {
        std::size_t format = 0;
        std::size_t field = 0;
    };
    struct ListRef {
        std::size_t process_model = 0;
        std::size_t entry = 0;
    };

    std::string from_, to_;
    std::vector<FieldRef> field_refs_;
    std::vector<ListRef> process_refs_;
};

}  // namespace netlab::ui
