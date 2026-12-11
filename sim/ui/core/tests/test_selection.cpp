// Selection and hit-testing as geometry over the model. Every case here is a click a user makes,
// answered without a scene graph, a widget or a display - which is the point: the rule that
// decides whether a click lands on a node or on the link that ends at it is tested in the same
// suite as the rest of the tree.
#include <catch2/catch_test_macros.hpp>

#include <catch2/matchers/catch_matchers_floating_point.hpp>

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
    CHECK(netlab::ui::position_of(m, node("b")) == Point{50.0, 0.0});
    CHECK(netlab::ui::position_of(m, subnet("campus")) == Point{100.0, 100.0});
    CHECK(netlab::ui::position_of(m, link("a_b")) == Point{25.0, 0.0});  // the midpoint
    CHECK_FALSE(netlab::ui::position_of(m, node("nope")).has_value());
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
