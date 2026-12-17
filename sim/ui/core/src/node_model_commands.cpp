#include "netlab/ui/node_model_commands.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "netlab/ui/node_layout.hpp"  // computed_module_positions, kLayoutCoordLimit

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using model::Model;
using detail::can_sink_stream;
using detail::can_source_stream;
using detail::check_name;
using detail::find_by_name;
using detail::index_of;
using detail::may_have_process;
using detail::must_have_process;

constexpr std::int32_t kMaxStreamIndex = 65535;

// True when the link end described by (node name, module name) belongs to a node built from
// `node_model` and names `module`. A node model is a type: renaming one of its modules has to
// follow into every INSTANCE that named the module at a link end, and there may be many.
//
// The nodes are passed as an index because this is asked once per END of every link: looking
// each one up linearly is links x nodes, which measured 17.8 ms for one module rename on 2000
// nodes and 4000 links, and the same again to undo it.
bool endpoint_names(const detail::ByName<model::Node>& nodes, const std::string& node_model,
                    const std::string& node, const std::string& port, const std::string& module) {
    if (port != module) return false;
    const model::Node* n = nodes.get(node);
    return n != nullptr && n->node_model == node_model;
}

// The kinds a link end may name. `Link::a_module`/`b_module` is the transmitter or receiver the
// link attaches to, and the validator accepts nothing else there.
bool can_be_port(model::ModuleKind k) {
    return k == model::ModuleKind::Transmitter || k == model::ModuleKind::Receiver;
}

EditError check_connection(const model::NodeModel& nm, const model::Connection& c) {
    if (EditError e = check_name(c.name); e != EditError::Ok) return e;
    if (find_by_name(nm.connections, c.name) != nullptr) return EditError::NameInUse;
    const model::Module* src = find_by_name(nm.modules, c.src_module);
    const model::Module* dst = find_by_name(nm.modules, c.dst_module);
    if (src == nullptr || dst == nullptr) return EditError::NoSuchObject;

    if (c.kind == model::ConnKind::Stream) {
        if (!c.src_stat.empty() || !c.dst_stat.empty()) return EditError::ValueInvalid;
        if (c.src_index < 0 || c.src_index > kMaxStreamIndex) return EditError::IndexOutOfRange;
        if (c.dst_index < 0 || c.dst_index > kMaxStreamIndex) return EditError::IndexOutOfRange;
        if (!can_source_stream(src->kind) || !can_sink_stream(dst->kind)) return EditError::KindInvalid;
        // One output stream feeds exactly one input stream. `Network::add_stream` refuses the
        // second with Errc::Duplicate ("output stream N of <module> already connected"), so a
        // node model holding two is one that cannot be instantiated.
        for (const model::Connection& other : nm.connections) {
            if (other.kind != model::ConnKind::Stream) continue;
            if (other.src_module == c.src_module && other.src_index == c.src_index) {
                return EditError::InUse;
            }
        }
        return EditError::Ok;
    }
    if (c.src_stat.empty() || c.dst_stat.empty()) return EditError::ValueInvalid;
    if (EditError e = check_name(c.src_stat); e != EditError::Ok) return e;
    if (EditError e = check_name(c.dst_stat); e != EditError::Ok) return e;
    // A .nlm statwire carries no index: the loader numbers them per destination in node-model
    // order, and the validator rejects a non-zero index outright.
    if (c.src_index != 0 || c.dst_index != 0) return EditError::IndexOutOfRange;
    return EditError::Ok;
}

}  // namespace

// --- AddModule ---------------------------------------------------------------------------

AddModule::AddModule(std::string node_model, model::Module module)
    : nm_(std::move(node_model)), module_(std::move(module)) {}

std::string AddModule::describe() const { return "add module " + module_.name; }

EditError AddModule::apply(Model& m) {
    if (EditError e = check_name(module_.name); e != EditError::Ok) return e;
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    if (find_by_name(nm->modules, module_.name) != nullptr) return EditError::NameInUse;
    if (!module_.process_model.empty()) {
        if (!may_have_process(module_.kind)) return EditError::KindInvalid;
        if (find_by_name(m.process_models, module_.process_model) == nullptr) {
            return EditError::NoSuchObject;
        }
    } else if (must_have_process(module_.kind)) {
        return EditError::KindInvalid;
    }
    nm->modules.push_back(module_);
    return EditError::Ok;
}

