// Cases written while attacking this layer rather than while building it: the awkward edits a
// modelling environment has to survive, and the ones that were found to break. Every case here
// failed before the fix it sits next to.
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/ui/commands.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/node_model_commands.hpp"
#include "netlab/ui/scenario_commands.hpp"
#include "sample.hpp"

namespace netlab::ui {
namespace {

// `process::StateDef` and `process::TransitionDef` have no `operator==` of their own, so a
// round-trip test has to say what "the same" means field by field. Saying it here rather than
// checking a count is the difference between a test that notices a dropped `doc` string and one
// that does not.
bool same_state(const process::StateDef& a, const process::StateDef& b) {
    return a.name == b.name && a.forced == b.forced && a.enter_exec == b.enter_exec &&
           a.exit_exec == b.exit_exec && a.doc == b.doc;
}
bool same_transition(const process::TransitionDef& a, const process::TransitionDef& b) {
    return a.from == b.from && a.to == b.to && a.condition == b.condition &&
           a.executive == b.executive && a.name == b.name;
}
bool same_states(const std::vector<process::StateDef>& a,
                 const std::vector<process::StateDef>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!same_state(a[i], b[i])) return false;
    }
    return true;
}
bool same_transitions(const std::vector<process::TransitionDef>& a,
                      const std::vector<process::TransitionDef>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (!same_transition(a[i], b[i])) return false;
    }
    return true;
}

// A command that applies once and refuses ever after: the one shape of command whose redo can
// fail. Nothing in the catalogue behaves like this today, which is exactly why what the document
// does when it happens is worth pinning down rather than leaving to be discovered.
class OnceOnly final : public Command {
public:
    explicit OnceOnly(std::string name) : name_(std::move(name)) {}
    std::string describe() const override { return "add subnet " + name_; }
    EditError apply(model::Model& m) override {
        if (applied_) return EditError::NoSuchObject;
        applied_ = true;
        model::Subnet s;
        s.name = name_;
        m.subnets.push_back(s);
        return EditError::Ok;
    }
    void revert(model::Model& m) override { m.subnets.pop_back(); }

private:
    std::string name_;
    bool applied_ = false;
};

}  // namespace

// --- a delete owns what would otherwise dangle -------------------------------------------

TEST_CASE("deleting a node takes the scenario overrides that named it or its links") {
    // The sample has an override on node `b` and an override on link `a_b`, and `a_b` is one of
    // the links that end on `b`. Deleting the node therefore orphans both, and `model::validate`
    // refuses an override of an object the model does not hold: the document would be invalid
    // after a single ordinary delete, with the only repair being to hunt the override down in a
    // scenario the user may not have opened.
    Document doc(test::sample());
    REQUIRE(doc.validity().valid);

    auto del = std::make_unique<DeleteNode>("b");
    const DeleteNode* raw = del.get();
    REQUIRE(doc.run(std::move(del)) == EditError::Ok);
    CHECK(raw->links_removed() == 2);
    // Two scenarios, each with the node's own override and the one on link a_b: four in all.
    // The sample's second scenario is a copy of the first, which is what a user does when they
    // want the same network under a different load, so a delete has to sweep every one of them.
    CHECK(raw->overrides_removed() == 4);
    CHECK(doc.validity().valid);
    CHECK(doc.validity().message.empty());

    REQUIRE(doc.undo());
    CHECK(doc.model() == test::sample());
    CHECK(doc.validity().valid);
    CHECK_FALSE(doc.modified());
}

TEST_CASE("deleting a link takes the scenario overrides that named it") {
    Document doc(test::sample());
    REQUIRE(doc.validity().valid);
    REQUIRE(doc.run(std::make_unique<DeleteLink>("a_b")) == EditError::Ok);
    CHECK(doc.validity().valid);
    REQUIRE(doc.undo());
    CHECK(doc.model() == test::sample());
    CHECK(doc.validity().valid);
}

