// Selection and hit-testing as geometry over the model. Every case here is a click a user makes,
// answered without a scene graph, a widget or a display - which is the point: the rule that
// decides whether a click lands on a node or on the link that ends at it is tested in the same
// suite as the rest of the tree.
#include <catch2/catch_test_macros.hpp>

#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "netlab/ui/selection.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::ObjectKind;
using netlab::ui::ObjectRef;
using netlab::ui::Point;
using netlab::ui::Rect;
using netlab::ui::Selection;
using netlab::ui::test::sample;

namespace {

ObjectRef node(std::string name) { return ObjectRef{ObjectKind::Node, std::move(name)}; }
ObjectRef link(std::string name) { return ObjectRef{ObjectKind::Link, std::move(name)}; }
ObjectRef subnet(std::string name) { return ObjectRef{ObjectKind::Subnet, std::move(name)}; }

}  // namespace

TEST_CASE("a selection is a set, and its order does not depend on the clicking order") {
    Selection s;
    CHECK(s.empty());
    CHECK(s.add(node("b")));
    CHECK(s.add(node("a")));
    CHECK_FALSE(s.add(node("a")));  // already there
    CHECK(s.size() == 2);
    CHECK(s.contains(node("a")));
    CHECK_FALSE(s.contains(node("c")));
    CHECK_FALSE(s.contains(link("a")));  // the kind is part of the identity

    Selection other;
    other.add(node("a"));
    other.add(node("b"));
    CHECK(s == other);

    CHECK_FALSE(s.toggle(node("a")));  // removed
    CHECK(s.toggle(node("a")));        // and back
    CHECK(s.remove(node("a")));
    CHECK_FALSE(s.remove(node("a")));
    CHECK(s.single() == node("b"));
    s.add(node("z"));
    CHECK_FALSE(s.single().has_value());  // what a property sheet asks
    CHECK(s.names(ObjectKind::Node) == std::vector<std::string>{"b", "z"});
    s.clear();
    CHECK(s.empty());
}

TEST_CASE("a selection never names an object the model no longer holds") {
    const model::Model m = sample();
    Selection s;
    s.add(node("a"));
    s.add(node("ghost"));
    s.add(link("a_b"));
    s.add(link("ghost"));
    s.add(subnet("campus"));
    s.add(subnet("ghost"));
    CHECK(s.prune(m) == 3);
    CHECK(s.size() == 3);
    CHECK(s.contains(node("a")));
    CHECK_FALSE(s.contains(node("ghost")));
}

TEST_CASE("the objects of a scope are the ones a canvas draws") {
    const model::Model m = sample();
    SECTION("the top level") {
        const auto objs = netlab::ui::objects_of_scope(m, "");
        // a and b are there; c, d and e are inside subnets. campus is there as a container.
        // a_b joins two top-level nodes; a_d and b_c cross into campus, so they are drawn to the
        // campus icon; d_e is inside floor1 and is not drawn here at all.
        CHECK(objs == std::vector<ObjectRef>{node("a"), node("b"), link("a_b"), link("a_d"),
                                             link("b_c"), subnet("campus")});
    }
    SECTION("inside campus") {
        const auto objs = netlab::ui::objects_of_scope(m, "campus");
        // c is a node of campus, floor1 is its child subnet. a_d goes from outside to a node
        // inside floor1, so inside campus it has only one end and is not drawn; d_e has both
        // ends inside floor1, which is one object here, so it is not drawn either.
        CHECK(objs == std::vector<ObjectRef>{node("c"), subnet("floor1")});
    }
    SECTION("inside floor1") {
        const auto objs = netlab::ui::objects_of_scope(m, "floor1");
        CHECK(objs == std::vector<ObjectRef>{node("d"), node("e"), link("d_e")});
    }
}

TEST_CASE("a node deeper down is drawn as the subnet that holds it") {
    const model::Model m = sample();
    CHECK(netlab::ui::representative_in(m, "", "a") == node("a"));
    CHECK(netlab::ui::representative_in(m, "", "c") == subnet("campus"));
    CHECK(netlab::ui::representative_in(m, "", "d") == subnet("campus"));
    CHECK(netlab::ui::representative_in(m, "campus", "d") == subnet("floor1"));
    CHECK(netlab::ui::representative_in(m, "campus", "c") == node("c"));
    CHECK(netlab::ui::representative_in(m, "floor1", "d") == node("d"));
    // A node that is not in this scope at all, and one that is not in the model.
    CHECK_FALSE(netlab::ui::representative_in(m, "floor1", "a").has_value());
    CHECK_FALSE(netlab::ui::representative_in(m, "", "nope").has_value());
}

