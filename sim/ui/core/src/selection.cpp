#include "netlab/ui/selection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "edit_detail.hpp"

namespace netlab::ui {
namespace {

using detail::ByName;
using detail::find_by_name;

// Everything a query about one scope needs, worked out in one pass over the model.
//
// The expensive part of every question on this page is the same: a link is drawn between the
// objects its two NODES are represented by, so answering anything about links means resolving
// node -> subnet -> ... -> the child of this scope, for every link. Done with a linear search
// that is nodes x links, and it was: 35 ms for a single hit test on 2000 nodes and 4000 links.
// Here each node and subnet is indexed once, and each subnet's representative in the scope is
// computed once for all the links that end in it.
class ScopeIndex {
public:
    ScopeIndex(const model::Model& m, std::string_view scope)
        : m_(m), scope_(scope), nodes_(m.nodes), subnets_(m.subnets) {
        resolve_subnets();
    }

    // Which object of the scope a node is DRAWN as; the rule `representative_in` states.
    std::optional<ObjectRef> representative(const std::string& node) const {
        const model::Node* n = nodes_.get(node);
        if (n == nullptr) return std::nullopt;
        if (n->subnet == scope_) return ObjectRef{ObjectKind::Node, n->name};
        const std::size_t i = subnets_.index_of(n->subnet);
        if (i == m_.subnets.size()) return std::nullopt;
        return rep_of_subnet_[i];
    }

    // The two objects of the scope a link is drawn between, if it is drawn there at all.
    std::optional<std::pair<ObjectRef, ObjectRef>> link_ends(const model::Link& l) const {
        const auto a = representative(l.a);
        const auto b = representative(l.b);
        if (!a || !b) return std::nullopt;
        if (*a == *b) return std::nullopt;  // internal to a child subnet; drawn inside it instead
        return std::make_pair(*a, *b);
    }

    // Where an object of this scope is drawn. Only ever asked about a node or a subnet, which is
    // what `link_ends` reports.
    std::optional<Point> position(const ObjectRef& r) const {
        if (r.kind == ObjectKind::Node) {
            const model::Node* n = nodes_.get(r.name);
            return n == nullptr ? std::nullopt : std::optional<Point>{Point{n->x, n->y}};
        }
        if (r.kind == ObjectKind::Subnet) {
            const model::Subnet* s = subnets_.get(r.name);
            return s == nullptr ? std::nullopt : std::optional<Point>{Point{s->x, s->y}};
        }
        // A link is the segment between the two objects `link_ends` reports, so it is never the
        // thing asked about here; answering with a midpoint would be answering a question this
        // index is not being asked.
        return std::nullopt;
    }

    // Where a link is drawn, as the pair of points its ends resolve to in this scope. Nothing
    // when the link is not drawn in this scope at all.
    std::optional<std::pair<Point, Point>> link_segment(const model::Link& l) const {
        const auto ends = link_ends(l);
        if (!ends) return std::nullopt;
        const auto a = position(ends->first);
        const auto b = position(ends->second);
        if (!a || !b) return std::nullopt;
        return std::make_pair(*a, *b);
    }

private:
    // For every subnet, which object of the scope it is drawn inside - itself when its parent IS
    // the scope, otherwise whatever its parent resolves to, and nothing when the chain leaves
    // the scope, names a subnet that is not there, or closes into a cycle. A cycle is a model the
    // loader refuses, but an editor holds one for the moment between two commands and the canvas
    // repaints in between, so it must end in an answer rather than in a walk.
    void resolve_subnets() {
        enum class Mark : std::uint8_t { Unknown = 0, Walking, Done };
        const std::size_t count = m_.subnets.size();
        rep_of_subnet_.assign(count, std::nullopt);
        std::vector<Mark> mark(count, Mark::Unknown);
        std::vector<std::size_t> path;
        for (std::size_t start = 0; start < count; ++start) {
            if (mark[start] != Mark::Unknown) continue;
            path.clear();
            std::size_t cur = start;
            std::optional<ObjectRef> tail;
            for (;;) {
                if (mark[cur] == Mark::Done) {
                    tail = rep_of_subnet_[cur];
                    break;
                }
                if (mark[cur] == Mark::Walking) {
                    tail = std::nullopt;  // a cycle: nothing on it is drawn anywhere
                    break;
                }
                const model::Subnet& s = m_.subnets[cur];
                if (s.parent == scope_) {
                    rep_of_subnet_[cur] = ObjectRef{ObjectKind::Subnet, s.name};
                    mark[cur] = Mark::Done;
                    tail = rep_of_subnet_[cur];
                    break;
                }
                const std::size_t parent = s.parent.empty() ? count : subnets_.index_of(s.parent);
                if (parent >= count) {
                    mark[cur] = Mark::Done;  // the chain leaves the scope without entering it
                    break;
                }
                mark[cur] = Mark::Walking;
                path.push_back(cur);
                cur = parent;
            }
            // Every subnet on the chain is drawn inside whatever the chain ended at.
            for (const std::size_t i : path) {
                rep_of_subnet_[i] = tail;
                mark[i] = Mark::Done;
            }
        }
    }

