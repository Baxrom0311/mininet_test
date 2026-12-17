#include "netlab/ui/commands.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using model::Model;
using detail::check_name;
using detail::find_by_name;
using detail::is_at_or_below;

// The objects a delete is taking out of the model, as a scenario override names them.
using OverrideTarget = std::pair<model::TargetKind, std::string>;

// Every override that names one of `targets`, removed and recorded with the position it held in
// the scenario that held it. ONE pass over each scenario, so every recorded index is an index
// into the list as it was before the delete and `restore_overrides` can put them back by
// inserting in ascending order. Two passes would record the second target's indices against an
// already shortened list and the undo would reorder the scenario.
void take_overrides(Model& m, const std::vector<OverrideTarget>& targets,
                    std::vector<RemovedOverride>* out) {
    const auto wanted = [&](const model::Override& o) {
        for (const OverrideTarget& t : targets) {
            if (o.target_kind == t.first && o.target == t.second) return true;
        }
        return false;
    };
    for (std::size_t si = 0; si < m.scenarios.size(); ++si) {
        std::vector<model::Override>& ovs = m.scenarios[si].overrides;
        std::vector<std::size_t> hit;
        for (std::size_t i = 0; i < ovs.size(); ++i) {
            if (wanted(ovs[i])) hit.push_back(i);
        }
        for (std::size_t i : hit) out->push_back(RemovedOverride{si, i, ovs[i]});
        // Erase from the back so each recorded index still names the right element as we go.
        for (auto r = hit.rbegin(); r != hit.rend(); ++r) {
            ovs.erase(ovs.begin() + static_cast<std::ptrdiff_t>(*r));
        }
    }
}

// Ascending in (scenario, index), so every earlier entry of a scenario is back before a later
// index of the same scenario is used - the same rule the removed links follow.
void restore_overrides(Model& m, const std::vector<RemovedOverride>& taken) {
    for (const RemovedOverride& r : taken) {
        if (r.scenario >= m.scenarios.size()) continue;
        std::vector<model::Override>& ovs = m.scenarios[r.scenario].overrides;
        ovs.insert(ovs.begin() + static_cast<std::ptrdiff_t>(std::min(r.index, ovs.size())),
                   r.removed);
    }
}

std::vector<model::NamedValue>* attrs_of(Model& m, SetAttr::Target t, const std::string& object) {
    if (t == SetAttr::Target::Node) {
        model::Node* n = find_by_name(m.nodes, object);
        return n == nullptr ? nullptr : &n->attrs;
    }
    model::Link* l = find_by_name(m.links, object);
    return l == nullptr ? nullptr : &l->attrs;
}

}  // namespace

const char* describe(EditError e) {
    switch (e) {
        case EditError::Ok: return "ok";
        case EditError::NoSuchObject: return "there is no object of that name";
        case EditError::NameInUse: return "that name is already taken";
        case EditError::NameInvalid: return "that is not a usable name";
        case EditError::EndpointInvalid: return "those endpoints cannot be joined";
        case EditError::WouldCycle: return "that would put a subnet inside itself";
        case EditError::IndexOutOfRange: return "that position does not exist";
        case EditError::KindInvalid: return "that kind of object cannot do that";
        case EditError::InUse: return "something else still refers to it";
        case EditError::ValueInvalid: return "that value is not one this field can hold";
        case EditError::DefinitionInvalid: return "that definition is not one a model file can carry";
        case EditError::DuplicateDefault: return "that state already has a default transition";
        case EditError::NothingToDo: return "that is already how it is";
    }
    return "unknown";
}

// --- AddNode -----------------------------------------------------------------------------

AddNode::AddNode(std::string name, std::string node_model, double x, double y, std::string subnet) {
    node_.name = std::move(name);
    node_.node_model = std::move(node_model);
    node_.x = x;
    node_.y = y;
    node_.subnet = std::move(subnet);
}

std::string AddNode::describe() const { return "add " + node_.name; }

EditError AddNode::apply(Model& m) {
    if (EditError e = check_name(node_.name); e != EditError::Ok) return e;
    if (find_by_name(m.nodes, node_.name) != nullptr) return EditError::NameInUse;
    if (!node_.subnet.empty() && find_by_name(m.subnets, node_.subnet) == nullptr) {
        return EditError::NoSuchObject;
    }
    m.nodes.push_back(node_);
    return EditError::Ok;
}

