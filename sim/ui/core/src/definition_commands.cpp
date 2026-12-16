#include "netlab/ui/definition_commands.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "edit_detail.hpp"
#include "netlab/model/io.hpp"
#include "netlab/ui/fsm_codec.hpp"

namespace netlab::ui {
namespace {

using model::Model;
using detail::check_name;
using detail::find_by_name;
using detail::index_of;

// What a refused definition says to the user: the loader's own path and wording. It is the
// loader's because the check was the loader's - `model::validate_process_model` and its two
// siblings run the very functions `model::validate` runs over a document - so the message cannot
// drift from what a save would say about the same definition.
std::string problem_text(const model::Error& e) { return e.to_string(); }

// The first half of every `Add` here: a name the format can carry, and no sibling of that name.
// The definition's own contents are the validator's business, not this layer's.
template <typename T>
EditError check_new_name(const std::vector<T>& siblings, const std::string& name) {
    if (EditError e = check_name(name); e != EditError::Ok) return e;
    if (find_by_name(siblings, name) != nullptr) return EditError::NameInUse;
    return EditError::Ok;
}

// The first half of every `Rename` here. `NothingToDo` for a rename onto the name it already
// has: a dialog whose text was not changed before OK was pressed is not an edit, and `Ok` would
// cost an undo entry, the redo branch, the modified flag and a revalidation for it (the reasoning
// is `EditError::NothingToDo`'s own, in `command.hpp`).
template <typename T>
EditError check_rename(const std::vector<T>& siblings, const std::string& from,
                       const std::string& to) {
    if (EditError e = check_name(to); e != EditError::Ok) return e;
    if (find_by_name(siblings, from) == nullptr) return EditError::NoSuchObject;
    if (from == to) return EditError::NothingToDo;
    if (find_by_name(siblings, to) != nullptr) return EditError::NameInUse;
    return EditError::Ok;
}

std::string quoted(const std::string& s) { return "'" + s + "'"; }

}  // namespace

// --- AddProcessModel ----------------------------------------------------------------------

AddProcessModel::AddProcessModel(std::string name, std::string description) {
    pm_.name = std::move(name);
    pm_.description = std::move(description);
    process::FsmDef def;
    def.model = pm_.name;
    pm_.state_table = encode_fsm(def);
}

AddProcessModel::AddProcessModel(model::ProcessModel pm) : pm_(std::move(pm)) {}

std::string AddProcessModel::describe() const { return "add process model " + pm_.name; }

EditError AddProcessModel::apply(Model& m) {
    problem_.clear();
    if (EditError e = check_new_name(m.process_models, pm_.name); e != EditError::Ok) return e;
    if (auto v = model::validate_process_model(pm_, m); !v.has_value()) {
        problem_ = problem_text(v.error());
        return EditError::DefinitionInvalid;
    }
    m.process_models.push_back(pm_);
    return EditError::Ok;
}

void AddProcessModel::revert(Model& m) {
    if (!m.process_models.empty()) m.process_models.pop_back();
}

std::size_t AddProcessModel::footprint() const {
    return 256 + detail::value_bytes(pm_.state_table);
}

// --- DeleteProcessModel -------------------------------------------------------------------

DeleteProcessModel::DeleteProcessModel(std::string name) : name_(std::move(name)) {}

std::string DeleteProcessModel::describe() const { return "delete process model " + name_; }

EditError DeleteProcessModel::apply(Model& m) {
    blocked_by_.clear();
    references_ = 0;
    const std::size_t idx = index_of(m.process_models, name_);
    if (idx == m.process_models.size()) return EditError::NoSuchObject;

    // Every module that runs it, counted rather than stopped at: a view says how many there are,
    // and the first one found names a place to go and change.
    for (const model::NodeModel& nm : m.node_models) {
        for (const model::Module& mod : nm.modules) {
            if (mod.process_model != name_) continue;
            ++references_;
            if (blocked_by_.empty()) {
                blocked_by_ = "the module " + quoted(mod.name) + " of node model " + quoted(nm.name);
            }
        }
    }
    if (references_ > 0) return EditError::InUse;

    index_ = idx;
    removed_ = m.process_models[idx];
    m.process_models.erase(m.process_models.begin() + static_cast<std::ptrdiff_t>(idx));
    return EditError::Ok;
}

void DeleteProcessModel::revert(Model& m) {
    m.process_models.insert(m.process_models.begin() + static_cast<std::ptrdiff_t>(
                                                           std::min(index_, m.process_models.size())),
                            removed_);
}

std::size_t DeleteProcessModel::footprint() const {
    return 256 + detail::value_bytes(removed_.state_table);
}

// --- RenameProcessModel -------------------------------------------------------------------

RenameProcessModel::RenameProcessModel(std::string from, std::string to)
    : from_(std::move(from)), to_(std::move(to)) {}

std::string RenameProcessModel::describe() const {
    return "rename process model " + from_ + " to " + to_;
}

EditError RenameProcessModel::apply(Model& m) {
    if (EditError e = check_rename(m.process_models, from_, to_); e != EditError::Ok) return e;

    module_refs_.clear();
    table_ = false;
    model::ProcessModel* pm = find_by_name(m.process_models, from_);
    pm->name = to_;
    // The name inside the machine is the name an authored model registers under; see
    // `retarget_fsm_model`. A table that does not carry the old name is left alone, which is what
    // `false` means here, and the undo then leaves it alone too.
    table_ = retarget_fsm_model(pm->state_table, from_, to_);

    for (std::size_t i = 0; i < m.node_models.size(); ++i) {
        for (std::size_t j = 0; j < m.node_models[i].modules.size(); ++j) {
            model::Module& mod = m.node_models[i].modules[j];
            if (mod.process_model != from_) continue;
            mod.process_model = to_;
            module_refs_.push_back(ModuleRef{i, j});
        }
    }
    return EditError::Ok;
}

void RenameProcessModel::revert(Model& m) {
    if (model::ProcessModel* pm = find_by_name(m.process_models, to_); pm != nullptr) {
        pm->name = from_;
        if (table_) retarget_fsm_model(pm->state_table, to_, from_);
    }
    // Exactly the modules this rename rewrote, by position: a module that already said `to_`
    // before the rename is one the undo must not touch.
    for (const ModuleRef& r : module_refs_) {
        if (r.node_model >= m.node_models.size()) continue;
        std::vector<model::Module>& mods = m.node_models[r.node_model].modules;
        if (r.module >= mods.size()) continue;
        mods[r.module].process_model = from_;
    }
}

// --- AddNodeModel -------------------------------------------------------------------------

AddNodeModel::AddNodeModel(std::string name, std::string description) {
    nm_.name = std::move(name);
    nm_.description = std::move(description);
}

AddNodeModel::AddNodeModel(model::NodeModel nm) : nm_(std::move(nm)) {}

std::string AddNodeModel::describe() const { return "add node model " + nm_.name; }

EditError AddNodeModel::apply(Model& m) {
    problem_.clear();
    if (EditError e = check_new_name(m.node_models, nm_.name); e != EditError::Ok) return e;
    if (auto v = model::validate_node_model(nm_, m); !v.has_value()) {
        problem_ = problem_text(v.error());
        return EditError::DefinitionInvalid;
    }
    m.node_models.push_back(nm_);
    return EditError::Ok;
}

void AddNodeModel::revert(Model& m) {
    if (!m.node_models.empty()) m.node_models.pop_back();
}

// --- DeleteNodeModel ----------------------------------------------------------------------

DeleteNodeModel::DeleteNodeModel(std::string name) : name_(std::move(name)) {}

std::string DeleteNodeModel::describe() const { return "delete node model " + name_; }

EditError DeleteNodeModel::apply(Model& m) {
    blocked_by_.clear();
    references_ = 0;
    const std::size_t idx = index_of(m.node_models, name_);
    if (idx == m.node_models.size()) return EditError::NoSuchObject;

    for (const model::Node& n : m.nodes) {
        if (n.node_model != name_) continue;
        ++references_;
        if (blocked_by_.empty()) blocked_by_ = "the node " + quoted(n.name);
    }
    if (references_ > 0) return EditError::InUse;

    index_ = idx;
    removed_ = m.node_models[idx];
    m.node_models.erase(m.node_models.begin() + static_cast<std::ptrdiff_t>(idx));
    return EditError::Ok;
}

void DeleteNodeModel::revert(Model& m) {
    m.node_models.insert(
        m.node_models.begin() + static_cast<std::ptrdiff_t>(std::min(index_, m.node_models.size())),
        removed_);
}

// --- RenameNodeModel ----------------------------------------------------------------------

RenameNodeModel::RenameNodeModel(std::string from, std::string to)
    : from_(std::move(from)), to_(std::move(to)) {}

std::string RenameNodeModel::describe() const {
    return "rename node model " + from_ + " to " + to_;
}

EditError RenameNodeModel::apply(Model& m) {
    if (EditError e = check_rename(m.node_models, from_, to_); e != EditError::Ok) return e;

    node_refs_.clear();
    find_by_name(m.node_models, from_)->name = to_;
    for (std::size_t i = 0; i < m.nodes.size(); ++i) {
        if (m.nodes[i].node_model != from_) continue;
        m.nodes[i].node_model = to_;
        node_refs_.push_back(i);
    }
    return EditError::Ok;
}

void RenameNodeModel::revert(Model& m) {
    if (model::NodeModel* nm = find_by_name(m.node_models, to_); nm != nullptr) nm->name = from_;
    for (std::size_t i : node_refs_) {
        if (i < m.nodes.size()) m.nodes[i].node_model = from_;
    }
}

// --- AddPacketFormat ----------------------------------------------------------------------

AddPacketFormat::AddPacketFormat(std::string name, std::string description) {
    pf_.name = std::move(name);
    pf_.description = std::move(description);
}

AddPacketFormat::AddPacketFormat(model::PacketFormat pf) : pf_(std::move(pf)) {}

std::string AddPacketFormat::describe() const { return "add packet format " + pf_.name; }

EditError AddPacketFormat::apply(Model& m) {
    problem_.clear();
    if (EditError e = check_new_name(m.packet_formats, pf_.name); e != EditError::Ok) return e;
    if (auto v = model::validate_packet_format(pf_, m); !v.has_value()) {
        problem_ = problem_text(v.error());
        return EditError::DefinitionInvalid;
    }
    m.packet_formats.push_back(pf_);
    return EditError::Ok;
}

void AddPacketFormat::revert(Model& m) {
    if (!m.packet_formats.empty()) m.packet_formats.pop_back();
}

// --- DeletePacketFormat -------------------------------------------------------------------

DeletePacketFormat::DeletePacketFormat(std::string name) : name_(std::move(name)) {}

std::string DeletePacketFormat::describe() const { return "delete packet format " + name_; }

EditError DeletePacketFormat::apply(Model& m) {
    blocked_by_.clear();
    references_ = 0;
    const std::size_t idx = index_of(m.packet_formats, name_);
    if (idx == m.packet_formats.size()) return EditError::NoSuchObject;

    // A field of another header that carries it. The format being deleted is skipped: a format
    // that carries itself is one the loader refuses anyway, and counting its own field as a
    // reason not to delete it would make such a document impossible to repair.
    for (std::size_t i = 0; i < m.packet_formats.size(); ++i) {
        if (i == idx) continue;
        for (const model::PacketField& f : m.packet_formats[i].fields) {
            if (f.type != model::FieldType::Packet || f.format_ref != name_) continue;
            ++references_;
            if (blocked_by_.empty()) {
                blocked_by_ = "the field " + quoted(f.name) + " of packet format " +
                              quoted(m.packet_formats[i].name);
            }
        }
    }
    for (const model::ProcessModel& pm : m.process_models) {
        for (const std::string& ref : pm.packet_formats) {
            if (ref != name_) continue;
            ++references_;
            if (blocked_by_.empty()) blocked_by_ = "the process model " + quoted(pm.name);
        }
    }
    if (references_ > 0) return EditError::InUse;

    index_ = idx;
    removed_ = m.packet_formats[idx];
    m.packet_formats.erase(m.packet_formats.begin() + static_cast<std::ptrdiff_t>(idx));
    return EditError::Ok;
}

void DeletePacketFormat::revert(Model& m) {
    m.packet_formats.insert(m.packet_formats.begin() +
                                static_cast<std::ptrdiff_t>(std::min(index_, m.packet_formats.size())),
                            removed_);
}

// --- RenamePacketFormat -------------------------------------------------------------------

RenamePacketFormat::RenamePacketFormat(std::string from, std::string to)
    : from_(std::move(from)), to_(std::move(to)) {}

std::string RenamePacketFormat::describe() const {
    return "rename packet format " + from_ + " to " + to_;
}

EditError RenamePacketFormat::apply(Model& m) {
    if (EditError e = check_rename(m.packet_formats, from_, to_); e != EditError::Ok) return e;

    field_refs_.clear();
    process_refs_.clear();
    find_by_name(m.packet_formats, from_)->name = to_;
    for (std::size_t i = 0; i < m.packet_formats.size(); ++i) {
        std::vector<model::PacketField>& fields = m.packet_formats[i].fields;
        for (std::size_t j = 0; j < fields.size(); ++j) {
            if (fields[j].type != model::FieldType::Packet || fields[j].format_ref != from_) continue;
            fields[j].format_ref = to_;
            field_refs_.push_back(FieldRef{i, j});
        }
    }
    for (std::size_t i = 0; i < m.process_models.size(); ++i) {
        std::vector<std::string>& refs = m.process_models[i].packet_formats;
        for (std::size_t j = 0; j < refs.size(); ++j) {
            if (refs[j] != from_) continue;
            refs[j] = to_;
            process_refs_.push_back(ListRef{i, j});
        }
    }
    return EditError::Ok;
}

void RenamePacketFormat::revert(Model& m) {
    if (model::PacketFormat* pf = find_by_name(m.packet_formats, to_); pf != nullptr) {
        pf->name = from_;
    }
    for (const FieldRef& r : field_refs_) {
        if (r.format >= m.packet_formats.size()) continue;
        std::vector<model::PacketField>& fields = m.packet_formats[r.format].fields;
        if (r.field >= fields.size()) continue;
        fields[r.field].format_ref = from_;
    }
    for (const ListRef& r : process_refs_) {
        if (r.process_model >= m.process_models.size()) continue;
        std::vector<std::string>& refs = m.process_models[r.process_model].packet_formats;
        if (r.entry >= refs.size()) continue;
        refs[r.entry] = from_;
    }
}

}  // namespace netlab::ui
