// Editing a scenario: the seed, the duration, the overrides and the statistic selection.
#include <catch2/catch_test_macros.hpp>

#include "netlab/model/io.hpp"
#include "netlab/ui/scenario_commands.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::EditError;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::refused;
using netlab::ui::test::sample;

namespace {

const model::Scenario& base(const model::Model& m) {
    REQUIRE(m.scenarios.size() == 2);
    return m.scenarios.front();
}

}  // namespace

TEST_CASE("the seed is set and taken back") {
    model::Model m = sample();
    ui::SetScenarioSeed set("base", 12345);
    apply_revert_equal(m, set);
    REQUIRE(set.apply(m) == EditError::Ok);
    CHECK(base(m).seed == 12345);
    // The other scenario is untouched: a seed belongs to one scenario, which is the whole reason
    // a document holds several.
    CHECK(m.scenarios.back().seed == 9001);
}

TEST_CASE("the seed may be zero, and a scenario that is not there is refused") {
    model::Model m = sample();
    SECTION("zero is a seed like any other") {
        ui::SetScenarioSeed set("base", 0);
        apply_revert_equal(m, set);
    }
    SECTION("no such scenario") {
        ui::SetScenarioSeed set("nope", 1);
        refused(m, set, EditError::NoSuchObject);
    }
}

TEST_CASE("the duration is set, and a run of no time at all is refused") {
    model::Model m = sample();
    SECTION("a longer run") {
        ui::SetScenarioDuration set("base", SimTime::from_ms(500));
        apply_revert_equal(m, set);
    }
    SECTION("zero") {
        ui::SetScenarioDuration set("base", SimTime{});
        refused(m, set, EditError::ValueInvalid);
    }
    SECTION("negative") {
        ui::SetScenarioDuration set("base", SimTime::from_ps(-1));
        refused(m, set, EditError::ValueInvalid);
    }
    SECTION("one picosecond is a legal run, however pointless") {
        ui::SetScenarioDuration set("base", SimTime::from_ps(1));
        apply_revert_equal(m, set);
    }
}

TEST_CASE("an override is added against the object it targets") {
    model::Model m = sample();
    SECTION("a node") {
        ui::AddOverride add =
            ui::AddOverride::node("loaded", "c", "priority", model::Value::integer(5));
        apply_revert_equal(m, add);
        REQUIRE(add.apply(m) == EditError::Ok);
        CHECK(model::validate(m).has_value());
    }
    SECTION("a link") {
        ui::AddOverride add =
            ui::AddOverride::link("base", "b_c", "cost", model::Value::integer(2));
        apply_revert_equal(m, add);
    }
    SECTION("a global attribute, which has no target") {
        model::Override o;
        o.target_kind = model::TargetKind::Global;
        o.attr = "wavelength";
        o.value = model::Value::real(1.55);
        ui::AddOverride add("base", o);
        apply_revert_equal(m, add);
    }
}

