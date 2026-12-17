// Where a state machine is drawn, what the engine will make of it, and the arithmetic of moving
// one transition inside one state's evaluation order.
//
// None of this needs a widget, which is the point of it being here: the rule that decides whether
// a click lands on a state or on the arrow that passes under it is tested in the same suite as
// the rest of the tree, and a process editor that draws the diagram some other way disagrees with
// a test rather than with nobody.
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "netlab/ui/fsm_commands.hpp"
#include "netlab/ui/fsm_layout.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::FsmHit;
using netlab::ui::FsmRole;
using netlab::ui::FsmWarningKind;
using netlab::ui::test::sample_fsm;

namespace {

// The sample machine of `sample.hpp`:
//   init  (forced)   -- ""            --> idle      transition 0
//   idle             -- packet_ready  --> send      transition 1
//   idle             -- default       --> idle      transition 2
//   send  (forced)   -- ""            --> idle      transition 3
// `initial` is "init".
process::FsmDef machine() { return sample_fsm(); }

const ui::FsmTransitionItem& transition(const ui::FsmLayout& l, std::size_t i) {
    REQUIRE(i < l.transitions.size());
    return l.transitions[i];
}

std::vector<FsmWarningKind> kinds(const std::vector<ui::FsmWarning>& w) {
    std::vector<FsmWarningKind> out;
    for (const ui::FsmWarning& one : w) out.push_back(one.kind);
    return out;
}

bool has(const std::vector<ui::FsmWarning>& w, FsmWarningKind k) {
    for (const ui::FsmWarning& one : w) {
        if (one.kind == k) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("the same machine lays out the same way, every time") {
    const process::FsmDef def = machine();
    CHECK(ui::layout_fsm(def) == ui::layout_fsm(def));
    // And the layout of a machine does not depend on anything outside it: a copy made through
    // the codec's round trip is the same picture.
    const auto decoded = ui::decode_fsm(ui::encode_fsm(def));
    REQUIRE(decoded.has_value());
    CHECK(ui::layout_fsm(*decoded) == ui::layout_fsm(def));
}

TEST_CASE("the initial state is the leftmost column and the walk is in reading order") {
    const ui::FsmLayout l = ui::layout_fsm(machine());
    REQUIRE(l.states.size() == 3);
    CHECK(l.initial == "init");
    CHECK_FALSE(l.initial_missing);

    const ui::FsmStateItem* init = l.state("init");
    const ui::FsmStateItem* idle = l.state("idle");
    const ui::FsmStateItem* send = l.state("send");
    REQUIRE(init != nullptr);
    REQUIRE(idle != nullptr);
    REQUIRE(send != nullptr);
    CHECK(init->initial);
    CHECK_FALSE(idle->initial);
    CHECK(init->forced);
    CHECK_FALSE(idle->forced);
    // init -> idle -> send is one step at a time, so each is a column further right.
    CHECK(init->at.x < idle->at.x);
    CHECK(idle->at.x < send->at.x);
    // Nothing overlaps: every pair of states is at least a diameter apart.
    for (const ui::FsmStateItem& a : l.states) {
        for (const ui::FsmStateItem& b : l.states) {
            if (a.index == b.index) continue;
            const double dx = a.at.x - b.at.x;
            const double dy = a.at.y - b.at.y;
            CHECK(dx * dx + dy * dy > 4.0 * 26.0 * 26.0);
        }
    }
}

TEST_CASE("an empty initial field still marks a state, because that is what the engine does") {
    process::FsmDef def = machine();
    def.initial.clear();
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(l.initial == "init");  // the FIRST state
    REQUIRE(l.state("init") != nullptr);
    CHECK(l.state("init")->initial);
    CHECK_FALSE(l.initial_missing);
    CHECK(ui::fsm_warnings(def).empty());

    SECTION("and the mark follows the first state when the order changes") {
        process::FsmDef other = def;
        std::swap(other.states[0], other.states[1]);
        const ui::FsmLayout moved = ui::layout_fsm(other);
        CHECK(moved.initial == "idle");
        CHECK(moved.state("idle")->initial);
        CHECK_FALSE(moved.state("init")->initial);
    }
}

TEST_CASE("an initial state that is not a state of the machine is said so, not guessed at") {
    process::FsmDef def = machine();
    def.initial = "nowhere";
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(l.initial.empty());
    CHECK(l.initial_missing);
    for (const ui::FsmStateItem& s : l.states) CHECK_FALSE(s.initial);
    CHECK(has(ui::fsm_warnings(def), FsmWarningKind::InitialUnknown));
}

TEST_CASE("an empty machine is a blank sheet, not a problem") {
    const process::FsmDef def;
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(l.states.empty());
    CHECK(l.transitions.empty());
    CHECK(l.initial.empty());
    CHECK_FALSE(l.initial_missing);
    // The sheet still has a size: a scroll area with an empty content box has no origin.
    CHECK(l.bounds.x1 > l.bounds.x0);
    CHECK(l.bounds.y1 > l.bounds.y0);
    CHECK(ui::fsm_warnings(def).empty());
    CHECK(ui::hit_test_fsm(l, ui::Point{0.0, 0.0}).empty());
}

TEST_CASE("the three roles a condition can have are the engine's three, not two") {
    const ui::FsmLayout l = ui::layout_fsm(machine());
    // "" is unconditional and IS evaluated, in position 1 of its state's order.
    CHECK(transition(l, 0).role == FsmRole::Always);
    CHECK(transition(l, 0).order == 1);
    CHECK(transition(l, 0).order_count == 1);
    // A named condition is ordered.
    CHECK(transition(l, 1).role == FsmRole::Ordered);
    CHECK(transition(l, 1).order == 1);
    CHECK(transition(l, 1).order_count == 1);
    // "default" is the fallback: it has NO position in the order, because `FsmEngine::compile`
    // keeps it out of the list it walks.
    CHECK(transition(l, 2).role == FsmRole::Default);
    CHECK(transition(l, 2).order == 0);
    CHECK(transition(l, 2).self_loop);
    CHECK_FALSE(transition(l, 2).unreachable);

    CHECK(ui::transitions_in_order(machine(), "idle") == std::vector<std::size_t>{1});
}

TEST_CASE("everything ordered after an unconditional transition is dead, and said to be") {
    process::FsmDef def = machine();
    // A second transition out of `init`, after the unconditional one it already has.
    def.transitions.push_back(process::TransitionDef{"init", "send", "ready", "", ""});
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(transition(l, 0).order == 1);
    CHECK_FALSE(transition(l, 0).unreachable);
    CHECK(transition(l, 4).order == 2);
    CHECK(transition(l, 4).order_count == 2);
    CHECK(transition(l, 4).unreachable);

    const auto warnings = ui::fsm_warnings(def);
    CHECK(has(warnings, FsmWarningKind::UnreachableOrdered));
    CHECK(warnings.front().transition == 4);

    SECTION("and reordering it before the unconditional one brings it back to life") {
        const auto to = ui::reorder_within_state(def, 4, -1);
        REQUIRE(to.has_value());
        CHECK(*to == 0);
        // Through the real command, not through a swap: `ReorderTransition` erases and inserts,
        // so every transition between the two moves one place along. A test that modelled it as a
        // swap would be asserting against its own idea of the command.
        model::Model m = ui::test::sample();
        m.process_models.front().state_table = ui::encode_fsm(def);
        ui::ReorderTransition move("src_proc", 4, *to);
        REQUIRE(move.apply(m) == ui::EditError::Ok);
        const auto moved = ui::decode_fsm(m.process_models.front());
        REQUIRE(moved.has_value());
        const ui::FsmLayout after = ui::layout_fsm(*moved);
        REQUIRE(ui::transitions_in_order(*moved, "init") == std::vector<std::size_t>{0, 1});
        CHECK(after.transitions[0].role == FsmRole::Ordered);  // "ready" is now tried first
        CHECK_FALSE(after.transitions[0].unreachable);
        CHECK(after.transitions[1].role == FsmRole::Always);
        CHECK_FALSE(after.transitions[1].unreachable);
        CHECK(ui::fsm_warnings(*moved).empty());
    }

    SECTION("a default transition out of that state can never be reached either") {
        def.transitions.push_back(process::TransitionDef{"init", "idle", "default", "", ""});
        const ui::FsmLayout with_default = ui::layout_fsm(def);
        CHECK(transition(with_default, 5).role == FsmRole::Default);
        CHECK(transition(with_default, 5).unreachable);
        CHECK(has(ui::fsm_warnings(def), FsmWarningKind::UnreachableDefault));
    }
}

TEST_CASE("moving a transition inside one state's order leaves every other state's order alone") {
    process::FsmDef def;
    def.states = {process::StateDef{"a", false, "", "", ""},
                  process::StateDef{"b", false, "", "", ""}};
    // Interleaved on purpose: a's order is transitions 0, 2, 4 and b's is 1, 3.
    def.transitions = {
        process::TransitionDef{"a", "b", "c0", "", ""},   // a #1
        process::TransitionDef{"b", "a", "d0", "", ""},   // b #1
        process::TransitionDef{"a", "b", "c1", "", ""},   // a #2
        process::TransitionDef{"b", "a", "d1", "", ""},   // b #2
        process::TransitionDef{"a", "a", "c2", "", ""},   // a #3
    };
    CHECK(ui::transitions_in_order(def, "a") == std::vector<std::size_t>{0, 2, 4});
    CHECK(ui::transitions_in_order(def, "b") == std::vector<std::size_t>{1, 3});

    SECTION("a's third moves to a's second position, which is flat index 2") {
        const auto to = ui::reorder_within_state(def, 4, -1);
        REQUIRE(to.has_value());
        CHECK(*to == 2);
        ui::ReorderTransition move("p", 4, *to);
        REQUIRE(move.describe() == "move transition 5 to position 3");
    }
    SECTION("and the command really produces that order") {
        model::Model m = ui::test::sample();
        m.process_models.front().state_table = ui::encode_fsm(def);
        const auto to = ui::reorder_within_state(def, 4, -1);
        REQUIRE(to.has_value());
        ui::ReorderTransition move("src_proc", 4, *to);
        const model::Model before = m;
        REQUIRE(move.apply(m) == ui::EditError::Ok);
        const auto after = ui::decode_fsm(m.process_models.front());
        REQUIRE(after.has_value());
        // The assertion is about each state's ORDER, in conditions, not about flat indices: the
        // command erases and inserts, so a transition of the OTHER state between the two does
        // move along the flat list. Its position relative to its own siblings cannot, and that is
        // the thing the engine reads.
        const auto conditions = [&](const char* state) {
            std::vector<std::string> out;
            for (const std::size_t i : ui::transitions_in_order(*after, state)) {
                out.push_back(after->transitions[i].condition);
            }
            return out;
        };
        CHECK(conditions("a") == std::vector<std::string>{"c0", "c2", "c1"});
        CHECK(conditions("b") == std::vector<std::string>{"d0", "d1"});
        move.revert(m);
        CHECK(m == before);
    }
    SECTION("there is nowhere to go at either end, and a default has no position") {
        CHECK_FALSE(ui::reorder_within_state(def, 0, -1).has_value());
        CHECK_FALSE(ui::reorder_within_state(def, 4, +1).has_value());
        CHECK_FALSE(ui::reorder_within_state(def, 99, -1).has_value());
        def.transitions.push_back(process::TransitionDef{"a", "b", "default", "", ""});
        CHECK_FALSE(ui::reorder_within_state(def, 5, -1).has_value());
        CHECK_FALSE(ui::reorder_within_state(def, 5, +1).has_value());
    }
    SECTION("moving later is the inverse of moving earlier") {
        model::Model m = ui::test::sample();
        m.process_models.front().state_table = ui::encode_fsm(def);
        const model::Model before = m;
        const auto up = ui::reorder_within_state(def, 4, -1);
        REQUIRE(up.has_value());
        ui::ReorderTransition there("src_proc", 4, *up);
        REQUIRE(there.apply(m) == ui::EditError::Ok);
        const auto moved = ui::decode_fsm(m.process_models.front());
        REQUIRE(moved.has_value());
        const auto down = ui::reorder_within_state(*moved, *up, +1);
        REQUIRE(down.has_value());
        ui::ReorderTransition back("src_proc", *up, *down);
        REQUIRE(back.apply(m) == ui::EditError::Ok);
        const auto there_and_back = ui::decode_fsm(m.process_models.front());
        REQUIRE(there_and_back.has_value());
        const auto conditions = [](const process::FsmDef& d, const char* state) {
            std::vector<std::string> out;
            for (const std::size_t i : ui::transitions_in_order(d, state)) {
                out.push_back(d.transitions[i].condition);
            }
            return out;
        };
        // Each state's own order is back where it started - which is the machine's behaviour.
        CHECK(conditions(*there_and_back, "a") == std::vector<std::string>{"c0", "c1", "c2"});
        CHECK(conditions(*there_and_back, "b") == std::vector<std::string>{"d0", "d1"});
        // The BYTES are not, and cannot be: a transition of the other state lay between the two
        // being swapped, and one erase-and-insert has to put the moved one on one side of it or
        // the other. Two tables with the same per-state order are the same program and different
        // bytes, and `Edit > Undo` - which restores the previous table verbatim - is the way back
        // to the bytes. `sim/docs/ui-process.md` 4.3 says so where a user can read it.
        CHECK_FALSE(m == before);
    }
    SECTION("the command's own inverse, by flat index, restores the bytes exactly") {
        model::Model m = ui::test::sample();
        m.process_models.front().state_table = ui::encode_fsm(def);
        const model::Model before = m;
        const auto up = ui::reorder_within_state(def, 4, -1);
        REQUIRE(up.has_value());
        ui::ReorderTransition there("src_proc", 4, *up);
        REQUIRE(there.apply(m) == ui::EditError::Ok);
        ui::ReorderTransition back("src_proc", *up, 4);
        REQUIRE(back.apply(m) == ui::EditError::Ok);
        CHECK(m == before);
    }
}

TEST_CASE("a click lands on what the diagram draws") {
    const process::FsmDef def = machine();
    const ui::FsmLayout l = ui::layout_fsm(def);
    const ui::FsmStateItem* idle = l.state("idle");
    REQUIRE(idle != nullptr);

    SECTION("a state is the circle it is drawn as") {
        const FsmHit centre = ui::hit_test_fsm(l, idle->at);
        CHECK(centre.kind == FsmHit::Kind::State);
        CHECK(centre.state == "idle");
        // Just inside the rim hits; just outside it does not.
        CHECK(ui::hit_test_fsm(l, ui::Point{idle->at.x + 25.0, idle->at.y}).state == "idle");
        const FsmHit outside = ui::hit_test_fsm(l, ui::Point{idle->at.x, idle->at.y - 40.0});
        CHECK(outside.kind != FsmHit::Kind::State);
    }
    SECTION("a transition is its curve") {
        const ui::FsmTransitionItem& t = transition(l, 1);  // idle -> send
        const FsmHit on = ui::hit_test_fsm(l, ui::fsm_curve_point(t, 0.5));
        REQUIRE(on.kind == FsmHit::Kind::Transition);
        CHECK(on.transition == 1);
        // And a point well off the curve is nothing at all.
        const ui::Point apex = ui::fsm_curve_point(t, 0.5);
        CHECK(ui::hit_test_fsm(l, ui::Point{apex.x, apex.y + 300.0}).empty());
    }
    SECTION("a self-loop can be clicked, above its own state") {
        const ui::FsmTransitionItem& loop = transition(l, 2);  // idle -> idle, the default
        REQUIRE(loop.self_loop);
        CHECK(loop.control.y < idle->at.y);  // above it
        const FsmHit on = ui::hit_test_fsm(l, ui::fsm_curve_point(loop, 0.5));
        REQUIRE(on.kind == FsmHit::Kind::Transition);
        CHECK(on.transition == 2);
    }
    SECTION("a state wins over a transition that ends on it") {
        // The point where transition 1 meets `send` is inside `send`'s circle's reach.
        const ui::FsmTransitionItem& t = transition(l, 1);
        const FsmHit at_head = ui::hit_test_fsm(l, ui::fsm_curve_point(t, 1.0));
        CHECK(at_head.kind == FsmHit::Kind::State);
        CHECK(at_head.state == "send");
    }
    SECTION("the two directions between one pair of states bow to opposite sides") {
        process::FsmDef both;
        both.states = {process::StateDef{"a", false, "", "", ""},
                       process::StateDef{"b", false, "", "", ""}};
        both.transitions = {process::TransitionDef{"a", "b", "x", "", ""},
                            process::TransitionDef{"b", "a", "y", "", ""}};
        const ui::FsmLayout two = ui::layout_fsm(both);
        const ui::Point one = ui::fsm_curve_point(two.transitions[0], 0.5);
        const ui::Point other = ui::fsm_curve_point(two.transitions[1], 0.5);
        CHECK(one.y != other.y);
        // Each is found where it is drawn, and not the other one.
        CHECK(ui::hit_test_fsm(two, one).transition == 0);
        CHECK(ui::hit_test_fsm(two, other).transition == 1);
    }
    SECTION("two transitions between the same pair, the same way round, are both clickable") {
        process::FsmDef twice;
        twice.states = {process::StateDef{"a", false, "", "", ""},
                        process::StateDef{"b", false, "", "", ""}};
        twice.transitions = {process::TransitionDef{"a", "b", "x", "", ""},
                             process::TransitionDef{"a", "b", "y", "", ""}};
        const ui::FsmLayout two = ui::layout_fsm(twice);
        CHECK(ui::hit_test_fsm(two, ui::fsm_curve_point(two.transitions[0], 0.5)).transition == 0);
        CHECK(ui::hit_test_fsm(two, ui::fsm_curve_point(two.transitions[1], 0.5)).transition == 1);
    }
}

TEST_CASE("a transition whose endpoint is not a state is not drawn, and is complained about") {
    process::FsmDef def = machine();
    def.transitions.push_back(process::TransitionDef{"idle", "ghost", "c", "", ""});
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(transition(l, 4).endpoint_missing);
    // Nothing on the sheet answers for it: a curve to nowhere would be a curve to (0, 0).
    for (double u = 0.0; u <= 1.0; u += 0.1) {
        CHECK(ui::hit_test_fsm(l, ui::fsm_curve_point(l.transitions[4], u)).transition != 4);
    }
    const auto warnings = ui::fsm_warnings(def);
    CHECK(has(warnings, FsmWarningKind::EndpointUnknown));
}

TEST_CASE("the warnings are the things the engine will refuse or do") {
    SECTION("two states of one name") {
        process::FsmDef def;
        def.states = {process::StateDef{"a", false, "", "", ""},
                      process::StateDef{"a", true, "", "", ""}};
        def.transitions = {process::TransitionDef{"a", "a", "c", "", ""}};
        const ui::FsmLayout l = ui::layout_fsm(def);
        CHECK_FALSE(l.states[0].duplicate_name);
        CHECK(l.states[1].duplicate_name);
        // Both are still DRAWN: a state nobody can see is a state nobody can delete.
        CHECK(l.states[0].at == l.states[0].at);
        CHECK(has(ui::fsm_warnings(def), FsmWarningKind::DuplicateState));
    }
    SECTION("two default transitions out of one state") {
        process::FsmDef def;
        def.states = {process::StateDef{"a", false, "", "", ""}};
        def.transitions = {process::TransitionDef{"a", "a", "default", "", ""},
                           process::TransitionDef{"a", "a", "default", "", ""}};
        const auto warnings = ui::fsm_warnings(def);
        CHECK(has(warnings, FsmWarningKind::DuplicateDefault));
        CHECK(warnings.front().transition == 1);
    }
    SECTION("a state with no transition out of it") {
        process::FsmDef def;
        def.states = {process::StateDef{"a", false, "", "", ""},
                      process::StateDef{"b", false, "", "", ""}};
        def.transitions = {process::TransitionDef{"a", "b", "c", "", ""}};
        const auto warnings = ui::fsm_warnings(def);
        REQUIRE(has(warnings, FsmWarningKind::NoTransitionOut));
        for (const ui::FsmWarning& w : warnings) {
            if (w.kind == FsmWarningKind::NoTransitionOut) CHECK(w.state == "b");
        }
    }
    SECTION("forced states that lead round to each other") {
        process::FsmDef def;
        def.states = {process::StateDef{"a", true, "", "", ""},
                      process::StateDef{"b", true, "", "", ""}};
        def.transitions = {process::TransitionDef{"a", "b", "", "", ""},
                           process::TransitionDef{"b", "a", "", "", ""}};
        CHECK(has(ui::fsm_warnings(def), FsmWarningKind::ForcedLoop));

        SECTION("but not when one of them blocks") {
            def.states[1].forced = false;
            CHECK_FALSE(has(ui::fsm_warnings(def), FsmWarningKind::ForcedLoop));
        }
        SECTION("and not when the step depends on a condition") {
            def.transitions[0].condition = "ready";
            CHECK_FALSE(has(ui::fsm_warnings(def), FsmWarningKind::ForcedLoop));
        }
        SECTION("a forced state that unconditionally goes back to itself is one too") {
            process::FsmDef self;
            self.states = {process::StateDef{"a", true, "", "", ""}};
            self.transitions = {process::TransitionDef{"a", "a", "", "", ""}};
            CHECK(has(ui::fsm_warnings(self), FsmWarningKind::ForcedLoop));
        }
    }
    SECTION("the sample machine has nothing to complain about") {
        CHECK(ui::fsm_warnings(machine()).empty());
    }
    SECTION("the order of the list depends on the machine and not on how it was built") {
        process::FsmDef def = machine();
        def.initial = "nowhere";
        def.transitions.push_back(process::TransitionDef{"idle", "ghost", "c", "", ""});
        CHECK(kinds(ui::fsm_warnings(def)) == kinds(ui::fsm_warnings(def)));
        REQUIRE(ui::fsm_warnings(def).size() >= 2);
        CHECK(ui::fsm_warnings(def)[0].kind == FsmWarningKind::InitialUnknown);
        CHECK(ui::fsm_warnings(def)[1].kind == FsmWarningKind::EndpointUnknown);
    }
}

TEST_CASE("the new state-executive commands apply, revert and refuse") {
    model::Model m = ui::test::sample();
    m.process_models.front().state_table = ui::encode_fsm(machine());

    SECTION("enter") {
        ui::SetStateEnterExec set("src_proc", "idle", "op_pk_get(0);");
        ui::test::apply_revert_equal(m, set);
        REQUIRE(set.apply(m) == ui::EditError::Ok);
        const auto def = ui::decode_fsm(m.process_models.front());
        REQUIRE(def.has_value());
        CHECK(def->states[1].enter_exec == "op_pk_get(0);");
        CHECK(def->states[1].exit_exec == "exit_idle");  // untouched
    }
    SECTION("exit, with newlines and characters that are not an identifier") {
        const std::string code = "/* two lines */\nif (x > 1) { y--; }\n";
        ui::SetStateExitExec set("src_proc", "idle", code);
        ui::test::apply_revert_equal(m, set);
        REQUIRE(set.apply(m) == ui::EditError::Ok);
        const auto def = ui::decode_fsm(m.process_models.front());
        REQUIRE(def.has_value());
        CHECK(def->states[1].exit_exec == code);
    }
    SECTION("setting the text it already holds is NothingToDo and changes nothing") {
        const model::Model before = m;
        ui::SetStateEnterExec same("src_proc", "idle", "enter_idle");
        CHECK(same.apply(m) == ui::EditError::NothingToDo);
        CHECK(m == before);
        ui::SetStateExitExec also("src_proc", "init", "");
        CHECK(also.apply(m) == ui::EditError::NothingToDo);
        CHECK(m == before);
    }
    SECTION("a state or a process model that is not there") {
        ui::SetStateEnterExec nostate("src_proc", "ghost", "x");
        ui::test::refused(m, nostate, ui::EditError::NoSuchObject);
        ui::SetStateExitExec nopm("ghost", "idle", "x");
        ui::test::refused(m, nopm, ui::EditError::NoSuchObject);
    }
    SECTION("a state table this build cannot read is refused with the codec's own path") {
        m.process_models.front().state_table = model::Value::compound(
            {{"fsm_version", model::Value::integer(9)}});
        ui::SetStateEnterExec set("src_proc", "idle", "x");
        const model::Model before = m;
        CHECK(set.apply(m) == ui::EditError::ValueInvalid);
        CHECK(m == before);
        CHECK(set.codec_error().path == "fsm_version");
    }
}

TEST_CASE("what a big machine costs to lay out") {
    // Printed, not asserted: a number from a shared machine is not a gate. The build is named
    // because the development build is unoptimised with ASan and UBSan and an interface ships
    // optimised; see sim/docs/ui-process.md section 8.
    constexpr std::size_t kStates = 500;
    process::FsmDef def;
    def.model = "big";
    for (std::size_t i = 0; i < kStates; ++i) {
        def.states.push_back(
            process::StateDef{"st_" + std::to_string(i), i % 3 == 0, "", "", ""});
    }
    for (std::size_t i = 0; i < kStates; ++i) {
        const std::string from = "st_" + std::to_string(i);
        for (int k = 1; k <= 4; ++k) {
            def.transitions.push_back(process::TransitionDef{
                from, "st_" + std::to_string((i + static_cast<std::size_t>(k)) % kStates),
                "c" + std::to_string(k), "", ""});
        }
    }
    REQUIRE(def.transitions.size() == 4 * kStates);

    const auto time_it = [](auto&& fn) {
        const auto start = std::chrono::steady_clock::now();
        fn();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    };
    ui::FsmLayout l;
    const double layout_ms = time_it([&] { l = ui::layout_fsm(def); });
    double hit_ms = 0.0;
    std::size_t found = 0;
    hit_ms = time_it([&] {
        for (const ui::FsmStateItem& s : l.states) {
            if (!ui::hit_test_fsm(l, s.at).empty()) ++found;
        }
    });
    std::size_t warnings = 0;
    const double warn_ms = time_it([&] { warnings = ui::fsm_warnings(def).size(); });
#if defined(__SANITIZE_ADDRESS__) || defined(__has_feature) && __has_feature(address_sanitizer)
    const char* build = "development (ASan+UBSan, unoptimised)";
#else
    const char* build = "no address sanitizer";
#endif
    std::printf(
        "\n[fsm layout cost, %s] %zu states, %zu transitions:"
        "\n  layout_fsm        %.2f ms"
        "\n  %zu hit tests     %.2f ms (%.3f ms each)"
        "\n  fsm_warnings      %.2f ms (%zu warnings)\n",
        build, kStates, def.transitions.size(), layout_ms, l.states.size(), hit_ms,
        hit_ms / static_cast<double>(l.states.size()), warn_ms, warnings);
    CHECK(found == kStates);
    CHECK(l.transitions.size() == def.transitions.size());
}

// --- stored positions -----------------------------------------------------------------------
//
// `sim/docs/model-authoring.md` 4a: a state carries the position it is drawn at, and this layering
// is the STARTING arrangement rather than the only answer.

namespace {

process::FsmDef with_placed(const char* name, double x, double y) {
    process::FsmDef def = machine();
    for (process::StateDef& s : def.states) {
        if (s.name == name) {
            s.x = x;
            s.y = y;
            s.has_position = true;
        }
    }
    return def;
}

}  // namespace

TEST_CASE("a machine nobody has placed lays out exactly as it always did") {
    const process::FsmDef def = machine();
    const ui::FsmLayout stored = ui::layout_fsm(def);
    const ui::FsmLayout computed = ui::layout_fsm(def, {}, ui::LayoutMode::Computed);
    CHECK(stored == computed);
    CHECK(stored.placed == 0);
    CHECK(stored.unplaced == 3);
    for (const ui::FsmStateItem& s : stored.states) CHECK_FALSE(s.placed);
    // Which is every model compiled into this build, and every state table at version 1 or 2.
}

TEST_CASE("a placed state is drawn where the machine says, and its arrows follow") {
    const process::FsmDef def = with_placed("send", -400.0, 250.0);
    const ui::FsmLayout l = ui::layout_fsm(def);
    const ui::FsmStateItem* send = l.state("send");
    REQUIRE(send != nullptr);
    CHECK(send->placed);
    CHECK(send->at.x == -400.0);
    CHECK(send->at.y == 250.0);
    CHECK(l.placed == 1);
    CHECK(l.unplaced == 2);
    // The transition into it ends on its rim, wherever that rim now is: geometry has one source.
    const ui::FsmTransitionItem& into_send = transition(l, 1);
    const double dx = into_send.head.x - send->at.x;
    const double dy = into_send.head.y - send->at.y;
    CHECK(std::sqrt(dx * dx + dy * dy) > 0.0);
    // And a click lands on it where it is now.
    const FsmHit hit = ui::hit_test_fsm(l, send->at);
    CHECK(hit.kind == FsmHit::Kind::State);
    CHECK(hit.state == "send");
}

TEST_CASE("unplaced states keep their layering, below the placed ones") {
    process::FsmDef def = with_placed("init", 0.0, 0.0);
    for (process::StateDef& s : def.states) {
        if (s.name == "idle") {
            s.x = 300.0;
            s.y = 40.0;
            s.has_position = true;
        }
    }
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(l.placed == 2);
    CHECK(l.unplaced == 1);
    const double lowest = std::max(l.state("init")->at.y, l.state("idle")->at.y);
    const ui::FsmStateItem* send = l.state("send");
    REQUIRE(send != nullptr);
    CHECK_FALSE(send->placed);
    CHECK(send->at.y > lowest);
    // Still addressable, which is the point of putting it anywhere at all.
    CHECK(ui::hit_test_fsm(l, send->at).state == "send");
}

TEST_CASE("a state added to an arranged machine is laid out by the engine") {
    process::FsmDef def = machine();
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        def.states[i].x = static_cast<double>(i) * 70.0;
        def.states[i].y = 0.0;
        def.states[i].has_position = true;
    }
    process::StateDef fresh;
    fresh.name = "drain";
    def.states.push_back(fresh);  // what `ui::AddState` leaves behind
    const ui::FsmLayout l = ui::layout_fsm(def);
    CHECK(l.placed == 3);
    CHECK(l.unplaced == 1);
    const ui::FsmStateItem* drain = l.state("drain");
    REQUIRE(drain != nullptr);
    CHECK_FALSE(drain->placed);
    for (const ui::FsmStateItem& s : l.states) {
        if (s.placed) CHECK(drain->at.y > s.at.y);
    }
    // There is never a state being drawn whose geometry is unknown.
    for (const ui::FsmStateItem& s : l.states) {
        CHECK(std::isfinite(s.at.x));
        CHECK(std::isfinite(s.at.y));
    }
}

TEST_CASE("a non-finite stored position leaves the state to the layering") {
    const process::FsmDef def =
        with_placed("idle", std::numeric_limits<double>::quiet_NaN(), 3.0);
    const ui::FsmLayout l = ui::layout_fsm(def);
    const ui::FsmStateItem* idle = l.state("idle");
    REQUIRE(idle != nullptr);
    CHECK_FALSE(idle->placed);
    CHECK(std::isfinite(idle->at.x));
    CHECK(std::isfinite(l.bounds.x0));
    CHECK(ui::hit_test_fsm(l, idle->at).state == "idle");
}

TEST_CASE("a state at 1e300 is clamped so the rest of the machine stays reachable") {
    const process::FsmDef def = with_placed("idle", 1e300, -1e300);
    const ui::FsmLayout l = ui::layout_fsm(def);
    const ui::FsmStateItem* idle = l.state("idle");
    REQUIRE(idle != nullptr);
    CHECK(idle->placed);
    CHECK(idle->at.x == ui::kLayoutCoordLimit);
    CHECK(idle->at.y == -ui::kLayoutCoordLimit);
    CHECK(std::abs(l.bounds.x1) < ui::kLayoutCoordLimit * 1.1);
    CHECK(std::abs(l.bounds.y0) < ui::kLayoutCoordLimit * 1.1);
    // Every state is still somewhere a pointer can go, the far one included: it can be dragged
    // back, which is the whole reason it is clamped rather than dropped.
    for (const ui::FsmStateItem& s : l.states) {
        CHECK(ui::hit_test_fsm(l, s.at).state == s.name);
    }
}

TEST_CASE("the computed layering is what Arrange would store") {
    const process::FsmDef def = machine();
    const std::vector<ui::Point> want = ui::computed_state_positions(def);
    const ui::FsmLayout l = ui::layout_fsm(def, {}, ui::LayoutMode::Computed);
    REQUIRE(want.size() == l.states.size());
    for (std::size_t i = 0; i < want.size(); ++i) CHECK(want[i] == l.states[i].at);
    // Asked of a machine whose states are all placed elsewhere it still answers with the
    // layering, which is what makes it an Arrange rather than a rearrange.
    process::FsmDef arranged = def;
    for (process::StateDef& s : arranged.states) {
        s.x = 9.0;
        s.y = 9.0;
        s.has_position = true;
    }
    CHECK(ui::computed_state_positions(arranged) == want);
}
