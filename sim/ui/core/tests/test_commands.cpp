// Every command, applied and then reverted, must leave the model EQUAL to what it started as.
// `model.hpp` defaults `operator==` on every structure, so "equal" here means every field of
// every object in every list, in order - which is the strong form, and the one that catches an
// undo that restores a deleted link to the end of a list instead of to the position it held.
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

#include "netlab/ui/commands.hpp"

using namespace netlab;
using netlab::ui::EditError;

namespace {

// A small network with enough shape to catch ordering mistakes: three nodes, three links in an
// order that is not the order the nodes are in, two subnets one inside the other, attributes on
// a node and on a link, and a scenario that refers to a node by name twice.
model::Model sample() {
    model::Model m;
    m.name = "sample";

    model::LinkModel lm;
    lm.name = "10baseT";
    lm.rate_bps = 1e7;
    m.link_models.push_back(lm);

    model::NodeModel nm;
    nm.name = "station";
    m.node_models.push_back(nm);

    model::Subnet outer;
    outer.name = "campus";
    m.subnets.push_back(outer);
    model::Subnet inner;
    inner.name = "floor1";
    inner.parent = "campus";
    m.subnets.push_back(inner);

    for (const char* n : {"a", "b", "c"}) {
        model::Node node;
        node.name = n;
        node.node_model = "station";
        node.x = 1.0;
        node.y = 2.0;
        m.nodes.push_back(node);
    }
    m.nodes[1].attrs.push_back(model::NamedValue{"priority", model::Value::integer(3)});

    // Deliberately not in node order: b-c first, then a-b, then a-c.
    const std::pair<const char*, std::pair<const char*, const char*>> wires[] = {
        {"bc", {"b", "c"}}, {"ab", {"a", "b"}}, {"ac", {"a", "c"}}};
    for (const auto& [name, ends] : wires) {
        model::Link l;
        l.name = name;
        l.link_model = "10baseT";
        l.a = ends.first;
        l.b = ends.second;
        m.links.push_back(l);
    }
    m.links[0].attrs.push_back(model::NamedValue{"cost", model::Value::integer(7)});

    model::Scenario sc;
    sc.name = "base";
    model::Override ov;
    ov.target_kind = model::TargetKind::Node;
    ov.target = "b";
    ov.attr = "priority";
    ov.value = model::Value::integer(9);
    sc.overrides.push_back(ov);
    model::StatSelection ss;
    ss.scope = "b";
    ss.name = "throughput";
    sc.statistics.push_back(ss);
    m.scenarios.push_back(sc);
    return m;
}

// Applies a command to a copy of `sample()`, requires it to succeed, reverts it, and requires
// the model to be what it was. Returns the model as it stood BETWEEN the two, so a caller can
// also assert what the command actually did.
model::Model round_trip(ui::Command& c) {
    model::Model m = sample();
    const model::Model before = m;
    REQUIRE(c.apply(m) == EditError::Ok);
    model::Model after = m;
    c.revert(m);
    REQUIRE(m == before);
    return after;
}

}  // namespace

TEST_CASE("every command reverts to exactly the model it was given", "[ui][command]") {
    SECTION("add a node") {
        ui::AddNode c("d", "station", 5.0, 6.0);
        const model::Model after = round_trip(c);
        REQUIRE(after.nodes.size() == 4);
        CHECK(after.nodes.back().name == "d");
        CHECK(after.nodes.back().x == 5.0);
    }
    SECTION("delete a node, and the links that end on it") {
        ui::DeleteNode c("b");
        const model::Model after = round_trip(c);
        CHECK(after.nodes.size() == 2);
        // "b" is an endpoint of bc and ab, so only ac survives.
        REQUIRE(after.links.size() == 1);
        CHECK(after.links[0].name == "ac");
        CHECK(c.links_removed() == 2);
    }
    SECTION("move a node") {
        ui::MoveNode c("a", 11.0, 12.0);
        const model::Model after = round_trip(c);
        CHECK(after.nodes[0].x == 11.0);
        CHECK(after.nodes[0].y == 12.0);
    }
    SECTION("rename a node, and everything that referred to it") {
        ui::RenameNode c("b", "server");
        const model::Model after = round_trip(c);
        CHECK(after.nodes[1].name == "server");
        CHECK(after.links[0].a == "server");           // bc
        CHECK(after.links[1].b == "server");           // ab
        CHECK(after.scenarios[0].overrides[0].target == "server");
        CHECK(after.scenarios[0].statistics[0].scope == "server");
        CHECK(c.links_rewritten() == 2);
        CHECK(c.overrides_rewritten() == 1);
        CHECK(c.statistics_rewritten() == 1);
    }
    SECTION("add a link") {
        ui::AddLink c("ca", "10baseT", "c", "a");
        const model::Model after = round_trip(c);
        CHECK(after.links.size() == 4);
    }
    SECTION("delete a link from the middle of the list") {
        ui::DeleteLink c("ab");
        const model::Model after = round_trip(c);
        REQUIRE(after.links.size() == 2);
        CHECK(after.links[0].name == "bc");
        CHECK(after.links[1].name == "ac");
    }
    SECTION("add a subnet") {
        ui::AddSubnet c("floor2", 3.0, 4.0, "campus");
        const model::Model after = round_trip(c);
        CHECK(after.subnets.size() == 3);
        CHECK(after.subnets.back().parent == "campus");
    }
    SECTION("move a node into a subnet") {
        ui::Reparent c(ui::Reparent::Kind::Node, "a", "floor1");
        const model::Model after = round_trip(c);
        CHECK(after.nodes[0].subnet == "floor1");
    }
    SECTION("move a subnet to the top level") {
        ui::Reparent c(ui::Reparent::Kind::Subnet, "floor1", "");
        const model::Model after = round_trip(c);
        CHECK(after.subnets[1].parent.empty());
    }
    SECTION("set an attribute that was not there") {
        ui::SetAttr c(ui::SetAttr::Target::Node, "a", "priority", model::Value::integer(5));
        const model::Model after = round_trip(c);
        REQUIRE(after.nodes[0].attrs.size() == 1);
        CHECK(after.nodes[0].attrs[0].value.i == 5);
    }
    SECTION("set an attribute that was already there") {
        ui::SetAttr c(ui::SetAttr::Target::Node, "b", "priority", model::Value::integer(5));
        const model::Model after = round_trip(c);
        REQUIRE(after.nodes[1].attrs.size() == 1);
        CHECK(after.nodes[1].attrs[0].value.i == 5);
    }
    SECTION("clear an attribute of a link") {
        ui::ClearAttr c(ui::SetAttr::Target::Link, "bc", "cost");
        const model::Model after = round_trip(c);
        CHECK(after.links[0].attrs.empty());
    }
}

