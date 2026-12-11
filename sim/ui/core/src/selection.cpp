#include "netlab/ui/selection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using detail::find_by_name;

bool exists(const model::Model& m, const ObjectRef& r) {
    switch (r.kind) {
        case ObjectKind::Node: return find_by_name(m.nodes, r.name) != nullptr;
        case ObjectKind::Link: return find_by_name(m.links, r.name) != nullptr;
        case ObjectKind::Subnet: return find_by_name(m.subnets, r.name) != nullptr;
    }
    return false;
}

// The two objects of `scope` that a link is drawn between, if it is drawn there at all.
std::optional<std::pair<ObjectRef, ObjectRef>> link_ends_in(const model::Model& m,
                                                            const std::string& scope,
                                                            const model::Link& l) {
    const auto a = representative_in(m, scope, l.a);
    const auto b = representative_in(m, scope, l.b);
    if (!a || !b) return std::nullopt;
    if (*a == *b) return std::nullopt;  // internal to a child subnet; drawn inside it instead
    return std::make_pair(*a, *b);
}

}  // namespace

const char* describe(ObjectKind k) {
    switch (k) {
        case ObjectKind::Node: return "node";
        case ObjectKind::Link: return "link";
        case ObjectKind::Subnet: return "subnet";
    }
    return "object";
}

// --- Selection ------------------------------------------------------------------------------

bool Selection::add(const ObjectRef& r) {
    auto it = std::lower_bound(refs_.begin(), refs_.end(), r);
    if (it != refs_.end() && *it == r) return false;
    refs_.insert(it, r);
    return true;
}

bool Selection::remove(const ObjectRef& r) {
    auto it = std::lower_bound(refs_.begin(), refs_.end(), r);
    if (it == refs_.end() || !(*it == r)) return false;
    refs_.erase(it);
    return true;
}

bool Selection::toggle(const ObjectRef& r) {
    if (remove(r)) return false;
    add(r);
    return true;
}

bool Selection::contains(const ObjectRef& r) const {
    auto it = std::lower_bound(refs_.begin(), refs_.end(), r);
    return it != refs_.end() && *it == r;
}

std::optional<ObjectRef> Selection::single() const {
    if (refs_.size() != 1) return std::nullopt;
    return refs_.front();
}

std::vector<std::string> Selection::names(ObjectKind kind) const {
    std::vector<std::string> out;
    for (const ObjectRef& r : refs_) {
        if (r.kind == kind) out.push_back(r.name);
    }
    return out;
}

std::size_t Selection::prune(const model::Model& m) {
    const std::size_t before = refs_.size();
    std::erase_if(refs_, [&](const ObjectRef& r) { return !exists(m, r); });
    return before - refs_.size();
}

// --- geometry -------------------------------------------------------------------------------

Rect Rect::normalized() const {
    Rect r;
    r.x0 = std::min(x0, x1);
    r.y0 = std::min(y0, y1);
    r.x1 = std::max(x0, x1);
    r.y1 = std::max(y0, y1);
    return r;
}

bool Rect::contains(Point p) const {
    const Rect r = normalized();
    return p.x >= r.x0 && p.x <= r.x1 && p.y >= r.y0 && p.y <= r.y1;
}

