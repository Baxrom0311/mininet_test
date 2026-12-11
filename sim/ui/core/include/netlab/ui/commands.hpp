// The first command set: the objects a project editor places on a canvas, and the attributes
// they carry. Node models, process machines and packet formats have their own editors and their
// own commands; they are not in this header.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "netlab/ui/command.hpp"

namespace netlab::ui {

// A scenario override that a delete had to take with it, and where it came back to. Deleting a
// node or a link leaves every override that names it dangling, and `model::validate` rejects
// those ("unknown node", "unknown link"), so the delete owns them the same way it owns the links
// that ended on the node.
struct RemovedOverride {
    std::size_t scenario = 0;
    std::size_t index = 0;
    model::Override removed;
};

// --- nodes -------------------------------------------------------------------------------

class AddNode final : public Command {
public:
    AddNode(std::string name, std::string node_model, double x, double y, std::string subnet = {});
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    model::Node node_;
};

// Deleting a node deletes the links that end on it. Both come back on revert, in the positions
// they held, because `.nlm` is written canonically and two models that differ only in list order
// are not equal - an undo that restored a link to the end of the list would leave a document
// that no longer matches the file it was loaded from.
class DeleteNode final : public Command {
public:
    explicit DeleteNode(std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    // How many links went with the node. Valid after a successful apply; a view uses it to tell
    // the user what a delete is about to cost them.
    std::size_t links_removed() const { return links_.size(); }

    // How many scenario overrides went with it. An override that names an object the model no
    // longer holds is a document the validator REFUSES, so a delete that left them behind would
    // turn an ordinary edit into an invalid document the user then has to repair by hand.
    std::size_t overrides_removed() const { return overrides_.size(); }

private:
    std::string name_;
    model::Node node_;
    std::size_t node_index_ = 0;
    // Each removed link with the index it came from, ascending, so revert can put them back by
    // inserting from the front.
    std::vector<std::pair<std::size_t, model::Link>> links_;
    // The overrides that named this node or one of the links that went with it: the scenario it
    // was in, the position it held there, and the override itself. Ascending in both indices.
    std::vector<RemovedOverride> overrides_;
};

class MoveNode final : public Command {
public:
    MoveNode(std::string name, double x, double y);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    // Dragging produces a stream of moves of one object; collapsing them keeps one drag worth
    // one undo. Returns false when `next` is a move of a different node, which the caller takes
    // as "this drag is over". `Document::run_coalescing` is what reaches this through `absorb`;
    // `Document::run` never collapses anything, because it cannot know where a gesture begins.
    bool merge(const MoveNode& next);
    bool absorb(const Command& next) override;

private:
    std::string name_;
    double x_ = 0.0, y_ = 0.0;
    double old_x_ = 0.0, old_y_ = 0.0;
};

// A rename is not a field assignment: a node's name is how links, scenario overrides and
// statistic selections refer to it, and all of those have to follow it or the model breaks.
class RenameNode final : public Command {
public:
    RenameNode(std::string from, std::string to);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    // What the rename had to rewrite, for a view that wants to tell the user. Valid after apply.
    std::size_t links_rewritten() const { return links_; }
    std::size_t overrides_rewritten() const { return overrides_; }
    std::size_t statistics_rewritten() const { return stats_; }

private:
    // Where a reference lived, so that the undo rewrites exactly the places the rename wrote and
    // nothing else. Matching by name a second time is not the same thing: a reference that
    // already said `to_` before the rename is legal in a document under construction - a
    // statistic selection's scope need not name a node at all, and the validator allows a
    // pattern there - and a name-matching undo would point it at the old name too.
    struct LinkRef {
        std::size_t index = 0;
        bool second = false;  // the `b` end rather than the `a` end
    };
    struct ScenarioRef {
        std::size_t scenario = 0;
        std::size_t index = 0;
    };

    std::string from_, to_;
    std::size_t links_ = 0, overrides_ = 0, stats_ = 0;
    std::vector<LinkRef> link_refs_;
    std::vector<ScenarioRef> override_refs_;
    std::vector<ScenarioRef> stat_refs_;
};

// --- links -------------------------------------------------------------------------------

class AddLink final : public Command {
public:
    AddLink(std::string name, std::string link_model, std::string a, std::string b);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    model::Link link_;
};

class DeleteLink final : public Command {
public:
    explicit DeleteLink(std::string name);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    std::size_t overrides_removed() const { return overrides_.size(); }

private:
    std::string name_;
    model::Link link_;
    std::size_t index_ = 0;
    std::vector<RemovedOverride> overrides_;
};

// --- subnets -----------------------------------------------------------------------------

class AddSubnet final : public Command {
public:
    AddSubnet(std::string name, double x, double y, std::string parent = {});
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    model::Subnet subnet_;
};

// A subnet carries `x` and `y` exactly as a node does, and a canvas draws it as an icon the user
// drags, so it needs its own move: `MoveNode` moves a node and there was nothing that moved a
// subnet. Everything else about it is `MoveNode`'s shape, including the collapse of a drag into
// one undo entry through `Document::run_coalescing`.
class MoveSubnet final : public Command {
public:
    MoveSubnet(std::string name, double x, double y);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