void AddNode::revert(Model& m) {
    // The node was appended and nothing since has touched the list, so it is the last entry.
    m.nodes.pop_back();
}

// --- DeleteNode --------------------------------------------------------------------------

DeleteNode::DeleteNode(std::string name) : name_(std::move(name)) {}

std::string DeleteNode::describe() const { return "delete " + name_; }

EditError DeleteNode::apply(Model& m) {
    auto it = std::find_if(m.nodes.begin(), m.nodes.end(),
                           [&](const model::Node& n) { return n.name == name_; });
    if (it == m.nodes.end()) return EditError::NoSuchObject;

    node_ = *it;
    node_index_ = static_cast<std::size_t>(it - m.nodes.begin());

    links_.clear();
    for (std::size_t i = 0; i < m.links.size(); ++i) {
        if (m.links[i].a == name_ || m.links[i].b == name_) links_.emplace_back(i, m.links[i]);
    }
    // Erase from the back so each recorded index still names the right element as we go.
    for (auto r = links_.rbegin(); r != links_.rend(); ++r) {
        m.links.erase(m.links.begin() + static_cast<std::ptrdiff_t>(r->first));
    }
    m.nodes.erase(m.nodes.begin() + static_cast<std::ptrdiff_t>(node_index_));

    // The node AND the links that went with it: an override naming either of them now names
    // something the model does not hold, which the validator refuses outright. There is no
    // instance left for the override to apply to, so there is nothing a user could repair it
    // against either - the only honest thing is to take it and give it back on revert.
    std::vector<OverrideTarget> targets{{model::TargetKind::Node, name_}};
    for (const auto& [index, link] : links_) {
        targets.emplace_back(model::TargetKind::Link, link.name);
    }
    overrides_.clear();
    take_overrides(m, targets, &overrides_);
    return EditError::Ok;
}

void DeleteNode::revert(Model& m) {
    m.nodes.insert(m.nodes.begin() + static_cast<std::ptrdiff_t>(node_index_), node_);
    // Ascending, so every earlier link is already back before a later index is used.
    for (const auto& [index, link] : links_) {
        m.links.insert(m.links.begin() + static_cast<std::ptrdiff_t>(index), link);
    }
    restore_overrides(m, overrides_);
}

// --- MoveNode ----------------------------------------------------------------------------

MoveNode::MoveNode(std::string name, double x, double y) : name_(std::move(name)), x_(x), y_(y) {}

std::string MoveNode::describe() const { return "move " + name_; }

EditError MoveNode::apply(Model& m) {
    model::Node* n = find_by_name(m.nodes, name_);
    if (n == nullptr) return EditError::NoSuchObject;
    // A click is a press and a release at one place, which is a move to where the node already
    // is. Without this it would be an undo entry that undoes nothing and a document that claims
    // unsaved changes. Comparing the bits is right even for a non-finite coordinate: a move from
    // NaN to NaN is not equal and so is treated as a real edit, which is the honest answer for
    // an invalid document the user is in the middle of repairing.
    if (n->x == x_ && n->y == y_) return EditError::NothingToDo;
    old_x_ = n->x;
    old_y_ = n->y;
    n->x = x_;
    n->y = y_;
    return EditError::Ok;
}

void MoveNode::revert(Model& m) {
    if (model::Node* n = find_by_name(m.nodes, name_); n != nullptr) {
        n->x = old_x_;
        n->y = old_y_;
    }
}

bool MoveNode::absorb(const Command& next) {
    const MoveNode* m = dynamic_cast<const MoveNode*>(&next);
    return m != nullptr && merge(*m);
}

bool MoveNode::merge(const MoveNode& next) {
    if (next.name_ != name_) return false;
    // Keep the ORIGINAL old position: the whole drag has to undo to where it started, not to
    // wherever the pointer was one event ago.
    x_ = next.x_;
    y_ = next.y_;
    return true;
}

// --- RenameNode --------------------------------------------------------------------------

RenameNode::RenameNode(std::string from, std::string to)
    : from_(std::move(from)), to_(std::move(to)) {}

std::string RenameNode::describe() const { return "rename " + from_ + " to " + to_; }

