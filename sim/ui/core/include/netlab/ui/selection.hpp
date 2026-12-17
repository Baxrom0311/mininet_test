// What is selected, and what is under the pointer.
//
// This is geometry over the MODEL, not over a scene graph, and that is the whole reason it lives
// here rather than in the canvas: a headless test can ask "what is at (120, 40) in the subnet
// `campus`?" and get an answer, so the rule that decides whether a click lands on a node or on
// the link that ends at it is tested in the same suite as the rest of the tree. `Subnet`, `Node`
// and `Link` already carry `x` and `y`, so a position is a model fact and there is nothing for a
// view to own.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"

namespace netlab::ui {

enum class ObjectKind : std::uint8_t { Node = 0, Link, Subnet };

const char* describe(ObjectKind k);

// A reference to one object of the document, by kind and name. Names are unique per kind in a
// `.nlm` - the validator insists on it - so this is a stable identity, and unlike a pointer or
// an index it survives an edit to another part of the list.
struct ObjectRef {
    ObjectKind kind = ObjectKind::Node;
    std::string name;

    bool operator==(const ObjectRef&) const = default;
    // Ordering is (kind, name), which is what makes every list this header produces independent
    // of the order the model happens to hold its objects in.
    auto operator<=>(const ObjectRef&) const = default;
};

// A set of object references, kept sorted so that two selections built by different routes
// compare equal and a view's rendering order never depends on click order.
class Selection {
public:
    bool add(const ObjectRef& r);     // false when it was already there
    bool remove(const ObjectRef& r);  // false when it was not there
    bool toggle(const ObjectRef& r);  // true when the object is selected afterwards
    void clear() { refs_.clear(); }
    bool contains(const ObjectRef& r) const;

    bool empty() const { return refs_.empty(); }
    std::size_t size() const { return refs_.size(); }
    const std::vector<ObjectRef>& refs() const { return refs_; }
    // The single selected object, or nothing when zero or several are selected - which is the
    // question a property sheet asks.
    std::optional<ObjectRef> single() const;
    std::vector<std::string> names(ObjectKind kind) const;

    // Drops every reference to an object the model no longer holds. The document calls this
    // after every edit, so a selection never names something that is not there: the alternative
    // is a property sheet that shows a deleted node and a delete command that reports
    // `NoSuchObject` for something the user can see highlighted.
    std::size_t prune(const model::Model& m);

    bool operator==(const Selection&) const = default;

private:
    std::vector<ObjectRef> refs_;
};

// --- geometry ------------------------------------------------------------------------------

struct Point {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const Point&) const = default;
};

// The furthest from the origin a STORED position is drawn, and the furthest a command will put
// one, in layout units.
//
// It exists because a coordinate that came out of a document is input, and `sim/docs/ui-canvas.md`
// 3.9 is the record of what an unguarded one cost: the project canvas spans its scroll bars
// across the bounding box of what it draws, so one object at 1e300 put the origin at -1e300 and
// nothing else on the sheet could be clicked, dragged or deleted any more - on a document the
// validator calls VALID, because a coordinate is only asked to be finite. The value is the
// canvas's own `kPixelLimit`: the longest scroll bar a view can have, so a diagram wider than
// this could not be scrolled across at 1:1 even if it were kept.
//
// Two halves, and they are deliberately different:
//   * a layout CLAMPS a stored position into this range before it draws it, so a module or a
//     state out at 1e300 is drawn at the edge of what a pointer can reach and can be dragged
//     back. Clamping is not correction: the model still holds what it held, and nothing is
//     written back behind the user;
//   * a MOVE command clamps the position it writes, so nothing this product stores is ever
//     outside it in the first place. A non-finite one is refused outright (`ValueInvalid`),
//     which is what the validator says of such a coordinate too.
inline constexpr double kLayoutCoordLimit = 1.0e7;