    // Collapses the next move of the SAME subnet into this one, keeping the position the gesture
    // started from so that one undo goes all the way back. False for a move of anything else,
    // which the caller reads as "that drag is over".
    bool merge(const MoveSubnet& next);
    bool absorb(const Command& next) override;

private:
    std::string name_;
    double x_ = 0.0, y_ = 0.0;
    double old_x_ = 0.0, old_y_ = 0.0;
};

// Moving an object between subnets is one command whether the object is a node or a subnet,
// because to a user it is one gesture. A subnet cannot be moved into itself or into any subnet
// below it; that is `WouldCycle`, and it is checked by walking the parent chain rather than by
// comparing names once.
class Reparent final : public Command {
public:
    enum class Kind : std::uint8_t { Node, Subnet };
    Reparent(Kind kind, std::string name, std::string new_parent);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    Kind kind_;
    std::string name_, new_parent_, old_parent_;
};

// --- attributes --------------------------------------------------------------------------

// Sets one attribute of a node or a link. An attribute that is not there yet is appended; one
// that is there is overwritten, and the old value comes back on revert. This is the command a
// property sheet produces on every edit, so it has to be cheap and exact.
class SetAttr final : public Command {
public:
    enum class Target : std::uint8_t { Node, Link };
    SetAttr(Target target, std::string object, std::string attr, model::Value value);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    Target target_;
    std::string object_, attr_;
    model::Value value_;
    bool existed_ = false;
    model::Value old_value_;
    std::size_t index_ = 0;
};

// Deletes a SET of nodes and links as one edit.
//
// WHY THIS EXISTS, since `DeleteNode` and `DeleteLink` already do the work. A view that deletes
// a selection by submitting one command per object pays the whole document's price once per
// object: every accepted command revalidates the model, prunes the selection and makes the frame
// tell every editor, and an editor that redraws a scope then rebuilds it. Measured on a project
// of 2000 nodes and 4000 links, deleting the 5908 objects `Select all` selects cost 10 069 ms
// optimised and 337 624 ms - five minutes and thirty-eight seconds - in the development build,
// with the window answering nothing, against 90 ms and 6189 ms for the same delete as one
// command. It is also one undo entry rather than 5908, which is what a user means by "undo that
// delete": the Undo after the slow one brought back a single object.
//
// The order is the order a selection has to be deleted in: the links named here go first,
// because `DeleteNode` takes the links that end on its node with it, and a node deleted first
// would leave an explicitly named link already gone. A name this model does not hold is SKIPPED
// rather than refused - a selection is a set of names and a view may hold one that an edit from
// somewhere else has taken away - and `apply` answers `NoSuchObject` only when nothing at all
// was there, which leaves the model untouched exactly as every other refusal does.
class DeleteObjects final : public Command {
public:
    DeleteObjects(std::vector<std::string> nodes, std::vector<std::string> links);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;
    std::size_t footprint() const override;

    // What went, counted after a successful apply, so that a view can tell the user. Links that
    // a node took with it are not in `links_deleted`: they were not named.
    std::size_t nodes_deleted() const { return nodes_done_; }
    std::size_t links_deleted() const { return links_done_; }

private:
    std::vector<std::string> nodes_, links_;
    // The sub-commands that applied, in the order they did. `revert` walks them backwards, which
    // is what puts every list entry back at the index it came from.
    std::vector<CommandPtr> done_;
    std::size_t nodes_done_ = 0, links_done_ = 0;
};

class ClearAttr final : public Command {
public:
    ClearAttr(SetAttr::Target target, std::string object, std::string attr);
    std::string describe() const override;
    EditError apply(model::Model& m) override;
    void revert(model::Model& m) override;

private:
    SetAttr::Target target_;
    std::string object_, attr_;
    model::NamedValue old_;
    std::size_t index_ = 0;
};

}  // namespace netlab::ui