double distance_to_segment(Point p, Point a, Point b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    if (len2 == 0.0) {
        // A zero-length link: both ends are drawn at the same point, which happens while a node
        // is being dragged onto another. Fall back to the distance to that point.
        return std::hypot(p.x - a.x, p.y - a.y);
    }
    double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / len2;
    t = std::clamp(t, 0.0, 1.0);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

std::optional<ObjectRef> representative_in(const model::Model& m, const std::string& scope,
                                           const std::string& node) {
    const model::Node* n = find_by_name(m.nodes, node);
    if (n == nullptr) return std::nullopt;
    if (n->subnet == scope) return ObjectRef{ObjectKind::Node, n->name};
    // Walk up from the node's subnet looking for the one whose parent is `scope`. The guard is
    // the subnet count: a parent chain longer than that is a cycle, and a cycle is a model the
    // loader refuses, but an editor can hold one for the moment between two commands.
    std::string cur = n->subnet;
    for (std::size_t guard = 0; guard <= m.subnets.size(); ++guard) {
        if (cur.empty()) return std::nullopt;
        const model::Subnet* s = find_by_name(m.subnets, cur);
        if (s == nullptr) return std::nullopt;
        if (s->parent == scope) return ObjectRef{ObjectKind::Subnet, s->name};
        cur = s->parent;
    }
    return std::nullopt;
}

std::vector<ObjectRef> objects_of_scope(const model::Model& m, const std::string& scope) {
    std::vector<ObjectRef> out;
    for (const model::Node& n : m.nodes) {
        if (n.subnet == scope) out.push_back(ObjectRef{ObjectKind::Node, n.name});
    }
    for (const model::Subnet& s : m.subnets) {
        if (s.parent == scope) out.push_back(ObjectRef{ObjectKind::Subnet, s.name});
    }
    for (const model::Link& l : m.links) {
        if (link_ends_in(m, scope, l)) out.push_back(ObjectRef{ObjectKind::Link, l.name});
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<Point> position_of(const model::Model& m, const ObjectRef& r) {
    switch (r.kind) {
        case ObjectKind::Node:
            if (const model::Node* n = find_by_name(m.nodes, r.name); n != nullptr) {
                return Point{n->x, n->y};
            }
            return std::nullopt;
        case ObjectKind::Subnet:
            if (const model::Subnet* s = find_by_name(m.subnets, r.name); s != nullptr) {
                return Point{s->x, s->y};
            }
            return std::nullopt;
        case ObjectKind::Link:
            // A link has no position of its own: it is the segment between its two ends. The
            // midpoint is what a view wants when it has to put a label somewhere, so that is
            // what this reports - and it depends on the scope, so the top-level scope is used.
            if (const model::Link* l = find_by_name(m.links, r.name); l != nullptr) {
                const model::Node* a = find_by_name(m.nodes, l->a);
                const model::Node* b = find_by_name(m.nodes, l->b);
                if (a == nullptr || b == nullptr) return std::nullopt;
                return Point{(a->x + b->x) / 2.0, (a->y + b->y) / 2.0};
            }
            return std::nullopt;
    }
    return std::nullopt;
}

std::vector<ObjectRef> hit_test_all(const model::Model& m, const std::string& scope, Point p,
                                    const HitParams& params) {
    std::vector<ObjectRef> nodes, subnets, links;
    for (const model::Node& n : m.nodes) {
        if (n.subnet != scope) continue;
        if (std::hypot(p.x - n.x, p.y - n.y) <= params.node_radius) {
            nodes.push_back(ObjectRef{ObjectKind::Node, n.name});
        }
    }
    for (const model::Subnet& s : m.subnets) {
        if (s.parent != scope) continue;
        if (std::hypot(p.x - s.x, p.y - s.y) <= params.subnet_radius) {
            subnets.push_back(ObjectRef{ObjectKind::Subnet, s.name});
        }
    }
    for (const model::Link& l : m.links) {
        const auto ends = link_ends_in(m, scope, l);
        if (!ends) continue;
        const auto a = position_of(m, ends->first);
        const auto b = position_of(m, ends->second);
        if (!a || !b) continue;
        if (distance_to_segment(p, *a, *b) <= params.link_tolerance) {
            links.push_back(ObjectRef{ObjectKind::Link, l.name});
        }
    }
    // Within one kind the order is the ordering of `ObjectRef`, so the answer does not depend on
    // the order the model holds its lists in.
    std::sort(nodes.begin(), nodes.end());
    std::sort(subnets.begin(), subnets.end());
    std::sort(links.begin(), links.end());
    std::vector<ObjectRef> out;
    out.reserve(nodes.size() + subnets.size() + links.size());
    out.insert(out.end(), nodes.begin(), nodes.end());
    out.insert(out.end(), subnets.begin(), subnets.end());
    out.insert(out.end(), links.begin(), links.end());
    return out;
}

std::optional<ObjectRef> hit_test(const model::Model& m, const std::string& scope, Point p,
                                  const HitParams& params) {
    const std::vector<ObjectRef> all = hit_test_all(m, scope, p, params);
    if (all.empty()) return std::nullopt;
    return all.front();
}

std::vector<ObjectRef> objects_in(const model::Model& m, const std::string& scope, const Rect& r) {
    const Rect box = r.normalized();
    std::vector<ObjectRef> out;
    for (const model::Node& n : m.nodes) {
        if (n.subnet == scope && box.contains(Point{n.x, n.y})) {
            out.push_back(ObjectRef{ObjectKind::Node, n.name});
        }
    }
    for (const model::Subnet& s : m.subnets) {
        if (s.parent == scope && box.contains(Point{s.x, s.y})) {
            out.push_back(ObjectRef{ObjectKind::Subnet, s.name});
        }
    }
    for (const model::Link& l : m.links) {
        const auto ends = link_ends_in(m, scope, l);
        if (!ends) continue;
        const auto a = position_of(m, ends->first);
        const auto b = position_of(m, ends->second);
        if (!a || !b) continue;
        if (box.contains(*a) && box.contains(*b)) out.push_back(ObjectRef{ObjectKind::Link, l.name});
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace netlab::ui
