// Editing a state machine. Every case applies the command, reverts it, and requires the whole
// model to compare equal to what it started as - the state table included, which is the part
// that is easy to get wrong because it is a value tree and not a list of records.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "netlab/model/io.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_commands.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::EditError;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::refused;
using netlab::ui::test::sample;
using netlab::ui::test::sample_fsm;

namespace {

// The sample model with a machine in its first process model.
model::Model with_fsm() {
    model::Model m = sample();
    m.process_models.front().state_table = ui::encode_fsm(sample_fsm());
    return m;
}

process::FsmDef machine(const model::Model& m) {
    const auto def = ui::decode_fsm(m.process_models.front());
    REQUIRE(def.has_value());
    return *def;
}

}  // namespace

TEST_CASE("a state is added and taken back") {
    model::Model m = with_fsm();
    ui::AddState add("src_proc", "wait", false);
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    const process::FsmDef def = machine(m);
    REQUIRE(def.states.size() == 4);
    CHECK(def.states.back().name == "wait");
    CHECK_FALSE(def.states.back().forced);
}

TEST_CASE("a state is refused for a name that is taken, empty or not a name") {
    model::Model m = with_fsm();
    SECTION("taken") {
        ui::AddState add("src_proc", "idle", false);
        refused(m, add, EditError::NameInUse);
    }
    SECTION("empty") {
        ui::AddState add("src_proc", "", false);
        refused(m, add, EditError::NameInvalid);
    }
    SECTION("a process model that is not there") {
        ui::AddState add("nope", "wait", false);
        refused(m, add, EditError::NoSuchObject);
    }
}

TEST_CASE("deleting a state takes its transitions with it and puts them back where they were") {
    model::Model m = with_fsm();
    ui::DeleteState del("src_proc", "send");
    const model::Model before = m;
    REQUIRE(del.apply(m) == EditError::Ok);
    // idle -> send (the SECOND transition of four) and send -> idle (the fourth).
    CHECK(del.transitions_removed() == 2);
    const process::FsmDef def = machine(m);
    REQUIRE(def.states.size() == 2);
    REQUIRE(def.transitions.size() == 2);
    CHECK(def.transitions[0].to == "idle");
    CHECK(def.transitions[1].condition == "default");
    del.revert(m);
    REQUIRE(m == before);
    // The strong form: the positions are back, not merely the entries.
    const process::FsmDef again = machine(m);
    REQUIRE(again.transitions.size() == 4);
    CHECK(again.transitions[1].to == "send");
    CHECK(again.transitions[2].condition == "default");
    CHECK(again.transitions[3].from == "send");
}

TEST_CASE("the state a machine starts in is not deleted out from under it") {
    model::Model m = with_fsm();
    SECTION("the one `initial` names") {
        ui::DeleteState del("src_proc", "init");
        refused(m, del, EditError::InUse);
    }
    SECTION("or the first one, when `initial` names nothing") {
        process::FsmDef def = sample_fsm();
        def.initial.clear();
        m.process_models.front().state_table = ui::encode_fsm(def);
        ui::DeleteState del("src_proc", "init");
        refused(m, del, EditError::InUse);
    }
    SECTION("unless it is the only state left, which leaves an empty machine") {
        process::FsmDef def;
        def.model = "src_proc";
        def.states = {process::StateDef{"only", false, "", "", ""}};
        def.initial = "only";
        m.process_models.front().state_table = ui::encode_fsm(def);
        ui::DeleteState del("src_proc", "only");
        apply_revert_equal(m, del);
        REQUIRE(del.apply(m) == EditError::Ok);
        const process::FsmDef after = machine(m);
        CHECK(after.states.empty());
        CHECK(after.initial.empty());  // not left naming a state that is gone
    }
}

TEST_CASE("a state rename follows into the transitions and into the initial state") {
    model::Model m = with_fsm();
    ui::RenameState ren("src_proc", "idle", "waiting");
    const model::Model before = m;
    REQUIRE(ren.apply(m) == EditError::Ok);
    CHECK(ren.transitions_rewritten() == 5);  // init->idle, idle->send, idle->idle (twice), send->idle
    const process::FsmDef def = machine(m);
    for (const process::TransitionDef& t : def.transitions) {
        CHECK(t.from != "idle");
        CHECK(t.to != "idle");
    }
    ren.revert(m);
    REQUIRE(m == before);

    SECTION("and the initial state follows too") {
        ui::RenameState init("src_proc", "init", "start");
        REQUIRE(init.apply(m) == EditError::Ok);
        CHECK(machine(m).initial == "start");
        init.revert(m);
        REQUIRE(m == before);
    }
}

TEST_CASE("forcing a state, and choosing the one to start in") {
    model::Model m = with_fsm();
    SECTION("forced") {
        ui::SetStateForced set("src_proc", "idle", true);
        apply_revert_equal(m, set);
    }
    SECTION("the initial state has to exist") {
        ui::SetInitialState set("src_proc", "nope");
        refused(m, set, EditError::NoSuchObject);
    }
    SECTION("but may be cleared, which means the first state") {
        ui::SetInitialState set("src_proc", "");
        apply_revert_equal(m, set);
        REQUIRE(set.apply(m) == EditError::Ok);
        CHECK(machine(m).initial.empty());
    }
    SECTION("and setting it to another state is one command") {
        ui::SetInitialState set("src_proc", "send");
        apply_revert_equal(m, set);
    }
}

TEST_CASE("a transition is added at the end, because the end is evaluated last") {
    model::Model m = with_fsm();
    ui::AddTransition add("src_proc", "send", "init", "restart");
    apply_revert_equal(m, add);
    REQUIRE(add.apply(m) == EditError::Ok);
    const process::FsmDef def = machine(m);
    REQUIRE(def.transitions.size() == 5);
    CHECK(def.transitions.back().from == "send");
    CHECK(def.transitions.back().condition == "restart");
}