TEST_CASE("a command that cannot apply changes nothing at all", "[ui][command]") {
    // The whole undo stack rests on this: a command that half-applied and reported failure would
    // leave the document holding a model nobody recorded an inverse for.
    struct Case {
        std::string what;
        std::unique_ptr<ui::Command> cmd;
        EditError expected;
    };
    std::vector<Case> cases;
    cases.push_back({"a name already taken", std::make_unique<ui::AddNode>("a", "station", 0.0, 0.0),
                     EditError::NameInUse});
    cases.push_back({"an empty name", std::make_unique<ui::AddNode>("", "station", 0.0, 0.0),
                     EditError::NameInvalid});
    cases.push_back({"a node that is not there", std::make_unique<ui::DeleteNode>("zz"),
                     EditError::NoSuchObject});
    cases.push_back({"a link to itself", std::make_unique<ui::AddLink>("aa", "10baseT", "a", "a"),
                     EditError::EndpointInvalid});
    cases.push_back({"a link to a node that is not there",
                     std::make_unique<ui::AddLink>("az", "10baseT", "a", "z"),
                     EditError::NoSuchObject});
    cases.push_back({"a subnet inside itself",
                     std::make_unique<ui::Reparent>(ui::Reparent::Kind::Subnet, "campus", "floor1"),
                     EditError::WouldCycle});
    cases.push_back({"a node placed in a subnet that is not there",
                     std::make_unique<ui::AddNode>("d", "station", 0.0, 0.0, "nowhere"),
                     EditError::NoSuchObject});
    cases.push_back({"an attribute on an object that is not there",
                     std::make_unique<ui::SetAttr>(ui::SetAttr::Target::Node, "zz", "p",
                                                   model::Value::integer(1)),
                     EditError::NoSuchObject});
    cases.push_back({"clearing an attribute that is not set",
                     std::make_unique<ui::ClearAttr>(ui::SetAttr::Target::Node, "a", "p"),
                     EditError::NoSuchObject});

    for (Case& c : cases) {
        INFO(c.what);
        model::Model m = sample();
        const model::Model before = m;
        CHECK(c.cmd->apply(m) == c.expected);
        CHECK(m == before);
    }
}

TEST_CASE("a subnet cannot be moved below itself at any depth", "[ui][command]") {
    // One level of checking would let this through: campus -> floor1 -> room2, then campus into
    // room2. The parent chain has to be walked.
    model::Model m = sample();
    model::Subnet room;
    room.name = "room2";
    room.parent = "floor1";
    m.subnets.push_back(room);

    ui::Reparent c(ui::Reparent::Kind::Subnet, "campus", "room2");
    const model::Model before = m;
    CHECK(c.apply(m) == EditError::WouldCycle);
    CHECK(m == before);
}

TEST_CASE("a drag is one undo", "[ui][command]") {
    model::Model m = sample();
    const model::Model before = m;

    ui::MoveNode drag("a", 10.0, 10.0);
    REQUIRE(drag.apply(m) == EditError::Ok);
    for (double step = 11.0; step <= 14.0; step += 1.0) {
        ui::MoveNode next("a", step, step);
        REQUIRE(drag.merge(next));  // same node, so the drag absorbs it
        REQUIRE(next.apply(m) == EditError::Ok);
    }
    CHECK(m.nodes[0].x == 14.0);

    // Reverting the merged command has to go back to where the drag STARTED, not to the last
    // intermediate position.
    drag.revert(m);
    CHECK(m == before);

    ui::MoveNode other("b", 1.0, 1.0);
    CHECK_FALSE(drag.merge(other));  // a different node ends the drag
}