TEST_CASE("a click on a node beats the links that end on it") {
    const model::Model m = sample();
    // Node `a` sits at (0,0); a_b and a_d both start there, so all three are under the pointer.
    const auto all = netlab::ui::hit_test_all(m, "", Point{0.0, 0.0});
    CHECK(all == std::vector<ObjectRef>{node("a"), link("a_b"), link("a_d")});
    CHECK(netlab::ui::hit_test(m, "", Point{0.0, 0.0}) == node("a"));
}

TEST_CASE("a click on a subnet beats the links drawn to it") {
    const model::Model m = sample();
    // campus is at (100,100), and both a_d and b_c are drawn to it.
    const auto all = netlab::ui::hit_test_all(m, "", Point{100.0, 100.0});
    CHECK(all == std::vector<ObjectRef>{subnet("campus"), link("a_d"), link("b_c")});
}

TEST_CASE("a click between two nodes hits the link and nothing else") {
    const model::Model m = sample();
    CHECK(netlab::ui::hit_test(m, "", Point{25.0, 0.0}) == link("a_b"));
    // Ten units off the line is outside the link's tolerance, and far from both nodes.
    CHECK_FALSE(netlab::ui::hit_test(m, "", Point{25.0, 10.0}).has_value());
    // Four units off is exactly the tolerance, and is a hit.
    CHECK(netlab::ui::hit_test(m, "", Point{25.0, 4.0}) == link("a_b"));
}

TEST_CASE("the hit radii are what the parameters say, so a zoomed view can scale them") {
    const model::Model m = sample();
    netlab::ui::HitParams p;
    SECTION("the default node radius is 12 units") {
        CHECK(netlab::ui::hit_test(m, "", Point{12.0, 0.0}) == node("a"));
        // 12.5 away from `a` and 37.5 from `b`: outside both icons, but still on the link.
        CHECK(netlab::ui::hit_test(m, "", Point{12.5, 0.0}) == link("a_b"));
    }
    SECTION("a view zoomed in to 4x passes a quarter of them") {
        p.node_radius = 3.0;
        p.link_tolerance = 1.0;
        CHECK(netlab::ui::hit_test(m, "", Point{4.0, 0.0}, p) == link("a_b"));
        CHECK_FALSE(netlab::ui::hit_test(m, "", Point{25.0, 2.0}, p).has_value());
    }
    SECTION("nothing at all under the pointer") {
        CHECK_FALSE(netlab::ui::hit_test(m, "", Point{-500.0, -500.0}).has_value());
    }
    SECTION("and a scope with nothing in it") {
        CHECK(netlab::ui::hit_test_all(m, "nowhere", Point{0.0, 0.0}).empty());
    }
}

TEST_CASE("hit-testing happens inside one scope only") {
    const model::Model m = sample();
    // Node `d` is at (5,5) inside floor1, and node `a` is at (0,0) at the top level. A click at
    // (5,5) in the top-level scope must not find `d`, however close its coordinates are: the two
    // live on different canvases.
    CHECK(netlab::ui::hit_test(m, "", Point{5.0, 5.0}) == node("a"));
    CHECK(netlab::ui::hit_test(m, "floor1", Point{5.0, 5.0}) == node("d"));
}

TEST_CASE("a rubber band takes what is inside it, and a link only with both ends") {
    const model::Model m = sample();
    SECTION("the two top-level nodes and the link between them") {
        const auto in = netlab::ui::objects_in(m, "", Rect{-5.0, -5.0, 55.0, 5.0});
        CHECK(in == std::vector<ObjectRef>{node("a"), node("b"), link("a_b")});
    }
    SECTION("one node is not enough for the link") {
        const auto in = netlab::ui::objects_in(m, "", Rect{-5.0, -5.0, 25.0, 5.0});
        CHECK(in == std::vector<ObjectRef>{node("a")});
    }
    SECTION("a band drawn upwards and to the left is the same band") {
        const auto in = netlab::ui::objects_in(m, "", Rect{55.0, 5.0, -5.0, -5.0});
        CHECK(in == std::vector<ObjectRef>{node("a"), node("b"), link("a_b")});
    }
    SECTION("a band around everything at the top level") {
        const auto in = netlab::ui::objects_in(m, "", Rect{-10.0, -10.0, 200.0, 200.0});
        CHECK(in == std::vector<ObjectRef>{node("a"), node("b"), link("a_b"), link("a_d"),
                                           link("b_c"), subnet("campus")});
    }
}