// Which positions a diagram is built from. Both editors' layouts take one, because both of them
// are now the STARTING arrangement for a model rather than the only answer about where things are
// (`sim/docs/model-authoring.md` 4a).
enum class LayoutMode : std::uint8_t {
    // What a view uses: an object the model has placed is drawn where the model says, and one it
    // has not is laid out by the engine.
    Stored = 0,
    // Ignore every stored position and lay the whole thing out from scratch. This is the
    // arrangement a model is GIVEN - at creation, on reading a document that carries none, and
    // when the user asks for it back - and it is what keeps the layout engines live rather than
    // fallbacks nothing reaches.
    Computed,
};

// An axis-aligned rectangle. `normalized()` is what a rubber band needs: a drag that ends above
// and to the left of where it started is the same rectangle as one that ends below and to the
// right.
struct Rect {
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    Rect normalized() const;
    bool contains(Point p) const;
    bool operator==(const Rect&) const = default;
};

// How big a target is, in MODEL units.
//
// The numbers are the model-space size of a comfortable pointer target at 1:1 zoom, and the
// reason they differ is what they are targets FOR:
//
//  * `node_radius` 12: a node is drawn as a CIRCLE about 24 units across, so half of that is the
//    icon itself, and the test is the distance to its centre. A click inside the icon is a click
//    on the node, which needs no tolerance added to it.
//  * `link_tolerance` 4: a link is a line one or two units wide, which is far too thin to hit,
//    so it needs real slack. It is deliberately SMALLER than `node_radius`: every link ends at a
//    node, so a tolerance as wide as the icon would let a link steal the clicks meant for the
//    node it is attached to - and the node is what a user clicks a hundred times more often.
//  * `subnet_radius` 16: a subnet is drawn larger than a node because it stands for a whole
//    network inside it, and it is drawn as a SQUARE - a container, not a thing - so this is the
//    half-extent of that square and the test is each axis on its own, not the straight-line
//    distance. The shape matters, not just the size: measured as a radius, the four
//    corners of the icon a user can see would not be part of it, and a click 14 units out along
//    both axes - well inside the drawn box, inside its inner outline even - would select nothing
//    at all. The rule is that the hit test measures the shape that is DRAWN; a view that draws a
//    subnet some other way has to say so here rather than quietly disagree with this.
//
// A view that is zoomed in or out passes these divided by its scale, so the target stays the
// same size in pixels; nothing in this header assumes a zoom of 1.
struct HitParams {
    double node_radius = 12.0;
    double link_tolerance = 4.0;
    double subnet_radius = 16.0;
    bool operator==(const HitParams&) const = default;
};

// Which object of `scope` a given node is DRAWN as. A canvas shows one subnet at a time:
//   * a node whose subnet is `scope` is drawn as itself;
//   * a node deeper down is drawn as the subnet of `scope` that contains it - a user sees the
//     subnet icon, so that is what a link to the node attaches to;
//   * a node outside `scope` entirely is not drawn, and this returns nothing.
std::optional<ObjectRef> representative_in(const model::Model& m, const std::string& scope,
                                           const std::string& node);

// The objects drawn in `scope`: the nodes whose subnet is `scope`, the subnets whose parent is
// `scope`, and the links whose two endpoints are drawn as DIFFERENT objects of `scope`. A link
// between two nodes of the same child subnet is internal to that subnet and is not drawn here -
// it is drawn when the user descends into it.
std::vector<ObjectRef> objects_of_scope(const model::Model& m, const std::string& scope);

// Where an object is DRAWN in `scope`, and nothing at all when it is not drawn there.
//
// The scope is a parameter and not optional, and that is the fix for a trap this layer used to
// hold: this function took no scope, so for a link it reported the midpoint between its two
// NODES while the hit test measured against the objects the link is drawn BETWEEN, which in a
// scope where one end is inside a child subnet is that subnet's icon. Anything a view placed
// with it - a label, a badge, an arrow head - was then somewhere the user could not click.
// There is now one answer and the caller cannot forget to say where it is looking:
//
//   * a node whose subnet is `scope`, or a subnet whose parent is `scope`: its own x, y;
//   * a node or subnet that is not drawn in `scope` at all: nothing. A node deeper down is
//     drawn as an ancestor subnet's icon, which is `representative_in`'s answer, not this one;
//   * a link drawn in `scope`: the midpoint of the two objects it is drawn between.
//
// A position the model holds is reported exactly as the model holds it, non-finite included: a
// document is allowed to be invalid while it is being built, and it is the view's business to
// cope with a coordinate it cannot put on a screen.
std::optional<Point> position_of(const model::Model& m, const std::string& scope,
                                 const ObjectRef& r);