TEST_CASE("an override is refused when the format could not carry it") {
    model::Model m = sample();
    SECTION("a node that is not there") {
        ui::AddOverride add =
            ui::AddOverride::node("base", "nope", "priority", model::Value::integer(1));
        refused(m, add, EditError::NoSuchObject);
    }
    SECTION("a link that is not there") {
        ui::AddOverride add =
            ui::AddOverride::link("base", "nope", "cost", model::Value::integer(1));
        refused(m, add, EditError::NoSuchObject);
    }
    SECTION("the same object and attribute twice") {
        ui::AddOverride add =
            ui::AddOverride::node("base", "b", "priority", model::Value::integer(11));
        refused(m, add, EditError::NameInUse);
    }
    SECTION("a global override with a target") {
        model::Override o;
        o.target_kind = model::TargetKind::Global;
        o.target = "b";
        o.attr = "x";
        ui::AddOverride add("base", o);
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("an empty attribute name") {
        ui::AddOverride add = ui::AddOverride::node("base", "b", "", model::Value::integer(1));
        refused(m, add, EditError::NameInvalid);
    }
}

TEST_CASE("an override of an attribute the object's model does not promote is still applied") {
    // Continuous validation, not a refused edit: the override table is filled in while the
    // network is being built, and refusing a row because the attribute is not there yet would
    // make the table unusable. The document carries the complaint instead.
    model::Model m = sample();
    ui::AddOverride add = ui::AddOverride::node("base", "c", "no_such_attr", model::Value::integer(1));
    REQUIRE(add.apply(m) == EditError::Ok);
    CHECK_FALSE(model::validate(m).has_value());
    add.revert(m);
    REQUIRE(m == sample());
}

TEST_CASE("an override is deleted by what it targets, and comes back where it was") {
    model::Model m = sample();
    // The FIRST of two, so a revert that appends would be caught.
    ui::DeleteOverride del("base", model::TargetKind::Node, "b", "priority");
    apply_revert_equal(m, del);
    REQUIRE(del.apply(m) == EditError::Ok);
    REQUIRE(base(m).overrides.size() == 1);
    CHECK(base(m).overrides.front().target == "a_b");
    del.revert(m);
    CHECK(base(m).overrides.front().target == "b");

    SECTION("one that is not there") {
        ui::DeleteOverride other("base", model::TargetKind::Node, "b", "nope");
        refused(m, other, EditError::NoSuchObject);
    }
    SECTION("and the kind is part of the identity") {
        ui::DeleteOverride wrong_kind("base", model::TargetKind::Link, "b", "priority");
        refused(m, wrong_kind, EditError::NoSuchObject);
    }
}

TEST_CASE("a statistic selection is added, changed in place, and taken back") {
    model::Model m = sample();
    SECTION("a new one") {
        model::StatSelection s;
        s.scope = "c";
        s.name = "queue size";
        s.mode = model::StatMode::Sampled;
        ui::SetStatSelection set("base", s);
        apply_revert_equal(m, set);
        REQUIRE(set.apply(m) == EditError::Ok);
        CHECK(base(m).statistics.size() == 2);
    }
    SECTION("the same scope and name again changes the one that is there") {
        model::StatSelection s;
        s.scope = "b";
        s.name = "throughput";
        s.mode = model::StatMode::Bucketed;
        s.enabled = false;
        ui::SetStatSelection set("base", s);
        apply_revert_equal(m, set);
        REQUIRE(set.apply(m) == EditError::Ok);
        REQUIRE(base(m).statistics.size() == 1);  // changed, not appended
        CHECK(base(m).statistics.front().mode == model::StatMode::Bucketed);
        CHECK_FALSE(base(m).statistics.front().enabled);
    }
    SECTION("a scope of * records it everywhere") {
        model::StatSelection s;
        s.scope = "*";
        s.name = "throughput";
        ui::SetStatSelection set("base", s);
        apply_revert_equal(m, set);
    }
    SECTION("an empty name is not a statistic") {
        model::StatSelection s;
        s.scope = "b";
        s.name = "";
        ui::SetStatSelection set("base", s);
        refused(m, set, EditError::NameInvalid);
    }
}

// --- the three commands the run dialog needed (2026-12-11) -----------------------------------
//
// Each of these was added for `sim/ui/app/run`: a document with no scenario cannot be run and
// nothing in the interface could create one, and a statistic selection could be disabled two
// ways and removed none. The pattern is the same as every other command here - apply, revert,
// compare the WHOLE model equal - because that is what makes a scenario restored to the wrong
// position in a list a failing test rather than a document that no longer matches its file.

TEST_CASE("a scenario is added and taken back") {
    model::Model m = sample();
    SECTION("an ordinary one") {
        ui::AddScenario add("quick", 42, SimTime::from_ms(10), "a short run");
        apply_revert_equal(m, add);
        REQUIRE(add.apply(m) == EditError::Ok);
        REQUIRE(m.scenarios.size() == 3);
        CHECK(m.scenarios.back().name == "quick");
        CHECK(m.scenarios.back().seed == 42);
        CHECK(m.scenarios.back().duration == SimTime::from_ms(10));
        CHECK(m.scenarios.back().description == "a short run");
        // It is appended, so the two that were there keep their order and their positions.
        CHECK(m.scenarios.front().name == "base");
        CHECK(m.scenarios[1].name == "loaded");
        // And the document is one the loader accepts, which is the claim that matters: a
        // scenario this command built is a scenario a run can be started from.
        CHECK(model::validate(m).has_value());
    }
    SECTION("a name the document already uses") {
        ui::AddScenario add("loaded", 1, SimTime::from_ms(1));
        refused(m, add, EditError::NameInUse);
    }
    SECTION("no name at all") {
        ui::AddScenario add("", 1, SimTime::from_ms(1));
        refused(m, add, EditError::NameInvalid);
    }
    SECTION("a run of no time") {
        ui::AddScenario add("empty", 1, SimTime{});
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("a negative duration") {
        ui::AddScenario add("backwards", 1, SimTime::from_ps(-1));
        refused(m, add, EditError::ValueInvalid);
    }
    SECTION("a seed of zero is a seed") {
        ui::AddScenario add("zeroed", 0, SimTime::from_ms(1));
        apply_revert_equal(m, add);
    }
}

TEST_CASE("a scenario is deleted with everything in it, and comes back in its place") {
    model::Model m = sample();
    SECTION("the FIRST of two, so a revert that appends is caught") {
        ui::DeleteScenario del("base");
        apply_revert_equal(m, del);
        REQUIRE(del.apply(m) == EditError::Ok);
        REQUIRE(m.scenarios.size() == 1);
        CHECK(m.scenarios.front().name == "loaded");
        // Its overrides and statistic selections went with it and are not loose anywhere.
        CHECK(m.scenarios.front().overrides.size() == 2);
        del.revert(m);
        REQUIRE(m.scenarios.size() == 2);
        CHECK(m.scenarios.front().name == "base");
        CHECK(m.scenarios.front().overrides.size() == 2);
        CHECK(m.scenarios.front().statistics.size() == 1);
    }
    SECTION("the last one leaves a document with no scenario, which is legal") {
        ui::DeleteScenario first("base");
        REQUIRE(first.apply(m) == EditError::Ok);
        ui::DeleteScenario del("loaded");
        apply_revert_equal(m, del);
        REQUIRE(del.apply(m) == EditError::Ok);
        CHECK(m.scenarios.empty());
        CHECK(model::validate(m).has_value());
    }
    SECTION("one that is not there") {
        ui::DeleteScenario del("nope");
        refused(m, del, EditError::NoSuchObject);
    }
}

TEST_CASE("a statistic selection is removed, not merely disabled") {
    model::Model m = sample();
    SECTION("the one the sample has") {
        ui::DeleteStatSelection del("base", "b", "throughput");
        apply_revert_equal(m, del);
        REQUIRE(del.apply(m) == EditError::Ok);
        CHECK(base(m).statistics.empty());
        // The other scenario is a copy of this one and keeps its own row.
        CHECK(m.scenarios.back().statistics.size() == 1);
    }
    SECTION("the position is kept: the first of three comes back first") {
        model::StatSelection second;
        second.scope = "c";
        second.name = "queue size";
        model::StatSelection third;
        third.scope = "*";
        third.name = "delay";
        ui::SetStatSelection add_second("base", second);
        ui::SetStatSelection add_third("base", third);
        REQUIRE(add_second.apply(m) == EditError::Ok);
        REQUIRE(add_third.apply(m) == EditError::Ok);
        REQUIRE(base(m).statistics.size() == 3);
        ui::DeleteStatSelection del("base", "b", "throughput");
        apply_revert_equal(m, del);
        REQUIRE(del.apply(m) == EditError::Ok);
        CHECK(base(m).statistics.front().name == "queue size");
        del.revert(m);
        CHECK(base(m).statistics.front().name == "throughput");
        CHECK(base(m).statistics[1].name == "queue size");
        CHECK(base(m).statistics[2].name == "delay");
    }
    SECTION("a pair the scenario does not have") {
        ui::DeleteStatSelection del("base", "b", "nothing of the sort");
        refused(m, del, EditError::NoSuchObject);
    }
    SECTION("a scenario that is not there") {
        ui::DeleteStatSelection del("nope", "b", "throughput");
        refused(m, del, EditError::NoSuchObject);
    }
}