EditError RenameNode::apply(Model& m) {
    if (EditError e = check_name(to_); e != EditError::Ok) return e;
    if (find_by_name(m.nodes, from_) == nullptr) return EditError::NoSuchObject;
    if (to_ != from_ && find_by_name(m.nodes, to_) != nullptr) return EditError::NameInUse;

    link_refs_.clear();
    override_refs_.clear();
    stat_refs_.clear();
    find_by_name(m.nodes, from_)->name = to_;
    for (std::size_t i = 0; i < m.links.size(); ++i) {
        if (m.links[i].a == from_) { m.links[i].a = to_; link_refs_.push_back(LinkRef{i, false}); }
        if (m.links[i].b == from_) { m.links[i].b = to_; link_refs_.push_back(LinkRef{i, true}); }
    }
    for (std::size_t si = 0; si < m.scenarios.size(); ++si) {
        model::Scenario& s = m.scenarios[si];
        for (std::size_t i = 0; i < s.overrides.size(); ++i) {
            if (s.overrides[i].target_kind == model::TargetKind::Node &&
                s.overrides[i].target == from_) {
                s.overrides[i].target = to_;
                override_refs_.push_back(ScenarioRef{si, i});
            }
        }
        for (std::size_t i = 0; i < s.statistics.size(); ++i) {
            if (s.statistics[i].scope == from_) {
                s.statistics[i].scope = to_;
                stat_refs_.push_back(ScenarioRef{si, i});
            }
        }
    }
    links_ = link_refs_.size();
    overrides_ = override_refs_.size();
    stats_ = stat_refs_.size();
    return EditError::Ok;
}

void RenameNode::revert(Model& m) {
    if (model::Node* n = find_by_name(m.nodes, to_); n != nullptr) n->name = from_;
    for (const LinkRef& r : link_refs_) {
        if (r.index >= m.links.size()) continue;
        if (r.second) {
            m.links[r.index].b = from_;
        } else {
            m.links[r.index].a = from_;
        }
    }
    for (const ScenarioRef& r : override_refs_) {
        if (r.scenario >= m.scenarios.size()) continue;
        std::vector<model::Override>& ovs = m.scenarios[r.scenario].overrides;
        if (r.index < ovs.size()) ovs[r.index].target = from_;
    }
    for (const ScenarioRef& r : stat_refs_) {
        if (r.scenario >= m.scenarios.size()) continue;
        std::vector<model::StatSelection>& sts = m.scenarios[r.scenario].statistics;
        if (r.index < sts.size()) sts[r.index].scope = from_;
    }
}

// --- AddLink / DeleteLink ------------------------------------------------------------------

AddLink::AddLink(std::string name, std::string link_model, std::string a, std::string b) {
    link_.name = std::move(name);
    link_.link_model = std::move(link_model);
    link_.a = std::move(a);
    link_.b = std::move(b);
}

std::string AddLink::describe() const { return "connect " + link_.a + " to " + link_.b; }

EditError AddLink::apply(Model& m) {
    if (EditError e = check_name(link_.name); e != EditError::Ok) return e;
    if (find_by_name(m.links, link_.name) != nullptr) return EditError::NameInUse;
    if (link_.a == link_.b) return EditError::EndpointInvalid;
    if (find_by_name(m.nodes, link_.a) == nullptr) return EditError::NoSuchObject;
    if (find_by_name(m.nodes, link_.b) == nullptr) return EditError::NoSuchObject;
    m.links.push_back(link_);
    return EditError::Ok;
}

void AddLink::revert(Model& m) { m.links.pop_back(); }

DeleteLink::DeleteLink(std::string name) : name_(std::move(name)) {}

std::string DeleteLink::describe() const { return "delete link " + name_; }

EditError DeleteLink::apply(Model& m) {
    auto it = std::find_if(m.links.begin(), m.links.end(),
                           [&](const model::Link& l) { return l.name == name_; });
    if (it == m.links.end()) return EditError::NoSuchObject;
    link_ = *it;
    index_ = static_cast<std::size_t>(it - m.links.begin());
    m.links.erase(it);
    overrides_.clear();
    take_overrides(m, {{model::TargetKind::Link, name_}}, &overrides_);
    return EditError::Ok;
}

void DeleteLink::revert(Model& m) {
    m.links.insert(m.links.begin() + static_cast<std::ptrdiff_t>(index_), link_);
    restore_overrides(m, overrides_);
}

// --- AddSubnet / Reparent ------------------------------------------------------------------