TEST_CASE("where an object is drawn") {
    const model::Model m = sample();
    using netlab::ui::position_of;
    CHECK(position_of(m, "", node("b")) == Point{50.0, 0.0});
    CHECK(position_of(m, "", subnet("campus")) == Point{100.0, 100.0});
    CHECK(position_of(m, "", link("a_b")) == Point{25.0, 0.0});  // the midpoint
    CHECK_FALSE(position_of(m, "", node("nope")).has_value());

    SECTION("an object that is not drawn in this scope has no position in it") {
        // `d` is inside floor1 and is drawn at the campus icon at the top level, not at (5,5):
        // asking for its position in the wrong scope used to answer with its own coordinates,
        // which is a point nothing on that canvas can be clicked at.
        CHECK_FALSE(position_of(m, "", node("d")).has_value());
        CHECK(position_of(m, "floor1", node("d")) == Point{5.0, 5.0});
        CHECK_FALSE(position_of(m, "", subnet("floor1")).has_value());
        CHECK(position_of(m, "campus", subnet("floor1")) == Point{20.0, 30.0});
    }

    SECTION("a link is the midpoint of the objects it is DRAWN between, not of its two nodes") {
        // The trap this signature exists to close. `b_c` joins b at the top level to c inside
        // campus, so at the top level it is drawn from b (50,0) to the campus icon (100,100).
        // The old scope-free answer was the midpoint of b and c, (30,5) - 70 units from the
        // line the hit test measures against, and nowhere near anything the user can see.
        CHECK(position_of(m, "", link("b_c")) == Point{75.0, 50.0});
        CHECK(position_of(m, "", link("a_d")) == Point{50.0, 50.0});
        // And the midpoint is ON the segment the hit test uses, which is the whole claim: a
        // click at the reported position finds the link.
        CHECK(netlab::ui::hit_test(m, "", *position_of(m, "", link("b_c"))) == link("b_c"));
        CHECK(netlab::ui::hit_test(m, "", *position_of(m, "", link("a_d"))) == link("a_d"));
        // A link drawn inside a child subnet has no position in the parent scope.
        CHECK_FALSE(position_of(m, "", link("d_e")).has_value());
        CHECK(position_of(m, "floor1", link("d_e")) == Point{5.5, 5.5});
    }
}

TEST_CASE("the whole scope's drawing geometry comes out in one pass") {
    const model::Model m = sample();
    using netlab::ui::layout_of_scope;
    using netlab::ui::ScopeItem;

    SECTION("it reports exactly what objects_of_scope reports, in the same order") {
        for (const char* scope : {"", "campus", "floor1", "nowhere"}) {
            const auto items = layout_of_scope(m, scope);
            std::vector<ObjectRef> refs;
            for (const ScopeItem& i : items) refs.push_back(i.ref);
            CHECK(refs == netlab::ui::objects_of_scope(m, scope));
        }
    }

    SECTION("every item carries the same geometry the single-object queries give") {
        for (const char* scope : {"", "campus", "floor1"}) {
            for (const ScopeItem& i : layout_of_scope(m, scope)) {
                CHECK(netlab::ui::position_of(m, scope, i.ref) == i.at);
                if (i.ref.kind != ObjectKind::Link) {
                    CHECK(i.a == i.at);
                    CHECK(i.b == i.at);
                } else {
                    // The ends are the objects the link is DRAWN between, so a click at either
                    // of them hits something of this scope and the midpoint is between them.
                    CHECK(netlab::ui::hit_test(m, scope, i.a).has_value());
                    CHECK(netlab::ui::hit_test(m, scope, i.b).has_value());
                    CHECK(i.at.x == (i.a.x + i.b.x) / 2.0);
                    CHECK(i.at.y == (i.a.y + i.b.y) / 2.0);
                }
            }
        }
    }

    SECTION("a link that crosses out of the scope is drawn to the subnet icon") {
        const auto items = layout_of_scope(m, "");
        const auto it = std::find_if(items.begin(), items.end(), [](const ScopeItem& i) {
            return i.ref == link("b_c");
        });
        REQUIRE(it != items.end());
        CHECK(it->a == Point{50.0, 0.0});      // b, at the top level
        CHECK(it->b == Point{100.0, 100.0});   // the campus icon, NOT c's own (10,10)
    }

    SECTION("a parent chain that is a cycle answers rather than walking") {
        model::Model cyclic = sample();
        cyclic.subnets[0].parent = "floor1";
        for (const char* scope : {"", "campus", "floor1"}) {
            const auto items = layout_of_scope(cyclic, scope);
            std::vector<ObjectRef> refs;
            for (const ScopeItem& i : items) refs.push_back(i.ref);
            CHECK(refs == netlab::ui::objects_of_scope(cyclic, scope));
        }
    }

    SECTION("a coordinate the model holds is reported as the model holds it") {
        model::Model broken = sample();
        broken.nodes[0].x = std::numeric_limits<double>::infinity();
        const auto items = layout_of_scope(broken, "");
        const auto it = std::find_if(items.begin(), items.end(), [](const ScopeItem& i) {
            return i.ref == node("a");
        });
        REQUIRE(it != items.end());
        CHECK(std::isinf(it->at.x));  // a view has to cope; this layer does not invent a number
    }
}

