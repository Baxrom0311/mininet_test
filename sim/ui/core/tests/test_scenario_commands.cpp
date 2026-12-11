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