void AddModule::revert(Model& m) {
    if (model::NodeModel* nm = find_by_name(m.node_models, nm_); nm != nullptr) {
        nm->modules.pop_back();
    }
}

// --- DeleteModule ------------------------------------------------------------------------

DeleteModule::DeleteModule(std::string node_model, std::string module)
    : nm_(std::move(node_model)), module_(std::move(module)) {}

std::string DeleteModule::describe() const { return "delete module " + module_; }

EditError DeleteModule::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    const std::size_t idx = index_of(nm->modules, module_);
    if (idx == nm->modules.size()) return EditError::NoSuchObject;

    removed_ = nm->modules[idx];
    index_ = idx;

    conns_.clear();
    for (std::size_t i = 0; i < nm->connections.size(); ++i) {
        const model::Connection& c = nm->connections[i];
        if (c.src_module == module_ || c.dst_module == module_) conns_.emplace_back(i, c);
    }
    // Erase from the back so each recorded index still names the right element as we go.
    for (auto r = conns_.rbegin(); r != conns_.rend(); ++r) {
        nm->connections.erase(nm->connections.begin() + static_cast<std::ptrdiff_t>(r->first));
    }
    nm->modules.erase(nm->modules.begin() + static_cast<std::ptrdiff_t>(idx));

    endpoints_.clear();
    const detail::ByName<model::Node> nodes(m.nodes);  // nothing below changes `m.nodes`
    for (std::size_t i = 0; i < m.links.size(); ++i) {
        model::Link& l = m.links[i];
        if (endpoint_names(nodes, nm_, l.a, l.a_module, module_)) {
            endpoints_.emplace_back(i, false);
            l.a_module.clear();
        }
        if (endpoint_names(nodes, nm_, l.b, l.b_module, module_)) {
            endpoints_.emplace_back(i, true);
            l.b_module.clear();
        }
    }
    return EditError::Ok;
}

void DeleteModule::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    nm->modules.insert(nm->modules.begin() + static_cast<std::ptrdiff_t>(index_), removed_);
    // Ascending, so every earlier connection is back before a later index is used.
    for (const auto& [index, conn] : conns_) {
        nm->connections.insert(nm->connections.begin() + static_cast<std::ptrdiff_t>(index), conn);
    }
    for (const auto& [index, is_b] : endpoints_) {
        if (index >= m.links.size()) continue;
        if (is_b) {
            m.links[index].b_module = module_;
        } else {
            m.links[index].a_module = module_;
        }
    }
}

// --- RenameModule ------------------------------------------------------------------------

RenameModule::RenameModule(std::string node_model, std::string from, std::string to)
    : nm_(std::move(node_model)), from_(std::move(from)), to_(std::move(to)) {}

std::string RenameModule::describe() const { return "rename module " + from_ + " to " + to_; }

EditError RenameModule::apply(Model& m) {
    if (EditError e = check_name(to_); e != EditError::Ok) return e;
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    model::Module* mod = find_by_name(nm->modules, from_);
    if (mod == nullptr) return EditError::NoSuchObject;
    if (to_ != from_ && find_by_name(nm->modules, to_) != nullptr) return EditError::NameInUse;

    conns_ = endpoints_ = 0;
    mod->name = to_;
    for (model::Connection& c : nm->connections) {
        if (c.src_module == from_) { c.src_module = to_; ++conns_; }
        if (c.dst_module == from_) { c.dst_module = to_; ++conns_; }
    }
    const detail::ByName<model::Node> nodes(m.nodes);
    for (model::Link& l : m.links) {
        if (endpoint_names(nodes, nm_, l.a, l.a_module, from_)) { l.a_module = to_; ++endpoints_; }
        if (endpoint_names(nodes, nm_, l.b, l.b_module, from_)) { l.b_module = to_; ++endpoints_; }
    }
    return EditError::Ok;
}

void RenameModule::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    if (model::Module* mod = find_by_name(nm->modules, to_); mod != nullptr) mod->name = from_;
    for (model::Connection& c : nm->connections) {
        if (c.src_module == to_) c.src_module = from_;
        if (c.dst_module == to_) c.dst_module = from_;
    }
    const detail::ByName<model::Node> nodes(m.nodes);
    for (model::Link& l : m.links) {
        if (endpoint_names(nodes, nm_, l.a, l.a_module, to_)) l.a_module = from_;
        if (endpoint_names(nodes, nm_, l.b, l.b_module, to_)) l.b_module = from_;
    }
}