TEST_CASE("the distance from a point to a link") {
    using Catch::Matchers::WithinAbs;
    const Point a{0.0, 0.0};
    const Point b{10.0, 0.0};
    CHECK_THAT(netlab::ui::distance_to_segment(Point{5.0, 3.0}, a, b), WithinAbs(3.0, 1e-12));
    // Past the end of the segment it is the distance to the end, not to the infinite line: a
    // click twenty units beyond a short link is not a click on the link.
    CHECK_THAT(netlab::ui::distance_to_segment(Point{30.0, 0.0}, a, b), WithinAbs(20.0, 1e-12));
    CHECK_THAT(netlab::ui::distance_to_segment(Point{-3.0, 4.0}, a, b), WithinAbs(5.0, 1e-12));
    // A link whose ends are at the same point, which happens while a node is dragged onto
    // another: the distance to the point, and no division by zero.
    CHECK_THAT(netlab::ui::distance_to_segment(Point{3.0, 4.0}, a, a), WithinAbs(5.0, 1e-12));
}

TEST_CASE("a parent chain that is a cycle does not hang the hit test") {
    // The loader refuses this, but an editor can hold it between two commands, and the canvas
    // repaints in between.
    model::Model m = sample();
    m.subnets[0].parent = "floor1";  // campus inside floor1 inside campus
    CHECK_FALSE(netlab::ui::representative_in(m, "", "d").has_value());
    CHECK(netlab::ui::objects_of_scope(m, "").empty() == false);  // a and b are still drawn
    CHECK(netlab::ui::hit_test(m, "", Point{0.0, 0.0}) == node("a"));
}

TEST_CASE("a subnet's hit area is the square it is drawn as, not a circle inside it") {
    // A canvas draws a subnet as a box `2 x subnet_radius` across - a container rather than a
    // thing - and the whole of what is drawn has to be the thing the hit test measures. Tested
    // as a radius, the four corners of that box are not part of it: `campus` is at (100,100)
    // with a half-extent of 16, so a click at (114,114) is inside the box, and inside its inner
    // outline too, while being 19.8 away in a straight line.
    const model::Model m = sample();
    CHECK(netlab::ui::hit_test(m, "", Point{114.0, 114.0}) == subnet("campus"));
    CHECK(netlab::ui::hit_test(m, "", Point{100.0 - 16.0, 100.0 + 16.0}) == subnet("campus"));
    // And it ends where the icon ends: one unit past the edge on either axis is outside.
    CHECK_FALSE(netlab::ui::hit_test(m, "", Point{117.0, 114.0}).has_value());
    CHECK_FALSE(netlab::ui::hit_test(m, "", Point{114.0, 117.0}).has_value());
    // The parameter still means what a zoomed view passes: a quarter of it at 4x.
    netlab::ui::HitParams quarter;
    quarter.subnet_radius = 4.0;
    CHECK(netlab::ui::hit_test(m, "", Point{103.0, 103.0}, quarter) == subnet("campus"));
    CHECK_FALSE(netlab::ui::hit_test(m, "", Point{105.0, 103.0}, quarter).has_value());
    SECTION("half a position that is a NaN is a miss on both axes, not a hit on one") {
        model::Model broken = sample();
        broken.subnets[0].y = std::numeric_limits<double>::quiet_NaN();
        // The x axis would agree; the y axis cannot be compared at all, so there is nothing
        // under the pointer. An axis-at-a-time test written with `std::max` would answer
        // `campus` here, because `std::max(a, NaN)` is `a`.
        CHECK_FALSE(netlab::ui::hit_test(broken, "", Point{100.0, 100.0}).has_value());
        CHECK_FALSE(netlab::ui::hit_test(broken, "", Point{100.0, 0.0}).has_value());
    }
}
