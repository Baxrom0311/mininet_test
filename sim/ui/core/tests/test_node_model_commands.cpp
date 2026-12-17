// The node-model command set: modules, their kinds, their process models, and the wiring.
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <memory>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/node_layout.hpp"
#include "netlab/ui/node_model_commands.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::EditError;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::module_of;
using netlab::ui::test::refused;
using netlab::ui::test::sample;

namespace {

const model::NodeModel& station(const model::Model& m) {
    REQUIRE(m.node_models.size() == 1);
    return m.node_models.front();
}

const model::Module* module_named(const model::Model& m, const std::string& name) {
    for (const model::Module& mod : station(m).modules) {
        if (mod.name == name) return &mod;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("the sample model this suite edits is a valid one") {
    // Every refusal in this file claims to be the loader's rule. That claim is only worth
    // something if the model starts out valid.
    const model::Model m = sample();
    const auto ok = model::validate(m);
    REQUIRE(ok.has_value());
}

TEST_CASE("a module is added and taken back") {
    model::Model m = sample();
    ui::AddModule add("station", module_of("sink", model::ModuleKind::Sink));
    apply_revert_equal(m, add);
}

TEST_CASE("a module is refused when its kind and its process model disagree") {
    model::Model m = sample();
    SECTION("a processor must name one") {
        ui::AddModule add("station", module_of("p2", model::ModuleKind::Processor));
        refused(m, add, EditError::KindInvalid);
    }
    SECTION("a transmitter must not") {
        ui::AddModule add("station", module_of("t2", model::ModuleKind::Transmitter, "src_proc"));
        refused(m, add, EditError::KindInvalid);
    }
    SECTION("and the process model has to exist") {
        ui::AddModule add("station", module_of("p2", model::ModuleKind::Processor, "nope"));
        refused(m, add, EditError::NoSuchObject);
    }
    SECTION("a name already taken") {
        ui::AddModule add("station", module_of("tx", model::ModuleKind::Sink));
        refused(m, add, EditError::NameInUse);
    }
    SECTION("an empty name") {
        ui::AddModule add("station", module_of("", model::ModuleKind::Sink));
        refused(m, add, EditError::NameInvalid);
    }
    SECTION("a node model that is not there") {
        ui::AddModule add("router", module_of("sink", model::ModuleKind::Sink));
        refused(m, add, EditError::NoSuchObject);
    }
}

TEST_CASE("deleting a module takes its connections and its link endpoints with it") {
    model::Model m = sample();
    ui::DeleteModule del("station", "tx");
    const model::Model before = m;
    REQUIRE(del.apply(m) == EditError::Ok);

    // `queue_tx` ended on it, and the link a_b named it as its `a` port.
    CHECK(del.connections_removed() == 1);
    CHECK(del.endpoints_cleared() == 1);
    CHECK(station(m).connections.size() == 2);
    CHECK(module_named(m, "tx") == nullptr);
    for (const model::Link& l : m.links) {
        CHECK(l.a_module != "tx");
        CHECK(l.b_module != "tx");
    }
    // The connection that was in the MIDDLE of the list is the one removed, so a revert that
    // appends instead of inserting would be caught here.
    del.revert(m);
    REQUIRE(m == before);
}

TEST_CASE("deleting the module in the middle of the wiring restores every position") {
    model::Model m = sample();
    ui::DeleteModule del("station", "proc");
    const model::Model before = m;
    REQUIRE(del.apply(m) == EditError::Ok);
    CHECK(del.connections_removed() == 2);  // proc_queue and rx_proc
    CHECK(station(m).connections.size() == 1);
    CHECK(station(m).connections.front().name == "queue_tx");
    del.revert(m);
    REQUIRE(m == before);
}

TEST_CASE("a module rename follows into the connections and the link ports") {
    model::Model m = sample();
    ui::RenameModule ren("station", "tx", "xmt");
    const model::Model before = m;
    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.connections_rewritten() == 1);
    CHECK(ren.endpoints_rewritten() == 1);
    CHECK(module_named(m, "xmt") != nullptr);
    for (const model::Connection& c : station(m).connections) {
        CHECK(c.src_module != "tx");
        CHECK(c.dst_module != "tx");
    }
    bool saw_port = false;
    for (const model::Link& l : m.links) {
        if (l.a_module == "xmt") saw_port = true;
    }
    CHECK(saw_port);
    // The renamed model is still one the loader accepts: a rename that missed a reference would
    // leave a connection naming a module that is not there.
    CHECK(model::validate(m).has_value());
    ren.revert(m);
    REQUIRE(m == before);
}

TEST_CASE("a module rename only follows into nodes built from THIS node model") {
    model::Model m = sample();
    // A second node model with a module of the same name, and a node using it with that module
    // at a link end. Renaming `station`'s `tx` must not touch it.
    model::NodeModel other;
    other.name = "bridge";
    other.modules = {module_of("tx", model::ModuleKind::Transmitter),
                     module_of("rx", model::ModuleKind::Receiver)};
    m.node_models.push_back(other);
    model::Node n;
    n.name = "br";
    n.node_model = "bridge";
    m.nodes.push_back(n);
    model::Link l;
    l.name = "a_br";
    l.link_model = "ptp";
    l.a = "a";
    l.b = "br";
    l.b_module = "tx";
    m.links.push_back(l);
    REQUIRE(model::validate(m).has_value());

    ui::RenameModule ren("station", "tx", "xmt");
    const model::Model before = m;
    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.endpoints_rewritten() == 1);  // a_b only, not a_br
    CHECK(m.links.back().b_module == "tx");
    ren.revert(m);
    REQUIRE(m == before);
}

TEST_CASE("a kind change is refused when the wiring or the process model would not survive it") {
    model::Model m = sample();
    SECTION("a receiver has no input stream, and proc_queue arrives at the queue") {
        ui::SetModuleKind set("station", "queue", model::ModuleKind::Receiver);
        refused(m, set, EditError::KindInvalid);
    }
    SECTION("a transmitter has no output stream, and queue_tx leaves the queue") {
        ui::SetModuleKind set("station", "queue", model::ModuleKind::Transmitter);
        refused(m, set, EditError::KindInvalid);
    }
    SECTION("a sink cannot run a process model") {
        ui::SetModuleKind set("station", "proc", model::ModuleKind::Sink);
        refused(m, set, EditError::KindInvalid);
    }
    SECTION("and a processor needs one") {
        ui::SetModuleKind set("station", "queue", model::ModuleKind::Processor);
        refused(m, set, EditError::KindInvalid);
    }
}

TEST_CASE("a kind change the wiring survives goes through") {
    model::Model m = sample();
    // `queue` sources and sinks a stream, and a processor can do both - but it needs a process
    // model, so the two commands go together, which is the order a user does it in.
    ui::SetProcessModel bind("station", "queue", "sink_proc");
    REQUIRE(bind.apply(m) == EditError::Ok);
    ui::SetModuleKind set("station", "queue", model::ModuleKind::Processor);
    apply_revert_equal(m, set);
    bind.revert(m);
    REQUIRE(m == sample());
}

TEST_CASE("binding and clearing a process model") {
    model::Model m = sample();
    SECTION("a queue may have one") {
        ui::SetProcessModel bind("station", "queue", "sink_proc");
        apply_revert_equal(m, bind);
    }
    SECTION("it has to exist") {
        ui::SetProcessModel bind("station", "queue", "nope");
        refused(m, bind, EditError::NoSuchObject);
    }
    SECTION("a transmitter may not have one") {
        ui::SetProcessModel bind("station", "tx", "sink_proc");
        refused(m, bind, EditError::KindInvalid);
    }
    SECTION("and a processor may not lose the one it has") {
        ui::SetProcessModel clear("station", "proc", "");
        refused(m, clear, EditError::KindInvalid);
    }
}

TEST_CASE("a module attribute is set, overwritten and taken back") {
    model::Model m = sample();
    SECTION("appended when it is not there") {
        ui::SetModuleAttr set("station", "queue", "capacity", model::Value::integer(64));
        apply_revert_equal(m, set);
    }
    SECTION("overwritten when it is") {
        ui::SetModuleAttr first("station", "queue", "capacity", model::Value::integer(64));
        REQUIRE(first.apply(m) == EditError::Ok);
        ui::SetModuleAttr second("station", "queue", "capacity", model::Value::integer(128));
        apply_revert_equal(m, second);
        first.revert(m);
        REQUIRE(m == sample());
    }
}

TEST_CASE("a stream is connected and disconnected") {
    model::Model m = sample();
    SECTION("the common case") {
        ui::Connect c = ui::Connect::stream("station", "rx_queue", "rx", 1, "queue", 1);
        apply_revert_equal(m, c);
    }
    SECTION("a statistic wire is a different kind of connection") {
        ui::Connect c = ui::Connect::stat_wire("station", "q_depth", "queue", "queue size",
                                               "proc", "backlog");
        apply_revert_equal(m, c);
        REQUIRE(c.apply(m) == EditError::Ok);
        CHECK(model::validate(m).has_value());
    }
    SECTION("and taking one away puts it back where it was") {
        ui::Disconnect d("station", "queue_tx");  // the middle of the list
        apply_revert_equal(m, d);
    }
}

TEST_CASE("a connection is refused for every reason the engine would refuse it") {
    model::Model m = sample();
    SECTION("a module that is not there") {
        ui::Connect c = ui::Connect::stream("station", "x", "nope", 0, "queue", 1);
        refused(m, c, EditError::NoSuchObject);
    }
    SECTION("a stream out of a transmitter") {
        ui::Connect c = ui::Connect::stream("station", "x", "tx", 0, "queue", 1);
        refused(m, c, EditError::KindInvalid);
    }
    SECTION("a stream into a receiver") {
        ui::Connect c = ui::Connect::stream("station", "x", "proc", 1, "rx", 0);
        refused(m, c, EditError::KindInvalid);
    }
    SECTION("an index past what the format can carry") {
        ui::Connect c = ui::Connect::stream("station", "x", "proc", 65536, "queue", 1);
        refused(m, c, EditError::IndexOutOfRange);
    }
    SECTION("a negative index") {
        ui::Connect c = ui::Connect::stream("station", "x", "proc", -1, "queue", 1);
        refused(m, c, EditError::IndexOutOfRange);
    }
    SECTION("a second stream out of an output index that is already wired") {
        // This is the one worth having: `Network::add_stream` reports Errc::Duplicate for it, so a
        // node model holding two cannot be instantiated - and nothing in the loader's validator
        // catches it, which is exactly why the editor has to.
        ui::Connect c = ui::Connect::stream("station", "proc_queue_2", "proc", 0, "queue", 1);
        refused(m, c, EditError::InUse);
    }
    SECTION("but two streams INTO one input index are allowed, because the engine allows them") {
        ui::Connect c = ui::Connect::stream("station", "rx_queue", "rx", 1, "queue", 0);
        apply_revert_equal(m, c);
    }
    SECTION("a statwire with no statistic named") {
        ui::Connect c = ui::Connect::stat_wire("station", "w", "queue", "", "proc", "backlog");
        refused(m, c, EditError::ValueInvalid);
    }
    SECTION("a stream that names a statistic") {
        model::Connection raw;
        raw.name = "w";
        raw.kind = model::ConnKind::Stream;
        raw.src_module = "proc";
        raw.src_index = 7;
        raw.dst_module = "queue";
        raw.dst_index = 7;
        raw.src_stat = "queue size";
        ui::Connect c("station", raw);
        refused(m, c, EditError::ValueInvalid);
    }
    SECTION("a statwire with a non-zero index") {
        model::Connection raw;
        raw.name = "w";
        raw.kind = model::ConnKind::StatWire;
        raw.src_module = "queue";
        raw.dst_module = "proc";
        raw.src_stat = "queue size";
        raw.dst_stat = "backlog";
        raw.src_index = 1;
        ui::Connect c("station", raw);
        refused(m, c, EditError::IndexOutOfRange);
    }
    SECTION("a name already in use") {
        ui::Connect c = ui::Connect::stream("station", "queue_tx", "proc", 3, "queue", 3);
        refused(m, c, EditError::NameInUse);
    }
}

TEST_CASE("a disconnect of something that is not there is refused") {
    model::Model m = sample();
    ui::Disconnect d("station", "nope");
    refused(m, d, EditError::NoSuchObject);
}

// --- moving a module, and arranging a whole node model --------------------------------------
//
// `sim/docs/model-authoring.md` 4a. A module's position is a fact of the model now, so moving
// one is a command with an undo entry, and the editors keep a way to throw an arrangement away
// and get the computed one back.

TEST_CASE("a module is moved and the move is taken back") {
    model::Model m = sample();
    ui::MoveModule move("station", "queue", 120.0, -40.0);
    apply_revert_equal(m, move);
    // Applied again: the position and the flag are both what was asked for.
    REQUIRE(move.apply(m) == EditError::Ok);
    const model::Module* q = module_named(m, "queue");
    REQUIRE(q != nullptr);
    CHECK(q->has_position);
    CHECK(q->x == 120.0);
    CHECK(q->y == -40.0);
    // And the undo gives the layout engine its module back rather than pinning it where the
    // drag began: it was never placed before.
    move.revert(m);
    CHECK_FALSE(module_named(m, "queue")->has_position);
}

TEST_CASE("moving a module that is not there, or to where it already is") {
    model::Model m = sample();
    ui::MoveModule gone("station", "nope", 1.0, 1.0);
    refused(m, gone, EditError::NoSuchObject);
    ui::MoveModule wrong_model("nope", "queue", 1.0, 1.0);
    refused(m, wrong_model, EditError::NoSuchObject);

    ui::MoveModule first("station", "queue", 10.0, 10.0);
    REQUIRE(first.apply(m) == EditError::Ok);
    // A click is a press and a release at one place. `Ok` would cost an undo entry, a discarded
    // redo branch and a modified flag for an edit that changed nothing.
    ui::MoveModule again("station", "queue", 10.0, 10.0);
    refused(m, again, EditError::NothingToDo);
}

TEST_CASE("placing a module for the first time at the coordinates it already carried is an edit") {
    // A module that is not placed still has an x and a y in the file, both zero. Dropping one at
    // (0, 0) is a real edit even though neither coordinate changes, because `has_position` does.
    model::Model m = sample();
    ui::MoveModule move("station", "queue", 0.0, 0.0);
    REQUIRE(move.apply(m) == EditError::Ok);
    CHECK(module_named(m, "queue")->has_position);
}

TEST_CASE("a move refuses a coordinate that is not a position, and clamps an absurd one") {
    model::Model m = sample();
    ui::MoveModule nan("station", "queue", std::numeric_limits<double>::quiet_NaN(), 0.0);
    refused(m, nan, EditError::ValueInvalid);
    ui::MoveModule inf("station", "queue", 0.0, -std::numeric_limits<double>::infinity());
    refused(m, inf, EditError::ValueInvalid);
    // Which is the validator's own rule: such a document is one it complains about.
    ui::MoveModule far("station", "queue", 1e300, -1e300);
    REQUIRE(far.apply(m) == EditError::Ok);
    CHECK(far.x() == ui::kLayoutCoordLimit);
    CHECK(far.y() == -ui::kLayoutCoordLimit);
    CHECK(module_named(m, "queue")->x == ui::kLayoutCoordLimit);
    CHECK(model::validate(m).has_value());  // and the document stays valid
}

TEST_CASE("one drag is one undo entry") {
    ui::Document doc(sample());
    // The first move of the gesture goes through `run`; the rest coalesce.
    REQUIRE(doc.run(std::make_unique<ui::MoveModule>("station", "queue", 10.0, 0.0)) ==
            EditError::Ok);
    for (int i = 2; i <= 40; ++i) {
        REQUIRE(doc.run_coalescing(std::make_unique<ui::MoveModule>(
                    "station", "queue", 10.0 * i, 0.0)) == EditError::Ok);
    }
    const model::Module* q = nullptr;
    for (const model::Module& mod : doc.model().node_models[0].modules) {
        if (mod.name == "queue") q = &mod;
    }
    REQUIRE(q != nullptr);
    CHECK(q->x == 400.0);
    // One entry, whose undo goes back to where the DRAG started - which was "not placed at all".
    REQUIRE(doc.undo());
    CHECK_FALSE(doc.can_undo());
    for (const model::Module& mod : doc.model().node_models[0].modules) {
        if (mod.name == "queue") CHECK_FALSE(mod.has_position);
    }
    CHECK(doc.model() == sample());
    // And redo puts the whole drag back in one step.
    REQUIRE(doc.redo());
    for (const model::Module& mod : doc.model().node_models[0].modules) {
        if (mod.name == "queue") CHECK(mod.x == 400.0);
    }
}

TEST_CASE("a drag of a different module is a different undo entry") {
    ui::Document doc(sample());
    REQUIRE(doc.run(std::make_unique<ui::MoveModule>("station", "queue", 10.0, 0.0)) ==
            EditError::Ok);
    // `absorb` refuses a move of another module, which is how a view is told the gesture ended.
    REQUIRE(doc.run_coalescing(std::make_unique<ui::MoveModule>("station", "tx", 10.0, 0.0)) ==
            EditError::Ok);
    REQUIRE(doc.undo());
    REQUIRE(doc.can_undo());
}

TEST_CASE("arrange replaces every position with the computed one, and one undo brings them back") {
    model::Model m = sample();
    // Three placed by hand, one left alone, so the revert has both states to restore.
    REQUIRE(ui::MoveModule("station", "queue", 1.0, 2.0).apply(m) == EditError::Ok);
    REQUIRE(ui::MoveModule("station", "tx", 3.0, 4.0).apply(m) == EditError::Ok);
    REQUIRE(ui::MoveModule("station", "rx", 5.0, 6.0).apply(m) == EditError::Ok);
    const model::Model before = m;

    ui::ArrangeNodeModel arrange("station");
    REQUIRE(arrange.apply(m) == EditError::Ok);
    CHECK(arrange.modules_arranged() == station(m).modules.size());
    const std::vector<ui::Point> want = ui::computed_module_positions(m, "station");
    REQUIRE(want.size() == station(m).modules.size());
    for (std::size_t i = 0; i < want.size(); ++i) {
        CHECK(station(m).modules[i].has_position);
        CHECK(station(m).modules[i].x == want[i].x);
        CHECK(station(m).modules[i].y == want[i].y);
    }
    // The diagram is then wholly the computed arrangement again - which is what lets a view put
    // the band guides back.
    CHECK(ui::layout_of_node_model(m, "station").placed == want.size());

    arrange.revert(m);
    CHECK(m == before);

    // Asked a second time it has nothing to do.
    ui::ArrangeNodeModel again("station");
    REQUIRE(again.apply(m) == EditError::Ok);
    ui::ArrangeNodeModel third("station");
    refused(m, third, EditError::NothingToDo);

    ui::ArrangeNodeModel nowhere("nope");
    refused(m, nowhere, EditError::NoSuchObject);
}

TEST_CASE("arrange leaves the document valid and the bytes canonical") {
    model::Model m = sample();
    REQUIRE(ui::ArrangeNodeModel("station").apply(m) == EditError::Ok);
    REQUIRE(model::validate(m).has_value());
    const auto a = model::write(m);
    REQUIRE(a.has_value());
    // The same model, arranged a second time from scratch, is the same bytes: the arrangement is
    // a pure function of the model and nothing about it depends on this machine or this run.
    model::Model other = sample();
    REQUIRE(ui::ArrangeNodeModel("station").apply(other) == EditError::Ok);
    CHECK(*model::write(other) == *a);
}