// --- SetModuleKind -----------------------------------------------------------------------

SetModuleKind::SetModuleKind(std::string node_model, std::string module, model::ModuleKind kind)
    : nm_(std::move(node_model)), module_(std::move(module)), kind_(kind) {}

std::string SetModuleKind::describe() const { return "change the kind of " + module_; }

EditError SetModuleKind::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr) return EditError::NoSuchObject;
    if (static_cast<std::uint8_t>(kind_) > static_cast<std::uint8_t>(model::ModuleKind::Other)) {
        return EditError::KindInvalid;
    }
    if (!mod->process_model.empty() && !may_have_process(kind_)) return EditError::KindInvalid;
    if (mod->process_model.empty() && must_have_process(kind_)) return EditError::KindInvalid;
    for (const model::Connection& c : nm->connections) {
        if (c.kind != model::ConnKind::Stream) continue;
        if (c.src_module == module_ && !can_source_stream(kind_)) return EditError::KindInvalid;
        if (c.dst_module == module_ && !can_sink_stream(kind_)) return EditError::KindInvalid;
    }
    // A module a link names as its port has to stay something a link may name. The validator's
    // rule is exactly the two transceiver kinds ("module 'x' is not a transmitter or receiver"),
    // and the links live in another editor entirely: a node-editor edit that invalidates an
    // object on the project canvas is a complaint the user sees nowhere near what they did.
    if (!can_be_port(kind_)) {
        // Indexed, like the rename above: this is asked once per END of every link, and a linear
        // lookup each time is links x nodes - the cost the robustness review measured at 17.8 ms
        // on 2000 nodes and 4000 links. The two reviews of this module landed on the same helper
        // from opposite sides, one adding this caller and the other making it take an index.
        const detail::ByName<model::Node> nodes(m.nodes);
        for (const model::Link& l : m.links) {
            if (endpoint_names(nodes, nm_, l.a, l.a_module, module_) ||
                endpoint_names(nodes, nm_, l.b, l.b_module, module_)) {
                return EditError::InUse;
            }
        }
    }
    old_kind_ = mod->kind;
    mod->kind = kind_;
    return EditError::Ok;
}

void SetModuleKind::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    if (model::Module* mod = find_by_name(nm->modules, module_); mod != nullptr) mod->kind = old_kind_;
}

// --- SetProcessModel ---------------------------------------------------------------------

SetProcessModel::SetProcessModel(std::string node_model, std::string module, std::string process_model)
    : nm_(std::move(node_model)), module_(std::move(module)), process_model_(std::move(process_model)) {}

std::string SetProcessModel::describe() const {
    return process_model_.empty() ? "clear the process model of " + module_
                                  : "set " + module_ + " to run " + process_model_;
}

EditError SetProcessModel::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr) return EditError::NoSuchObject;
    if (process_model_.empty()) {
        if (must_have_process(mod->kind)) return EditError::KindInvalid;
    } else {
        if (!may_have_process(mod->kind)) return EditError::KindInvalid;
        if (find_by_name(m.process_models, process_model_) == nullptr) return EditError::NoSuchObject;
    }
    old_ = mod->process_model;
    mod->process_model = process_model_;
    return EditError::Ok;
}

void SetProcessModel::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    if (model::Module* mod = find_by_name(nm->modules, module_); mod != nullptr) {
        mod->process_model = old_;
    }
}

// --- MoveModule --------------------------------------------------------------------------

MoveModule::MoveModule(std::string node_model, std::string module, double x, double y)
    : nm_(std::move(node_model)), module_(std::move(module)), x_(x), y_(y) {}

std::string MoveModule::describe() const { return "move " + module_; }

EditError MoveModule::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr) return EditError::NoSuchObject;
    // What the validator refuses, this refuses. A NaN or an infinity is not a position.
    if (!std::isfinite(x_) || !std::isfinite(y_)) return EditError::ValueInvalid;
    // A finite coordinate far outside anything a pointer could reach is clamped rather than
    // refused: see `ui::kLayoutCoordLimit`. The clamped value is what `x()`/`y()` report, so a
    // caller is told what was stored rather than what it asked for.
    x_ = std::clamp(x_, -kLayoutCoordLimit, kLayoutCoordLimit);
    y_ = std::clamp(y_, -kLayoutCoordLimit, kLayoutCoordLimit);
    // A click is a press and a release at one place, which is a move to where the module already
    // is - and an undo entry that undoes nothing plus a document claiming unsaved changes. The
    // module must already BE placed for that to hold: placing one for the first time at exactly
    // the coordinates it happened to carry while unplaced is a real edit.
    if (mod->has_position && mod->x == x_ && mod->y == y_) return EditError::NothingToDo;
    old_x_ = mod->x;
    old_y_ = mod->y;
    old_placed_ = mod->has_position;
    mod->x = x_;
    mod->y = y_;
    mod->has_position = true;
    return EditError::Ok;
}