AddSubnet::AddSubnet(std::string name, double x, double y, std::string parent) {
    subnet_.name = std::move(name);
    subnet_.x = x;
    subnet_.y = y;
    subnet_.parent = std::move(parent);
}

std::string AddSubnet::describe() const { return "add subnet " + subnet_.name; }

EditError AddSubnet::apply(Model& m) {
    if (EditError e = check_name(subnet_.name); e != EditError::Ok) return e;
    if (find_by_name(m.subnets, subnet_.name) != nullptr) return EditError::NameInUse;
    if (!subnet_.parent.empty() && find_by_name(m.subnets, subnet_.parent) == nullptr) {
        return EditError::NoSuchObject;
    }
    m.subnets.push_back(subnet_);
    return EditError::Ok;
}

void AddSubnet::revert(Model& m) { m.subnets.pop_back(); }

Reparent::Reparent(Kind kind, std::string name, std::string new_parent)
    : kind_(kind), name_(std::move(name)), new_parent_(std::move(new_parent)) {}

std::string Reparent::describe() const {
    return "move " + name_ + (new_parent_.empty() ? " to the top level" : " into " + new_parent_);
}

EditError Reparent::apply(Model& m) {
    if (!new_parent_.empty() && find_by_name(m.subnets, new_parent_) == nullptr) {
        return EditError::NoSuchObject;
    }
    if (kind_ == Kind::Node) {
        model::Node* n = find_by_name(m.nodes, name_);
        if (n == nullptr) return EditError::NoSuchObject;
        old_parent_ = n->subnet;
        n->subnet = new_parent_;
        return EditError::Ok;
    }
    model::Subnet* s = find_by_name(m.subnets, name_);
    if (s == nullptr) return EditError::NoSuchObject;
    if (is_at_or_below(m, new_parent_, name_)) return EditError::WouldCycle;
    old_parent_ = s->parent;
    s->parent = new_parent_;
    return EditError::Ok;
}

void Reparent::revert(Model& m) {
    if (kind_ == Kind::Node) {
        if (model::Node* n = find_by_name(m.nodes, name_); n != nullptr) n->subnet = old_parent_;
        return;
    }
    if (model::Subnet* s = find_by_name(m.subnets, name_); s != nullptr) s->parent = old_parent_;
}

// --- MoveSubnet -----------------------------------------------------------------------------

MoveSubnet::MoveSubnet(std::string name, double x, double y)
    : name_(std::move(name)), x_(x), y_(y) {}

std::string MoveSubnet::describe() const { return "move subnet " + name_; }

EditError MoveSubnet::apply(Model& m) {
    model::Subnet* s = find_by_name(m.subnets, name_);
    if (s == nullptr) return EditError::NoSuchObject;
    if (s->x == x_ && s->y == y_) return EditError::NothingToDo;  // see MoveNode::apply
    old_x_ = s->x;
    old_y_ = s->y;
    s->x = x_;
    s->y = y_;
    return EditError::Ok;
}

void MoveSubnet::revert(Model& m) {
    if (model::Subnet* s = find_by_name(m.subnets, name_); s != nullptr) {
        s->x = old_x_;
        s->y = old_y_;
    }
}

bool MoveSubnet::absorb(const Command& next) {
    const MoveSubnet* s = dynamic_cast<const MoveSubnet*>(&next);
    return s != nullptr && merge(*s);
}

bool MoveSubnet::merge(const MoveSubnet& next) {
    if (next.name_ != name_) return false;
    // The ORIGINAL old position stays: one undo goes back to where the drag started, not to
    // wherever the pointer was one event ago.
    x_ = next.x_;
    y_ = next.y_;
    return true;
}

// --- SetAttr / ClearAttr --------------------------------------------------------------------

SetAttr::SetAttr(Target target, std::string object, std::string attr, model::Value value)
    : target_(target), object_(std::move(object)), attr_(std::move(attr)), value_(std::move(value)) {}

std::string SetAttr::describe() const { return "set " + attr_ + " on " + object_; }