// Everything a view needs to draw one object of a scope.
//
// `at` is `position_of`'s answer. `a` and `b` are the two points a link is drawn between - the
// positions of the objects its ends are REPRESENTED by in this scope, which is not always its
// two nodes - and for a node or a subnet they are both `at`, so a view can hold one kind of
// item and not two.
struct ScopeItem {
    ObjectRef ref;
    Point at;
    Point a;
    Point b;
    bool operator==(const ScopeItem&) const = default;
};

// The whole scope's drawing geometry, in ONE pass over the model.
//
// It answers exactly what `objects_of_scope` answers - the same objects, in the same order - and
// it exists because the per-object alternative is not affordable: a repaint that asked
// `position_of` for each of 6000 objects would search the model's lists once per object, which
// is the nodes x links shape section 9 of the module document took out of the hit test. A view
// rebuilds this when the document changes and paints, pans and zooms from it.
std::vector<ScopeItem> layout_of_scope(const model::Model& m, const std::string& scope);

// Where a scope sits in the subnet tree: the containment a breadcrumb shows.
//
// `steps` is outermost first and the top level is always its front, as an empty string, so the
// chain of the top level itself is one step and the chain of `floor1` inside `campus` is
// `["", "campus", "floor1"]`.
//
// `broken` says the chain does not reach the top level: a parent that names no subnet of this
// document, or a parent chain that closes into a cycle. Both are documents `model::validate`
// refuses and both are documents an editor holds between two commands, so this answers rather
// than walking - and a view that is standing inside one needs to know, because "up" cannot mean
// "my parent" there.
struct ScopeChain {
    std::vector<std::string> steps;
    bool broken = false;
    bool operator==(const ScopeChain&) const = default;
};

// The containment of `scope`, in ONE pass with one index over the subnets.
//
// It is here rather than in the canvas because of what the obvious version costs. Walking the
// parent chain with a linear search per step, and checking "have I been here before" with a
// linear search over the chain so far, is quadratic in the nesting depth twice over: on a
// document 2000 subnets deep that measured 363 ms per keystroke in the development build and
// 5.3 ms optimised, and every edit pays it because a breadcrumb is refreshed after every edit.
// Indexed, the same walk is one lookup per step.
//
// No step appears twice, whatever the parents say, so the answer is a containment and never a
// lap of a cycle; the subnet count bounds it as a second line of defence.
ScopeChain scope_chain_of(const model::Model& m, const std::string& scope);

// What is at `p`, topmost first. The order is nodes, then subnets, then links, and it is a
// precedence rule rather than a drawing order: a point object that the pointer is inside beats a
// line that merely passes nearby, and a link is the thing a user is least likely to be aiming at
// when something else is under the pointer as well.
//
// A node is a circle of `node_radius` and a subnet is a square of half-extent `subnet_radius`,
// which is what each of them is drawn as; see `HitParams`.
std::vector<ObjectRef> hit_test_all(const model::Model& m, const std::string& scope, Point p,
                                    const HitParams& params = {});

// The topmost object at `p`, which is what a click selects.
std::optional<ObjectRef> hit_test(const model::Model& m, const std::string& scope, Point p,
                                  const HitParams& params = {});

// What a rubber band encloses: every node and subnet of `scope` whose position is inside `r`,
// and every link of `scope` whose BOTH endpoints are inside it. Requiring both ends is the rule
// that makes a band select a sub-network rather than every wire that happens to cross it.
std::vector<ObjectRef> objects_in(const model::Model& m, const std::string& scope, const Rect& r);

// The squared distance from `p` to the segment a-b. Exposed because the link hit test is the one
// piece of geometry here a view may want to reuse (for example to draw the hit area it would
// have tested), and because a test that checks the rule should be able to check the arithmetic.
double distance_to_segment(Point p, Point a, Point b);

}  // namespace netlab::ui