void MoveModule::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    if (model::Module* mod = find_by_name(nm->modules, module_); mod != nullptr) {
        mod->x = old_x_;
        mod->y = old_y_;
        // Back to UNPLACED if that is what it was. Undoing the first drag of a module has to
        // give the layout engine its module back, not leave it pinned where the drag began.
        mod->has_position = old_placed_;
    }
}

bool MoveModule::absorb(const Command& next) {
    const MoveModule* m = dynamic_cast<const MoveModule*>(&next);
    return m != nullptr && merge(*m);
}

bool MoveModule::merge(const MoveModule& next) {
    if (next.nm_ != nm_ || next.module_ != module_) return false;
    // The ORIGINAL old position stays, including whether there was one: one undo goes back to
    // where the drag started, not to wherever the pointer was one event ago.
    x_ = next.x_;
    y_ = next.y_;
    return true;
}

// --- ArrangeNodeModel ----------------------------------------------------------------------

ArrangeNodeModel::ArrangeNodeModel(std::string node_model) : nm_(std::move(node_model)) {}

std::string ArrangeNodeModel::describe() const { return "arrange " + nm_; }

EditError ArrangeNodeModel::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    // Computed with nothing stored taken into account, which is what makes this the arrangement
    // a model is GIVEN rather than a rearrangement of the one it has.
    const std::vector<Point> want = computed_module_positions(m, nm_);
    if (want.size() != nm->modules.size()) return EditError::NoSuchObject;
    bool changes = false;
    for (std::size_t i = 0; i < want.size(); ++i) {
        const model::Module& mod = nm->modules[i];
        if (!mod.has_position || mod.x != want[i].x || mod.y != want[i].y) {
            changes = true;
            break;
        }
    }
    // Every module already where the engine would put it: the edit asks for the state the model
    // is in. `Ok` here would cost an undo entry, a discarded redo branch and a modified flag.
    if (!changes) return EditError::NothingToDo;
    before_.clear();
    before_.reserve(nm->modules.size());
    for (std::size_t i = 0; i < nm->modules.size(); ++i) {
        model::Module& mod = nm->modules[i];
        before_.push_back(Where{mod.x, mod.y, mod.has_position});
        mod.x = want[i].x;
        mod.y = want[i].y;
        mod.has_position = true;
    }
    return EditError::Ok;
}

void ArrangeNodeModel::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    if (nm->modules.size() != before_.size()) return;
    for (std::size_t i = 0; i < before_.size(); ++i) {
        nm->modules[i].x = before_[i].x;
        nm->modules[i].y = before_[i].y;
        nm->modules[i].has_position = before_[i].placed;
    }
}

std::size_t ArrangeNodeModel::footprint() const {
    return sizeof(ArrangeNodeModel) + nm_.size() + before_.size() * sizeof(Where);
}

// --- SetModuleAttr -----------------------------------------------------------------------

SetModuleAttr::SetModuleAttr(std::string node_model, std::string module, std::string attr,
                             model::Value value)
    : nm_(std::move(node_model)), module_(std::move(module)), attr_(std::move(attr)),
      value_(std::move(value)) {}

std::string SetModuleAttr::describe() const { return "set " + attr_ + " on " + module_; }

EditError SetModuleAttr::apply(Model& m) {
    if (EditError e = check_name(attr_); e != EditError::Ok) return e;
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr) return EditError::NoSuchObject;
    auto it = std::find_if(mod->attrs.begin(), mod->attrs.end(),
                           [&](const model::NamedValue& nv) { return nv.name == attr_; });
    if (it == mod->attrs.end()) {
        existed_ = false;
        index_ = mod->attrs.size();
        mod->attrs.push_back(model::NamedValue{attr_, value_});
        return EditError::Ok;
    }
    existed_ = true;
    index_ = static_cast<std::size_t>(it - mod->attrs.begin());
    old_value_ = it->value;
    it->value = value_;
    return EditError::Ok;
}