EditError SetAttr::apply(Model& m) {
    if (EditError e = check_name(attr_); e != EditError::Ok) return e;
    std::vector<model::NamedValue>* attrs = attrs_of(m, target_, object_);
    if (attrs == nullptr) return EditError::NoSuchObject;

    auto it = std::find_if(attrs->begin(), attrs->end(),
                           [&](const model::NamedValue& nv) { return nv.name == attr_; });
    if (it == attrs->end()) {
        existed_ = false;
        index_ = attrs->size();
        attrs->push_back(model::NamedValue{attr_, value_});
        return EditError::Ok;
    }
    existed_ = true;
    index_ = static_cast<std::size_t>(it - attrs->begin());
    old_value_ = it->value;
    it->value = value_;
    return EditError::Ok;
}

void SetAttr::revert(Model& m) {
    std::vector<model::NamedValue>* attrs = attrs_of(m, target_, object_);
    if (attrs == nullptr || index_ >= attrs->size()) return;
    if (existed_) {
        (*attrs)[index_].value = old_value_;
    } else {
        attrs->erase(attrs->begin() + static_cast<std::ptrdiff_t>(index_));
    }
}

ClearAttr::ClearAttr(SetAttr::Target target, std::string object, std::string attr)
    : target_(target), object_(std::move(object)), attr_(std::move(attr)) {}

std::string ClearAttr::describe() const { return "clear " + attr_ + " on " + object_; }

EditError ClearAttr::apply(Model& m) {
    std::vector<model::NamedValue>* attrs = attrs_of(m, target_, object_);
    if (attrs == nullptr) return EditError::NoSuchObject;
    auto it = std::find_if(attrs->begin(), attrs->end(),
                           [&](const model::NamedValue& nv) { return nv.name == attr_; });
    if (it == attrs->end()) return EditError::NoSuchObject;
    old_ = *it;
    index_ = static_cast<std::size_t>(it - attrs->begin());
    attrs->erase(it);
    return EditError::Ok;
}

void ClearAttr::revert(Model& m) {
    std::vector<model::NamedValue>* attrs = attrs_of(m, target_, object_);
    if (attrs == nullptr) return;
    attrs->insert(attrs->begin() + static_cast<std::ptrdiff_t>(std::min(index_, attrs->size())), old_);
}

// --- DeleteObjects -------------------------------------------------------------------------

DeleteObjects::DeleteObjects(std::vector<std::string> nodes, std::vector<std::string> links)
    : nodes_(std::move(nodes)), links_(std::move(links)) {}

std::string DeleteObjects::describe() const {
    const std::size_t named = nodes_.size() + links_.size();
    if (named == 1) {
        return nodes_.empty() ? "delete link " + links_.front() : "delete " + nodes_.front();
    }
    return "delete " + std::to_string(named) + " objects";
}

EditError DeleteObjects::apply(Model& m) {
    done_.clear();
    nodes_done_ = 0;
    links_done_ = 0;
    // Links first: `DeleteNode` takes the links that end on its node with it, so a node deleted
    // first would make an explicitly named link's own delete report an object that is not there.
    for (const std::string& name : links_) {
        auto one = std::make_unique<DeleteLink>(name);
        const EditError e = one->apply(m);
        if (e == EditError::NoSuchObject) continue;  // a name the model no longer holds
        if (e != EditError::Ok) {
            revert(m);  // half of a command is worse than none of it
            done_.clear();
            return e;
        }
        done_.push_back(std::move(one));
        ++links_done_;
    }
    for (const std::string& name : nodes_) {
        auto one = std::make_unique<DeleteNode>(name);
        const EditError e = one->apply(m);
        if (e == EditError::NoSuchObject) continue;
        if (e != EditError::Ok) {
            revert(m);
            done_.clear();
            return e;
        }
        done_.push_back(std::move(one));
        ++nodes_done_;
    }
    // Nothing named was there, so there is nothing to undo and nothing happened. The contract is
    // the same as every other refusal: the model is as it was found and no history entry is made.
    if (done_.empty()) return EditError::NoSuchObject;
    return EditError::Ok;
}

void DeleteObjects::revert(Model& m) {
    // Backwards, so that each sub-command puts its own entries back into a list that is exactly
    // the shape it was when that one removed them - which is what keeps `.nlm`'s canonical order.
    for (auto it = done_.rbegin(); it != done_.rend(); ++it) (*it)->revert(m);
}

std::size_t DeleteObjects::footprint() const {
    std::size_t total = 256;
    for (const CommandPtr& c : done_) total += c->footprint();
    for (const std::string& n : nodes_) total += n.size() + 32;
    for (const std::string& l : links_) total += l.size() + 32;
    return total;
}

}  // namespace netlab::ui