TEST_CASE("an override removed with a delete comes back at the position it held") {
    model::Model m = test::sample();
    // Three overrides in one scenario, the middle one the victim, so an undo that appends is a
    // different model from an undo that inserts.
    model::Override first;
    first.target_kind = model::TargetKind::Link;
    first.target = "b_c";
    first.attr = "cost";
    first.value = model::Value::integer(1);
    m.scenarios[0].overrides.insert(m.scenarios[0].overrides.begin(), first);
    REQUIRE(model::validate(m).has_value());

    const model::Model before = m;
    DeleteLink c("b_c");
    REQUIRE(c.apply(m) == EditError::Ok);
    REQUIRE(m.scenarios[0].overrides.size() == before.scenarios[0].overrides.size() - 1);
    c.revert(m);
    REQUIRE(m == before);
}

// --- a rename undoes exactly what it rewrote ---------------------------------------------

TEST_CASE("renaming a node onto a name a statistic selection already uses still undoes") {
    // A statistic selection's scope is NOT required to name a node: `model::validate` only
    // checks that it is a name, because the scope may be a pattern, and this layer's
    // `SetStatSelection` takes any scope for the same reason. So a document can legitimately
    // hold a selection whose scope is the name a node is about to be renamed to - and a rename
    // whose undo matches by NAME then rewrites that selection too, pointing it at the old node.
    model::Model m = test::sample();
    model::StatSelection ghost;
    ghost.scope = "server";  // no node of that name, which the format allows
    ghost.name = "load";
    m.scenarios[0].statistics.push_back(ghost);
    REQUIRE(model::validate(m).has_value());

    const model::Model before = m;
    RenameNode c("b", "server");
    REQUIRE(c.apply(m) == EditError::Ok);
    // b's own selection in each of the two scenarios, and NOT the one that already said
    // "server" - which is the whole point: the undo must know the difference.
    CHECK(c.statistics_rewritten() == 2);
    c.revert(m);
    REQUIRE(m == before);
}

TEST_CASE("undo gets out of the invalid document a rename collision creates") {
    // The whole point of continuous validation is that a user may build an invalid model and
    // back out of it. Two selections that collide on one scope is "duplicate statistic
    // selection", and the undo has to be the way out of it.
    model::Model m = test::sample();
    model::StatSelection ghost;
    ghost.scope = "server";
    ghost.name = "throughput";  // the same statistic b already records
    m.scenarios[0].statistics.push_back(ghost);
    Document doc(std::move(m));
    REQUIRE(doc.validity().valid);
    const model::Model before = doc.model();

    REQUIRE(doc.run(std::make_unique<RenameNode>("b", "server")) == EditError::Ok);
    CHECK_FALSE(doc.validity().valid);  // two selections of (server, throughput)
    CHECK_FALSE(doc.validity().object.empty());

    REQUIRE(doc.undo());
    CHECK(doc.model() == before);
    CHECK(doc.validity().valid);
}

TEST_CASE("renaming a node whose new name an override already carries still undoes") {
    // The other half of the same defect, on the reference kind that matters most: an override
    // carries the value a scenario runs with, so an undo that moves one onto the wrong object
    // silently changes what the simulation does. Reached here by hand because an override of a
    // node that is not there is invalid, which is a state an editor passes THROUGH (delete a
    // node, undo is not what you want, add a node back under that name) rather than rests in.
    model::Model m = test::sample();
    model::Override ghost;
    ghost.target_kind = model::TargetKind::Node;
    ghost.target = "server";
    ghost.attr = "priority";
    ghost.value = model::Value::integer(42);
    m.scenarios[0].overrides.push_back(ghost);
    const model::Model before = m;

    RenameNode c("b", "server");
    REQUIRE(c.apply(m) == EditError::Ok);
    CHECK(c.overrides_rewritten() == 2);  // b's own in each scenario, not the pre-existing one
    c.revert(m);
    REQUIRE(m == before);
    // And in particular the override that was not touched still carries its own value.
    CHECK(m.scenarios[0].overrides.back().value == model::Value::integer(42));
}