    const model::Model& m_;
    std::string_view scope_;
    ByName<model::Node> nodes_;
    ByName<model::Subnet> subnets_;
    std::vector<std::optional<ObjectRef>> rep_of_subnet_;
};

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
    if (refs_.empty()) return 0;
    // The document prunes after EVERY command, so this is on the path of a drag: a selection of
    // the whole sheet checked against the model with a linear search each time was measured at
    // 29 ms per mouse-move event on 2000 nodes and 4000 links. One index per kind that is
    // actually selected, built once, and nothing of a kind nobody selected.
    bool want[3] = {false, false, false};
    for (const ObjectRef& r : refs_) want[static_cast<std::size_t>(r.kind)] = true;
    std::optional<ByName<model::Node>> nodes;
    std::optional<ByName<model::Link>> links;
    std::optional<ByName<model::Subnet>> subnets;
    if (want[static_cast<std::size_t>(ObjectKind::Node)]) nodes.emplace(m.nodes);
    if (want[static_cast<std::size_t>(ObjectKind::Link)]) links.emplace(m.links);
    if (want[static_cast<std::size_t>(ObjectKind::Subnet)]) subnets.emplace(m.subnets);

    const std::size_t before = refs_.size();
    std::erase_if(refs_, [&](const ObjectRef& r) {
        switch (r.kind) {
            case ObjectKind::Node: return nodes->get(r.name) == nullptr;
            case ObjectKind::Link: return links->get(r.name) == nullptr;
            case ObjectKind::Subnet: return subnets->get(r.name) == nullptr;
        }
        return true;
    });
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
    const ScopeIndex index(m, scope);
    std::vector<ObjectRef> out;
    for (const model::Node& n : m.nodes) {
        if (n.subnet == scope) out.push_back(ObjectRef{ObjectKind::Node, n.name});
    }
    for (const model::Subnet& s : m.subnets) {
        if (s.parent == scope) out.push_back(ObjectRef{ObjectKind::Subnet, s.name});
    }
    for (const model::Link& l : m.links) {
        if (index.link_ends(l)) out.push_back(ObjectRef{ObjectKind::Link, l.name});
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<Point> position_of(const model::Model& m, const std::string& scope,
                                 const ObjectRef& r) {
    switch (r.kind) {
        case ObjectKind::Node:
            if (const model::Node* n = find_by_name(m.nodes, r.name);
                n != nullptr && n->subnet == scope) {
                return Point{n->x, n->y};
            }
            return std::nullopt;
        case ObjectKind::Subnet:
            if (const model::Subnet* s = find_by_name(m.subnets, r.name);
                s != nullptr && s->parent == scope) {
                return Point{s->x, s->y};
            }
            return std::nullopt;
        case ObjectKind::Link: {
            // A link has no position of its own: it is the segment between the two objects it is
            // DRAWN between in this scope, which is its two nodes only when both of them are in
            // the scope. The midpoint of that segment is what a view wants when it has to put a
            // label somewhere, and it is the same geometry the hit test measures against.
            const model::Link* l = find_by_name(m.links, r.name);
            if (l == nullptr) return std::nullopt;
            const ScopeIndex index(m, scope);
            const auto seg = index.link_segment(*l);
            if (!seg) return std::nullopt;
            return Point{(seg->first.x + seg->second.x) / 2.0,
                         (seg->first.y + seg->second.y) / 2.0};
        }
    }
    return std::nullopt;
}

std::vector<ScopeItem> layout_of_scope(const model::Model& m, const std::string& scope) {
    const ScopeIndex index(m, scope);
    std::vector<ScopeItem> out;
    out.reserve(m.nodes.size() + m.subnets.size() + m.links.size());
    for (const model::Node& n : m.nodes) {
        if (n.subnet != scope) continue;
        const Point p{n.x, n.y};
        out.push_back(ScopeItem{ObjectRef{ObjectKind::Node, n.name}, p, p, p});
    }
    for (const model::Subnet& s : m.subnets) {
        if (s.parent != scope) continue;
        const Point p{s.x, s.y};
        out.push_back(ScopeItem{ObjectRef{ObjectKind::Subnet, s.name}, p, p, p});
    }
    for (const model::Link& l : m.links) {
        const auto seg = index.link_segment(l);
        if (!seg) continue;
        const Point mid{(seg->first.x + seg->second.x) / 2.0,
                        (seg->first.y + seg->second.y) / 2.0};
        out.push_back(ScopeItem{ObjectRef{ObjectKind::Link, l.name}, mid, seg->first, seg->second});
    }
    // The same order `objects_of_scope` reports, for the same reason: the answer must not depend
    // on the order the model happens to hold its lists in.
    std::sort(out.begin(), out.end(),
              [](const ScopeItem& x, const ScopeItem& y) { return x.ref < y.ref; });
    return out;
}

ScopeChain scope_chain_of(const model::Model& m, const std::string& scope) {
    ScopeChain out;
    if (!scope.empty()) {
        const ByName<model::Subnet> subnets(m.subnets);
        // Visited by INDEX, so "have I been through this subnet already" is one bit rather than a
        // search of the chain built so far. A document whose parents form a cycle is one the
        // loader refuses and one an editor holds between two commands.
        std::vector<bool> seen(m.subnets.size(), false);
        std::string cur = scope;
        for (std::size_t guard = 0; guard <= m.subnets.size(); ++guard) {
            if (cur.empty()) break;  // it reached the top level, which is a whole chain
            const std::size_t i = subnets.index_of(cur);
            if (i >= m.subnets.size()) {
                out.broken = true;  // a parent that is not a subnet of this document
                break;
            }
            if (seen[i]) {
                out.broken = true;  // the chain closes into a cycle
                break;
            }
            seen[i] = true;
            out.steps.push_back(cur);
            cur = m.subnets[i].parent;
        }
        std::reverse(out.steps.begin(), out.steps.end());
    }
    // The top level is the front of every chain.
    out.steps.insert(out.steps.begin(), std::string{});
    return out;
}

std::vector<ObjectRef> hit_test_all(const model::Model& m, const std::string& scope, Point p,
                                    const HitParams& params) {
    const ScopeIndex index(m, scope);
    std::vector<ObjectRef> nodes, subnets, links;
    for (const model::Node& n : m.nodes) {
        if (n.subnet != scope) continue;
        if (std::hypot(p.x - n.x, p.y - n.y) <= params.node_radius) {
            nodes.push_back(ObjectRef{ObjectKind::Node, n.name});
        }
    }
    for (const model::Subnet& s : m.subnets) {
        if (s.parent != scope) continue;
        // A SQUARE, because that is what a subnet is drawn as: each axis on its own, not the
        // straight-line distance. Measured as a radius, the corners of the icon the user can
        // see would not be part of it - `subnet_radius` away along both axes is 1.41 times that
        // in a straight line - and a click on the visible corner of a subnet would select
        // nothing. See `HitParams`.
        //
        // Two comparisons rather than a `std::max`, so that a coordinate that is a NaN is a
        // miss: `std::max(a, NaN)` answers `a`, and a subnet half of whose position is a NaN
        // would then be clickable along the other axis.
        if (std::abs(p.x - s.x) <= params.subnet_radius &&
            std::abs(p.y - s.y) <= params.subnet_radius) {
            subnets.push_back(ObjectRef{ObjectKind::Subnet, s.name});
        }
    }
    for (const model::Link& l : m.links) {
        const auto seg = index.link_segment(l);
        if (!seg) continue;
        if (distance_to_segment(p, seg->first, seg->second) <= params.link_tolerance) {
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
    const ScopeIndex index(m, scope);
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
        const auto seg = index.link_segment(l);
        if (!seg) continue;
        if (box.contains(seg->first) && box.contains(seg->second)) {
            out.push_back(ObjectRef{ObjectKind::Link, l.name});
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace netlab::ui