void SetModuleAttr::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr || index_ >= mod->attrs.size()) return;
    if (existed_) {
        mod->attrs[index_].value = old_value_;
    } else {
        mod->attrs.erase(mod->attrs.begin() + static_cast<std::ptrdiff_t>(index_));
    }
}

// --- ClearModuleAttr ---------------------------------------------------------------------

ClearModuleAttr::ClearModuleAttr(std::string node_model, std::string module, std::string attr)
    : nm_(std::move(node_model)), module_(std::move(module)), attr_(std::move(attr)) {}

std::string ClearModuleAttr::describe() const { return "clear " + attr_ + " on " + module_; }

EditError ClearModuleAttr::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr) return EditError::NoSuchObject;
    auto it = std::find_if(mod->attrs.begin(), mod->attrs.end(),
                           [&](const model::NamedValue& nv) { return nv.name == attr_; });
    if (it == mod->attrs.end()) return EditError::NothingToDo;
    index_ = static_cast<std::size_t>(it - mod->attrs.begin());
    old_value_ = it->value;
    mod->attrs.erase(it);
    return EditError::Ok;
}

void ClearModuleAttr::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    model::Module* mod = find_by_name(nm->modules, module_);
    if (mod == nullptr || index_ > mod->attrs.size()) return;
    // Back at the index it came from: `.nlm` sorts a module's attributes when it writes them,
    // but `model::Model::operator==` compares the lists as they stand, and an apply-revert test
    // that compared equal only after a save would be testing the writer.
    mod->attrs.insert(mod->attrs.begin() + static_cast<std::ptrdiff_t>(index_),
                      model::NamedValue{attr_, old_value_});
}

// --- Connect / Disconnect ----------------------------------------------------------------

Connect::Connect(std::string node_model, model::Connection conn)
    : nm_(std::move(node_model)), conn_(std::move(conn)) {}

Connect Connect::stream(std::string node_model, std::string name, std::string src_module,
                        std::int32_t src_index, std::string dst_module, std::int32_t dst_index) {
    model::Connection c;
    c.name = std::move(name);
    c.kind = model::ConnKind::Stream;
    c.src_module = std::move(src_module);
    c.src_index = src_index;
    c.dst_module = std::move(dst_module);
    c.dst_index = dst_index;
    return Connect(std::move(node_model), std::move(c));
}

Connect Connect::stat_wire(std::string node_model, std::string name, std::string src_module,
                           std::string src_stat, std::string dst_module, std::string dst_stat) {
    model::Connection c;
    c.name = std::move(name);
    c.kind = model::ConnKind::StatWire;
    c.src_module = std::move(src_module);
    c.dst_module = std::move(dst_module);
    c.src_stat = std::move(src_stat);
    c.dst_stat = std::move(dst_stat);
    return Connect(std::move(node_model), std::move(c));
}

std::string Connect::describe() const {
    return (conn_.kind == model::ConnKind::Stream ? "connect " : "wire ") + conn_.src_module +
           " to " + conn_.dst_module;
}

EditError Connect::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    if (EditError e = check_connection(*nm, conn_); e != EditError::Ok) return e;
    nm->connections.push_back(conn_);
    return EditError::Ok;
}

void Connect::revert(Model& m) {
    if (model::NodeModel* nm = find_by_name(m.node_models, nm_); nm != nullptr) {
        nm->connections.pop_back();
    }
}

Disconnect::Disconnect(std::string node_model, std::string connection)
    : nm_(std::move(node_model)), conn_name_(std::move(connection)) {}

std::string Disconnect::describe() const { return "disconnect " + conn_name_; }

EditError Disconnect::apply(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return EditError::NoSuchObject;
    const std::size_t idx = index_of(nm->connections, conn_name_);
    if (idx == nm->connections.size()) return EditError::NoSuchObject;
    removed_ = nm->connections[idx];
    index_ = idx;
    nm->connections.erase(nm->connections.begin() + static_cast<std::ptrdiff_t>(idx));
    return EditError::Ok;
}

void Disconnect::revert(Model& m) {
    model::NodeModel* nm = find_by_name(m.node_models, nm_);
    if (nm == nullptr) return;
    nm->connections.insert(nm->connections.begin() + static_cast<std::ptrdiff_t>(index_), removed_);
}

}  // namespace netlab::ui
