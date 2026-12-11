// Every command, applied and then reverted, must leave the model EQUAL to what it started as.
// `model.hpp` defaults `operator==` on every structure, so "equal" here means every field of
// every object in every list, in order - which is the strong form, and the one that catches an
// undo that restores a deleted link to the end of a list instead of to the position it held.
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "netlab/ui/commands.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/selection.hpp"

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
    SECTION("move a subnet") {
        ui::MoveSubnet c("campus", 7.0, 8.0);
        const model::Model after = round_trip(c);
        CHECK(after.subnets[0].x == 7.0);
        CHECK(after.subnets[0].y == 8.0);
        // Only the subnet moved: what is inside it keeps its own coordinates, which are relative
        // to the canvas the user sees when they descend into it.
        CHECK(after.subnets[1].x == 0.0);
        CHECK(after.nodes[0].x == 1.0);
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

TEST_CASE("an edit with nothing to do is not an edit", "[ui][command]") {
    // A plain click of a node is a mouse-down and a mouse-up at one place, which a canvas turns
    // into a move to the position the node already holds. Returning `Ok` for it put an undo
    // entry that undoes nothing on the stack and marked the document modified, so a user who
    // clicked a node once was asked whether to save.
    model::Model m = sample();
    const model::Model before = m;

    ui::MoveNode click("a", m.nodes[0].x, m.nodes[0].y);
    CHECK(click.apply(m) == EditError::NothingToDo);
    CHECK(m == before);  // and, like every refusal, it touched nothing

    ui::MoveSubnet subnet_click("campus", m.subnets[0].x, m.subnets[0].y);
    CHECK(subnet_click.apply(m) == EditError::NothingToDo);
    CHECK(m == before);

    SECTION("it is about the position NOW, not the position the command was built from") {
        ui::MoveNode away("a", 40.0, 40.0);
        REQUIRE(away.apply(m) == EditError::Ok);
        // The same command object again: the node is where it asked for, so there is nothing to
        // do - and the one that moved it is still the one holding the position to revert to.
        ui::MoveNode again("a", 40.0, 40.0);
        CHECK(again.apply(m) == EditError::NothingToDo);
        away.revert(m);
        CHECK(m == before);
    }

    SECTION("a node that is not there is still NoSuchObject, not NothingToDo") {
        ui::MoveNode ghost("nope", 1.0, 2.0);
        CHECK(ghost.apply(m) == EditError::NoSuchObject);
        ui::MoveSubnet ghost_subnet("nope", 1.0, 2.0);
        CHECK(ghost_subnet.apply(m) == EditError::NoSuchObject);
    }

    SECTION("a move away from a non-finite coordinate is a real edit") {
        // Equality is what decides, and a NaN is equal to nothing, so a document the user is
        // repairing by dragging a node back from nowhere is never told there is nothing to do.
        m.nodes[0].x = std::numeric_limits<double>::quiet_NaN();
        ui::MoveNode repair("a", 3.0, 4.0);
        CHECK(repair.apply(m) == EditError::Ok);
        CHECK(m.nodes[0].x == 3.0);
    }

    SECTION("and it has a sentence of its own") {
        CHECK(std::string(ui::describe(EditError::NothingToDo)) != "unknown");
    }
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

TEST_CASE("a drag of a subnet icon is one undo too", "[ui][command]") {
    model::Model m = sample();
    const model::Model before = m;

    ui::MoveSubnet drag("campus", 10.0, 10.0);
    REQUIRE(drag.apply(m) == EditError::Ok);
    for (double step = 11.0; step <= 14.0; step += 1.0) {
        ui::MoveSubnet next("campus", step, step);
        REQUIRE(drag.merge(next));
        REQUIRE(next.apply(m) == EditError::Ok);
    }
    CHECK(m.subnets[0].x == 14.0);
    drag.revert(m);
    CHECK(m == before);

    ui::MoveSubnet other("floor1", 1.0, 1.0);
    CHECK_FALSE(drag.merge(other));
    // Nor does a subnet move swallow a node move, or the other way round: `absorb` is reached
    // through the base class, where the only thing distinguishing them is the type.
    ui::MoveSubnet s("campus", 20.0, 20.0);
    ui::MoveNode n("a", 20.0, 20.0);
    CHECK_FALSE(s.absorb(n));
    CHECK_FALSE(n.absorb(s));
    CHECK(s.absorb(ui::MoveSubnet("campus", 21.0, 21.0)));
}

TEST_CASE("deleting a set is one command", "[ui][command]") {
    // A view that deletes a selection one command at a time pays the whole document's price per
    // object - a revalidation, a selection prune and a notification to every editor, which for an
    // editor that redraws a scope is the scope again. `DeleteObjects` is one edit, and the thing
    // it has to get exactly right is the one `DeleteNode` has to: a revert that puts every list
    // entry back at the index it came from, because `.nlm` is written canonically.
    SECTION("nodes and links together, reverted to exactly the model it was given") {
        ui::DeleteObjects c({"a", "c"}, {"bc"});
        const model::Model after = round_trip(c);
        CHECK(after.nodes.size() == 1);
        CHECK(after.nodes[0].name == "b");
        CHECK(after.links.empty());  // bc named, ab and ac went with a and c
        CHECK(c.nodes_deleted() == 2);
        CHECK(c.links_deleted() == 1);
        CHECK(c.describe() == "delete 3 objects");
    }
    SECTION("a link the user named that a node delete would have taken anyway") {
        // The link goes first, deliberately: deleting the node first would leave this one's own
        // delete reporting an object that is not there. Both orders have to end in the same model
        // and the revert has to put the link back where it was in the list.
        ui::DeleteObjects c({"b"}, {"ab"});
        const model::Model after = round_trip(c);
        REQUIRE(after.links.size() == 1);
        CHECK(after.links[0].name == "ac");
        CHECK(after.nodes.size() == 2);
    }
    SECTION("one object names itself in the undo menu") {
        ui::DeleteObjects one({"a"}, {});
        CHECK(one.describe() == "delete a");
        ui::DeleteObjects wire({}, {"ab"});
        CHECK(wire.describe() == "delete link ab");
    }
    SECTION("a name the model does not hold is skipped, not refused") {
        // A selection is a set of NAMES and a view may hold one that an edit from somewhere else
        // has taken away. The rest of the delete still happens.
        model::Model m = sample();
        const model::Model before = m;
        ui::DeleteObjects c({"a", "ghost"}, {});
        REQUIRE(c.apply(m) == EditError::Ok);
        CHECK(c.nodes_deleted() == 1);
        CHECK(m.nodes.size() == 2);
        c.revert(m);
        CHECK(m == before);
    }
    SECTION("nothing named is there: nothing happens and nothing is announced") {
        model::Model m = sample();
        const model::Model before = m;
        ui::DeleteObjects c({"ghost"}, {"phantom"});
        CHECK(c.apply(m) == EditError::NoSuchObject);
        CHECK(m == before);  // untouched, exactly as every other refusal leaves it
    }
    SECTION("the overrides that named what went come back too") {
        // `b` is the node the sample's scenario overrides and takes a statistic from, so this is
        // the case where a revert has to restore more than two lists.
        ui::DeleteObjects c({"b"}, {});
        const model::Model after = round_trip(c);
        CHECK(after.scenarios[0].overrides.empty());
    }
    SECTION("through a document, it is one entry in the history") {
        ui::Document doc(sample());
        const model::Model before = doc.model();
        REQUIRE(doc.run(std::make_unique<ui::DeleteObjects>(
                    std::vector<std::string>{"a", "b", "c"},
                    std::vector<std::string>{"ab", "ac", "bc"})) == EditError::Ok);
        CHECK(doc.model().nodes.empty());
        CHECK(doc.model().links.empty());
        CHECK(doc.undo_text() == "delete 6 objects");
        REQUIRE(doc.undo());
        CHECK(doc.model() == before);
        CHECK_FALSE(doc.can_undo());  // ONE entry, not six
    }
}

TEST_CASE("the containment of a scope, and the shapes it has to survive", "[ui][selection]") {
    SECTION("the top level is one step, and a nested scope is its whole chain") {
        const ui::ScopeChain top = ui::scope_chain_of(sample(), "");
        CHECK(top.steps == std::vector<std::string>{""});
        CHECK_FALSE(top.broken);
        const ui::ScopeChain deep = ui::scope_chain_of(sample(), "floor1");
        CHECK(deep.steps == std::vector<std::string>{"", "campus", "floor1"});
        CHECK_FALSE(deep.broken);
    }
    SECTION("a parent that is not a subnet of this document") {
        model::Model m = sample();
        m.subnets[0].parent = "nowhere";
        const ui::ScopeChain chain = ui::scope_chain_of(m, "floor1");
        CHECK(chain.broken);
        CHECK(chain.steps.front().empty());  // and there is still a way to the top
        CHECK(chain.steps.size() <= m.subnets.size() + 1);
    }
    SECTION("a cycle shows no step twice and says it is broken") {
        model::Model m = sample();
        m.subnets[0].parent = "floor1";  // campus inside floor1 inside campus
        const ui::ScopeChain chain = ui::scope_chain_of(m, "floor1");
        CHECK(chain.broken);
        CHECK(chain.steps == std::vector<std::string>{"", "campus", "floor1"});
        model::Model self = sample();
        self.subnets[0].parent = "campus";
        const ui::ScopeChain own = ui::scope_chain_of(self, "campus");
        CHECK(own.broken);
        CHECK(own.steps == std::vector<std::string>{"", "campus"});
    }
    SECTION("a scope that is not a subnet at all") {
        const ui::ScopeChain chain = ui::scope_chain_of(sample(), "no_such_thing");
        CHECK(chain.broken);
        CHECK(chain.steps == std::vector<std::string>{""});
    }
}
