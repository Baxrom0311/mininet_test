// Editing a node model: the modules a node is made of and the connections between them.
//
// Every command here names the node model it edits, because a document holds several and the
// editor has one of them open. The reason these commands validate as hard as they do is in the
// specification: a stream index that is wrong builds a node model that compiles and does
// nothing, and the engine will not tell you - it instantiates the network, the packets go
// nowhere, and the run reports zeros. So a command refuses exactly what the engine refuses when
// it instantiates a network, and allows exactly what the engine accepts.
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "netlab/ui/command.hpp"

namespace netlab::ui {

// --- modules -----------------------------------------------------------------------------

class AddModule final : public Command {
public:
    AddModule(std::string node_model, model::Module module);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_;
    model::Module module_;
};

// Deleting a module takes its connections with it - a connection whose source or destination is
// gone is a model the loader refuses - and clears the endpoint reference of every link that used
// the module as its transmitter or receiver. The link itself stays: a link with no named port is
// valid (the engine picks a port), while a link naming a module that does not exist is not. All
// of it comes back on revert, connections in the positions they held.
class DeleteModule final : public Command {
public:
    DeleteModule(std::string node_model, std::string module);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    // What the delete cost, for a view that wants to say so before doing it. Valid after apply.
    std::size_t connections_removed() const { return conns_.size(); }
    std::size_t endpoints_cleared() const { return endpoints_.size(); }

private:
    std::string nm_, module_;
    model::Module removed_;
    std::size_t index_ = 0;
    std::vector<std::pair<std::size_t, model::Connection>> conns_;  // ascending by index
    // (link index, which end) of every link endpoint that named this module.
    std::vector<std::pair<std::size_t, bool>> endpoints_;  // bool: true = the `b` end
};

// A module's name is how its connections and a link's endpoint reference it, so a rename has to
// follow into both or the model breaks.
class RenameModule final : public Command {
public:
    RenameModule(std::string node_model, std::string from, std::string to);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    std::size_t connections_rewritten() const { return conns_; }
    std::size_t endpoints_rewritten() const { return endpoints_; }

private:
    std::string nm_, from_, to_;
    std::size_t conns_ = 0, endpoints_ = 0;
};

// Changing a module's kind can invalidate what is already wired to it: a transmitter has no
// output stream, a receiver has no input stream, and only a processor, a queue or a generator
// may name a process model. Rather than silently dropping the connections that the new kind
// cannot carry, this refuses with `KindInvalid` and leaves the user to disconnect first - the
// one case in this layer where an edit is refused for a reason other than "that object is not
// there", because the alternative is a kind change that deletes wiring the user cannot see.
// Refused when the new kind cannot do what the module is already doing: source or sink a stream
// that is wired to it (the engine's `is_source`/`is_sink` rule), hold the process model it runs,
// or - `InUse` - stay the port a link names, which only a transmitter or a receiver may be.
class SetModuleKind final : public Command {
public:
    SetModuleKind(std::string node_model, std::string module, model::ModuleKind kind);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_, module_;
    model::ModuleKind kind_{};
    model::ModuleKind old_kind_{};
};

// Binds a module to a process model, or clears the binding with an empty name. A processor must
// have one (the validator says so), so clearing a processor's process model is `KindInvalid`.
class SetProcessModel final : public Command {
public:
    SetProcessModel(std::string node_model, std::string module, std::string process_model);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_, module_, process_model_, old_;
};

// Where a module is DRAWN, which since 2026-12-17 is a fact the model carries
// (`model::Module::x`, `::y`, `::has_position`) rather than something the layout engine decides
// on its own. `sim/docs/model-authoring.md` 4a is the decision; the short version is that a
// 64-port switch holds close to two hundred modules and no automatic arrangement can serve it,
// because which port belongs beside which is knowledge the author has and the model does not.
//
// The position is the CENTRE of the module's box, in layout units - the same unit and the same
// convention as `ui::MoveNode` uses for a node on the project canvas.
//
// WHAT IT REFUSES. A non-finite coordinate is `ValueInvalid`: `model::validate` requires a
// coordinate to be finite, and a command refuses what the validator refuses. A finite one is
// CLAMPED to `ui::kLayoutCoordLimit` rather than refused - a drag cannot reach that far, so a
// coordinate out there came from arithmetic rather than from a user, and clamping keeps the
// module somewhere a pointer can still reach it.
//
// ONE DRAG IS ONE UNDO ENTRY. `absorb` merges a later move of the SAME module, so
// `Document::run_coalescing` collapses the stream of moves a drag produces into one entry whose
// revert goes back to where the drag started - including back to "not placed at all", if that is
// what the module was before the user first touched it. This is `MoveNode`'s shape exactly, and
// deliberately so: two editors that collapse a drag differently would be two editors.
class MoveModule final : public Command {
public:
    MoveModule(std::string node_model, std::string module, double x, double y);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    bool merge(const MoveModule& next);
    bool absorb(const Command& next) override;

