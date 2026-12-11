// The first command set: the objects a project editor places on a canvas, and the attributes
// they carry. Node models, process machines and packet formats have their own editors and their
// own commands; they are not in this header.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "netlab/ui/command.hpp"

namespace netlab::ui {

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

private:
    std::string name_;
    model::Node node_;
    std::size_t node_index_ = 0;
    // Each removed link with the index it came from, ascending, so revert can put them back by
    // inserting from the front.
    std::vector<std::pair<std::size_t, model::Link>> links_;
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
    std::string from_, to_;
    std::size_t links_ = 0, overrides_ = 0, stats_ = 0;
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

private:
    std::string name_;
    model::Link link_;
    std::size_t index_ = 0;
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