TEST_CASE("a transition needs two states that are there, and one default per state") {
    model::Model m = with_fsm();
    SECTION("an unknown source") {
        ui::AddTransition add("src_proc", "nope", "idle", "");
        refused(m, add, EditError::NoSuchObject);
    }
    SECTION("an unknown destination") {
        ui::AddTransition add("src_proc", "idle", "nope", "");
        refused(m, add, EditError::NoSuchObject);
    }
    SECTION("a second default out of the same state") {
        // `idle` already has one, and `FsmEngine::compile` refuses a machine with two.
        ui::AddTransition add("src_proc", "idle", "init", "default");
        refused(m, add, EditError::DuplicateDefault);
    }
    SECTION("but a default out of a state that has none is fine") {
        ui::AddTransition add("src_proc", "send", "init", "default");
        apply_revert_equal(m, add);
    }
}

TEST_CASE("a condition is text, not an identifier") {
    // The specification's note about the code path: once a user types these they will not be C++
    // identifiers, and nothing in this layer may assume they are.
    model::Model m = with_fsm();
    ui::SetTransitionCondition set("src_proc", 0, "a packet has arrived (and the queue is empty)");
    apply_revert_equal(m, set);
    REQUIRE(set.apply(m) == EditError::Ok);
    CHECK(machine(m).transitions[0].condition ==
          "a packet has arrived (and the queue is empty)");
}

TEST_CASE("setting a condition to default is refused when the state already has one") {
    model::Model m = with_fsm();
    SECTION("the second one out of idle") {
        ui::SetTransitionCondition set("src_proc", 1, "default");  // idle -> send
        refused(m, set, EditError::DuplicateDefault);
    }
    SECTION("but setting the one that IS the default to default again is not a conflict") {
        ui::SetTransitionCondition set("src_proc", 2, "default");  // idle -> idle, already default
        REQUIRE(set.apply(m) == EditError::Ok);
    }
    SECTION("and an index past the end is refused") {
        ui::SetTransitionCondition set("src_proc", 9, "x");
        refused(m, set, EditError::IndexOutOfRange);
    }
}

TEST_CASE("an executive is set on a transition") {
    model::Model m = with_fsm();
    ui::SetTransitionExecutive set("src_proc", 3, "log it");
    apply_revert_equal(m, set);
}

TEST_CASE("a transition is deleted by position") {
    model::Model m = with_fsm();
    SECTION("the middle one") {
        ui::DeleteTransition del("src_proc", 1);
        apply_revert_equal(m, del);
        REQUIRE(del.apply(m) == EditError::Ok);
        const process::FsmDef def = machine(m);
        REQUIRE(def.transitions.size() == 3);
        CHECK(def.transitions[1].condition == "default");
    }
    SECTION("past the end") {
        ui::DeleteTransition del("src_proc", 4);
        refused(m, del, EditError::IndexOutOfRange);
    }
}

TEST_CASE("reordering a transition changes the evaluation order and is its own inverse") {
    model::Model m = with_fsm();
    // Out of `idle` the conditional transition is evaluated before the default one. Moving the
    // default in front of it is exactly the bug a user cannot see without the order on screen:
    // the conditional one would never fire.
    ui::ReorderTransition move("src_proc", 2, 1);
    const model::Model before = m;
    REQUIRE(move.apply(m) == EditError::Ok);
    const process::FsmDef def = machine(m);
    REQUIRE(def.transitions.size() == 4);
    CHECK(def.transitions[1].condition == "default");
    CHECK(def.transitions[2].condition == "packet_ready");
    move.revert(m);
    REQUIRE(m == before);

    SECTION("moving it back by hand restores the order too") {
        ui::ReorderTransition there("src_proc", 2, 1);
        ui::ReorderTransition back("src_proc", 1, 2);
        REQUIRE(there.apply(m) == EditError::Ok);
        REQUIRE(back.apply(m) == EditError::Ok);
        REQUIRE(m == before);
    }
    SECTION("an index past the end is refused") {
        ui::ReorderTransition bad("src_proc", 0, 4);
        refused(m, bad, EditError::IndexOutOfRange);
    }
}

TEST_CASE("a state table this build cannot read refuses the edit and says why") {
    model::Model m = with_fsm();
    // A table from a later version of the encoding: the edit must not go ahead and must not
    // silently rewrite it.
    model::Value table = ui::encode_fsm(sample_fsm());
    for (model::NamedValue& nv : table.fields) {
        if (nv.name == "fsm_version") nv.value = model::Value::integer(99);
    }
    m.process_models.front().state_table = table;
    ui::AddState add("src_proc", "wait", false);
    refused(m, add, EditError::ValueInvalid);
    CHECK(add.codec_error().path == "fsm_version");
}

TEST_CASE("an edited machine is still a model the loader accepts") {
    model::Model m = with_fsm();
    ui::AddState add("src_proc", "wait", false);
    REQUIRE(add.apply(m) == EditError::Ok);
    ui::AddTransition link("src_proc", "idle", "wait", "stop_requested");
    REQUIRE(link.apply(m) == EditError::Ok);
    const auto ok = model::validate(m);
    CHECKED_IF(!ok.has_value()) { FAIL(ok.error().to_string()); }
    REQUIRE(ok.has_value());
    const auto bytes = model::write(m);
    REQUIRE(bytes.has_value());
    const auto loaded = model::load(*bytes);
    REQUIRE(loaded.has_value());
    const auto def = ui::decode_fsm(loaded->process_models.front());
    REQUIRE(def.has_value());
    CHECK(def->states.size() == 4);
    CHECK(def->transitions.size() == 5);
}