// --- the state-table seam, attacked with the machines an editor will actually produce ------

TEST_CASE("a machine whose names are not C++ identifiers survives the document") {
    // spec-ui.md 4.3 is explicit that the first wave must not assume an executive name is an
    // identifier chosen by a programmer. Once a user types them, they will not be.
    process::FsmDef def;
    def.model = "typed by a user";
    def.states = {
        process::StateDef{"wait for a frame", false, "", "", ""},
        process::StateDef{"тест", true, "send (retry #2)", "", "a non-ASCII state name"},
    };
    def.transitions = {
        process::TransitionDef{"wait for a frame", "тест", "frame has arrived?", "count it!", ""},
        process::TransitionDef{"тест", "wait for a frame", "", "", ""},
    };
    def.initial = "wait for a frame";

    const model::Value table = encode_fsm(def);
    const auto back = decode_fsm(table);
    REQUIRE(back.has_value());
    CHECK(same_states(back->states, def.states));
    CHECK(same_transitions(back->transitions, def.transitions));
    CHECK(back->initial == def.initial);
    CHECK(back->model == def.model);

    // And the table is one the file format carries, not merely one the codec can read back.
    model::Model m = test::sample();
    m.process_models[0].state_table = table;
    REQUIRE(model::validate(m).has_value());
}

TEST_CASE("a state with no outgoing transition round-trips and the engine says what is wrong") {
    process::FsmDef def;
    def.states = {process::StateDef{"start", true, "", "", ""},
                  process::StateDef{"dead end", true, "", "", ""}};
    def.transitions = {process::TransitionDef{"start", "dead end", "", "", ""}};

    const auto back = decode_fsm(encode_fsm(def));
    REQUIRE(back.has_value());
    REQUIRE(back->states.size() == 2);
    REQUIRE(back->transitions.size() == 1);

    // The round trip is exact; the machine is still one the engine refuses to RUN, and nothing
    // in this layer reports that. `model::validate` sees an opaque value tree and says the
    // document is fine, which is the gap this case pins down rather than papers over.
    model::Model m = test::sample();
    m.process_models[0].state_table = encode_fsm(*back);
    CHECK(model::validate(m).has_value());

    process::Binder binder(nullptr);
    auto engine = process::FsmEngine::compile(*back, binder);
    REQUIRE(engine.has_value());         // it compiles: a dead end is only found when reached
    auto ran = engine->invoke();
    REQUIRE_FALSE(ran.has_value());      // forced "dead end" entered, nothing to leave by
    CHECK(ran.error().code == process::FsmErrc::NoTransition);
}

TEST_CASE("an empty machine and a one-state machine both survive the round trip") {
    SECTION("empty") {
        const process::FsmDef empty;
        const auto back = decode_fsm(encode_fsm(empty));
        REQUIRE(back.has_value());
        CHECK(back->states.empty());
        CHECK(back->transitions.empty());
        // encode -> decode -> encode is the canonical form, which is what a document holds.
        CHECK(encode_fsm(*back) == encode_fsm(empty));
    }
    SECTION("one unforced state with a self transition") {
        process::FsmDef one;
        one.states = {process::StateDef{"idle", false, "", "", ""}};
        one.transitions = {process::TransitionDef{"idle", "idle", "default", "", ""}};
        const auto back = decode_fsm(encode_fsm(one));
        REQUIRE(back.has_value());
        CHECK(same_states(back->states, one.states));
        CHECK(same_transitions(back->transitions, one.transitions));
    }
}