    // What was actually stored, after the clamp. Valid after a successful apply.
    double x() const { return x_; }
    double y() const { return y_; }

private:
    std::string nm_, module_;
    double x_ = 0.0, y_ = 0.0;
    double old_x_ = 0.0, old_y_ = 0.0;
    bool old_placed_ = false;
};

// Throws away the stored positions of one node model and gives it the computed arrangement
// instead - the "arrange automatically" of `sim/docs/model-authoring.md` open item 6.
//
// WHY THE EDITORS KEEP IT. Storing positions makes it possible to reach a state no gesture can
// get out of: two hundred modules a script placed on top of each other, or a diagram arranged by
// somebody else at a scale this user cannot work at. Without this the only cure is two hundred
// drags. It is also what keeps `ui::layout_of_node_model` reachable by a user rather than only by
// the path that reads an old document, which is the condition 4a puts on not deleting it.
//
// IT IS SAFE BECAUSE IT IS ONE UNDO ENTRY. The previous position of every module is remembered
// exactly, including which modules had none, so a hand arrangement thrown away by mistake comes
// back with one undo. That is the whole reason a command that destroys an author's work is an
// acceptable thing to offer.
//
// `NothingToDo` when every module already sits exactly where the engine would put it, which is
// the state the edit asks for.
class ArrangeNodeModel final : public Command {
public:
    explicit ArrangeNodeModel(std::string node_model);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;
    std::size_t footprint() const override;

    // How many modules the arrangement moved. Valid after a successful apply.
    std::size_t modules_arranged() const { return before_.size(); }

private:
    struct Where {
        double x = 0.0, y = 0.0;
        bool placed = false;
    };
    std::string nm_;
    // One entry per module, in `NodeModel::modules` order, as it was before the arrange.
    std::vector<Where> before_;
};

// One attribute of one module. The node and link forms of this live in `commands.hpp`; a module
// is the third place a `NamedValue` list hangs off, and it needs the node model's name as well
// as the module's, which is why it is a separate command rather than another `SetAttr::Target`.
class SetModuleAttr final : public Command {
public:
    SetModuleAttr(std::string node_model, std::string module, std::string attr, model::Value value);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_, module_, attr_;
    model::Value value_;
    bool existed_ = false;
    model::Value old_value_;
    std::size_t index_ = 0;
};

// Takes one attribute assignment off a module, which is the module form of `ui::ClearAttr`.
//
// It is here because `SetModuleAttr` alone cannot undo itself from the user's side: a module's
// attributes have NO SCHEMA in this format - `model::validate` checks their names and the shape
// of their values with `check_named_values` and nothing else - so there is no default to set a
// value back to, and "the attribute is not assigned" is a state only a delete can reach. Without
// this, an attribute typed into a module by mistake could be changed for ever and never removed.
// `NothingToDo` when the module does not assign it, which is the state the edit asks for.
class ClearModuleAttr final : public Command {
public:
    ClearModuleAttr(std::string node_model, std::string module, std::string attr);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_, module_, attr_;
    model::Value old_value_;
    std::size_t index_ = 0;
};

// --- connections -------------------------------------------------------------------------

// Wires two modules together, as a packet stream or as a statistic wire.
//
// What this refuses, and why each one is the engine's rule rather than a preference:
//   * a module that is not in the node model                      -> NoSuchObject
//   * a stream out of a transmitter or into a receiver             -> KindInvalid
//   * an index outside 0..65535, or a non-zero index on a statwire -> IndexOutOfRange
//   * a statwire without both statistic names, or a stream with    -> ValueInvalid
//     either of them
//   * a second stream out of an output index that is already wired -> InUse
//     (`Network::add_stream` reports Errc::Duplicate for it, so a model that holds two is a
//     model that cannot be instantiated; the destination index is NOT exclusive, because the
//     engine accepts several streams arriving on one input index)
class Connect final : public Command {
public:
    Connect(std::string node_model, model::Connection conn);
    // A stream, with the two indices spelled out, which is the form an editor builds.
    static Connect stream(std::string node_model, std::string name, std::string src_module,
                          std::int32_t src_index, std::string dst_module, std::int32_t dst_index);
    // A statistic wire: no indices, two statistic names.
    static Connect stat_wire(std::string node_model, std::string name, std::string src_module,
                             std::string src_stat, std::string dst_module, std::string dst_stat);

    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_;
    model::Connection conn_;
};

class Disconnect final : public Command {
public:
    Disconnect(std::string node_model, std::string connection);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    std::string nm_, conn_name_;
    model::Connection removed_;
    std::size_t index_ = 0;
};

}  // namespace netlab::ui