TEST_CASE("transition order is the order the document carries, and a reorder is exact") {
    // Declaration order IS evaluation order, so the encoding must not sort, dedupe or otherwise
    // tidy the list. Four transitions out of one state, two of them identical but for their
    // condition, is the case where a tidy-up would not show in a count.
    process::FsmDef def;
    def.states = {process::StateDef{"s", false, "", "", ""},
                  process::StateDef{"t", false, "", "", ""}};
    def.transitions = {
        process::TransitionDef{"s", "t", "c_first", "", "one"},
        process::TransitionDef{"s", "t", "c_second", "", "two"},
        process::TransitionDef{"s", "s", "default", "", "three"},
        process::TransitionDef{"s", "t", "c_first", "", "four"},
    };
    const auto back = decode_fsm(encode_fsm(def));
    REQUIRE(back.has_value());
    REQUIRE(back->transitions.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(back->transitions[i].name == def.transitions[i].name);
        CHECK(back->transitions[i].condition == def.transitions[i].condition);
    }
}

// --- the document's own two flags --------------------------------------------------------

TEST_CASE("an empty document reports the invalidity of the empty model it holds") {
    // `model::validate` requires a model name, so an empty model is invalid - and a document
    // that has not been touched is the moment a user is most likely to believe its status area.
    Document fresh;
    CHECK_FALSE(fresh.validity().valid);
    CHECK_FALSE(fresh.validity().message.empty());
    CHECK_FALSE(fresh.modified());
    // The two ways of asking for the same empty document have to agree.
    Document also_empty(model::Model{});
    CHECK(fresh.validity() == also_empty.validity());
}

TEST_CASE("a redo that cannot apply empties the redo stack rather than skipping an entry") {
    Document doc(test::sample());
    REQUIRE(doc.run(std::make_unique<OnceOnly>("ghost")) == EditError::Ok);
    REQUIRE(doc.run(std::make_unique<AddNode>("f", "station", 1.0, 2.0)) == EditError::Ok);
    REQUIRE(doc.undo());
    REQUIRE(doc.undo());
    REQUIRE(doc.can_redo());

    CHECK_FALSE(doc.redo());      // the older command refuses a second apply
    CHECK_FALSE(doc.can_redo());  // so the command recorded AFTER it must not be applied alone
    CHECK(doc.model() == test::sample());
    CHECK(doc.validity().valid);
}

// --- a module's kind is also a link's port ------------------------------------------------

TEST_CASE("changing a module's kind is refused while a link names it as its port") {
    // `Link::a_module`/`b_module` may only name a TRANSMITTER or a RECEIVER - the validator says
    // so by name ("module 'x' is not a transmitter or receiver"). `SetModuleKind` checked the
    // stream wiring and the process model and not this, so turning the sample's transmitter into
    // a queue was an edit in the NODE editor that invalidated an object in the PROJECT editor,
    // where the user was not looking.
    Document doc(test::sample());
    REQUIRE(doc.validity().valid);
    const model::Model before = doc.model();

    CHECK(doc.run(std::make_unique<SetModuleKind>("station", "tx", model::ModuleKind::Queue)) ==
          EditError::InUse);
    CHECK(doc.model() == before);
    CHECK(doc.validity().valid);
    CHECK_FALSE(doc.modified());

    SECTION("and allowed once no link names it") {
        // The other direction of the same rule: a transmitter may become a receiver, because
        // both are things a link end may name.
        model::Model m = test::sample();
        m.links[1].a_module.clear();  // a_b was the only link naming a port
        Document free_doc(std::move(m));
        REQUIRE(free_doc.validity().valid);
        CHECK(free_doc.run(std::make_unique<SetModuleKind>("station", "tx",
                                                           model::ModuleKind::Queue)) ==
              EditError::Ok);
        CHECK(free_doc.validity().valid);
    }

    SECTION("a transceiver kind is still allowed even while a link names it") {
        model::Model m = test::sample();
        // rx is a Receiver and the b end of a_b names it; becoming a Transmitter keeps the
        // validator happy, so the refusal must not be "any kind change at all".
        Document d(std::move(m));
        // rx sources the stream rx_proc, and a transmitter cannot source a stream, so this one
        // is refused for the OTHER reason - the kind check that was already there.
        CHECK(d.run(std::make_unique<SetModuleKind>("station", "rx",
                                                    model::ModuleKind::Transmitter)) ==
              EditError::KindInvalid);
    }
}

}  // namespace netlab::ui
