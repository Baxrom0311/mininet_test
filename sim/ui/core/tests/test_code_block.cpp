// Which block a window is open on, what reading it gives, and what committing it does - including
// the case the design asks for by name: committing into a hole, where the state the window is
// open on was deleted in the diagram behind it.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "netlab/ui/code_block.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_commands.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::CodeBlock;
using netlab::ui::CodeBlockRef;
using netlab::ui::CommitTrigger;
using netlab::ui::EditError;
using netlab::ui::test::apply_revert_equal;
using netlab::ui::test::refused;
using netlab::ui::test::sample;
using netlab::ui::test::sample_fsm;

namespace {

model::Model with_code() {
    model::Model m = sample();
    process::FsmDef def = sample_fsm();
    def.states[1].enter_code = "seen += 1;\n";
    def.states[1].exit_code = "";
    def.transitions[1].condition_code = "return seen > 3;\n";
    def.transitions[1].executive_code = "op_stat_write(s_, seen);\n";
    def.header_block = "#include <cmath>\n";
    def.function_block = "void helper() {}\n";
    def.diagnostic_block = "printf(\"seen=%d\\n\", seen);\n";
    def.termination_block = "op_stat_scalar_write(\"seen\", seen);\n";
    m.process_models.front().state_table = ui::encode_fsm(def);
    return m;
}

process::FsmDef machine(const model::Model& m) {
    const auto def = ui::decode_fsm(m.process_models.front());
    REQUIRE(def.has_value());
    return *def;
}

CodeBlockRef state_ref(CodeBlock b, std::string state) {
    CodeBlockRef r;
    r.process_model = "src_proc";
    r.block = b;
    r.state = std::move(state);
    return r;
}

CodeBlockRef transition_ref(CodeBlock b, std::size_t index, const model::Model& m) {
    CodeBlockRef r;
    r.process_model = "src_proc";
    r.block = b;
    r.transition = index;
    r.fingerprint = ui::transition_fingerprint(machine(m).transitions[index]);
    return r;
}

CodeBlockRef model_ref(CodeBlock b) {
    CodeBlockRef r;
    r.process_model = "src_proc";
    r.block = b;
    return r;
}

std::string read(const model::Model& m, const CodeBlockRef& r) {
    auto t = ui::read_code_block(m, r);
    REQUIRE(t.has_value());
    return *t;
}

// Commits `text` into `ref` and requires it to have happened.
void commit(model::Model& m, const CodeBlockRef& ref, const std::string& text) {
    auto cmd = ui::commit_code_block(m, ref, text);
    REQUIRE(cmd.has_value());
    REQUIRE((*cmd)->apply(m) == EditError::Ok);
}

}  // namespace

TEST_CASE("every block reads back what the document holds") {
    const model::Model m = with_code();
    CHECK(read(m, state_ref(CodeBlock::StateEnter, "idle")) == "seen += 1;\n");
    CHECK(read(m, state_ref(CodeBlock::StateExit, "idle")).empty());
    CHECK(read(m, transition_ref(CodeBlock::TransitionCondition, 1, m)) == "return seen > 3;\n");
    CHECK(read(m, transition_ref(CodeBlock::TransitionExecutive, 1, m)) ==
          "op_stat_write(s_, seen);\n");
    CHECK(read(m, model_ref(CodeBlock::Header)) == "#include <cmath>\n");
    CHECK(read(m, model_ref(CodeBlock::Function)) == "void helper() {}\n");
    CHECK(read(m, model_ref(CodeBlock::Diagnostic)) == "printf(\"seen=%d\\n\", seen);\n");
    CHECK(read(m, model_ref(CodeBlock::Termination)) ==
          "op_stat_scalar_write(\"seen\", seen);\n");
    // The two list blocks read as one declaration per line.
    CHECK(read(m, model_ref(CodeBlock::StateVars)) == "int packets_sent\ndouble last_time");
    CHECK(read(m, model_ref(CodeBlock::TempVars)) == "Packet* pk");
}

TEST_CASE("a block is committed as ONE command, and reverting it restores the model exactly") {
    model::Model m = with_code();
    SECTION("a state's enter block") {
        ui::SetStateCode c("src_proc", "idle", CodeBlock::StateEnter, "seen += 2;\n");
        apply_revert_equal(m, c);
        REQUIRE(c.apply(m) == EditError::Ok);
        CHECK(machine(m).states[1].enter_code == "seen += 2;\n");
        // The executive NAME is untouched: the name is the engine's wiring, the body is cargo.
        CHECK(machine(m).states[1].enter_exec == "enter_idle");
    }
    SECTION("a transition's condition block") {
        ui::SetTransitionCode c("src_proc", 1, CodeBlock::TransitionCondition, "return true;\n");
        apply_revert_equal(m, c);
        REQUIRE(c.apply(m) == EditError::Ok);
        CHECK(machine(m).transitions[1].condition_code == "return true;\n");
        CHECK(machine(m).transitions[1].condition == "packet_ready");
    }
    SECTION("a model-wide block") {
        ui::SetModelBlock c("src_proc", CodeBlock::Function, "void other() {}\n");
        apply_revert_equal(m, c);
    }
    SECTION("a declaration list") {
        ui::SetModelBlock c("src_proc", CodeBlock::StateVars, "int a\n\n  \nint b\n");
        apply_revert_equal(m, c);
        REQUIRE(c.apply(m) == EditError::Ok);
        // The blank lines are dropped: an empty entry would be an empty declaration.
        CHECK(machine(m).state_vars == std::vector<std::string>{"int a", "int b"});
        CHECK(ui::SetModelBlock::normalised(CodeBlock::StateVars, "int a\n\nint b\n") ==
              "int a\nint b");
        // ... and nothing is dropped from a block that is not a list.
        CHECK(ui::SetModelBlock::normalised(CodeBlock::Header, "a\n\nb\n") == "a\n\nb\n");
    }
}

TEST_CASE("text equal to what is stored is NothingToDo, not an undo entry") {
    model::Model m = with_code();
    const model::Model before = m;
    ui::SetStateCode c("src_proc", "idle", CodeBlock::StateEnter, "seen += 1;\n");
    CHECK(c.apply(m) == EditError::NothingToDo);
    CHECK(m == before);

    ui::SetModelBlock h("src_proc", CodeBlock::Header, "#include <cmath>\n");
    CHECK(h.apply(m) == EditError::NothingToDo);
    ui::SetModelBlock v("src_proc", CodeBlock::StateVars, "int packets_sent\ndouble last_time\n");
    CHECK(v.apply(m) == EditError::NothingToDo);  // the trailing newline is not a change
    CHECK(m == before);
}

TEST_CASE("a command is refused for the wrong kind of block, and leaves the model alone") {
    model::Model m = with_code();
    ui::SetStateCode a("src_proc", "idle", CodeBlock::Header, "x");
    refused(m, a, EditError::KindInvalid);
    ui::SetTransitionCode b("src_proc", 1, CodeBlock::StateEnter, "x");
    refused(m, b, EditError::KindInvalid);
    ui::SetModelBlock c("src_proc", CodeBlock::StateExit, "x");
    refused(m, c, EditError::KindInvalid);
}

TEST_CASE("COMMITTING INTO A HOLE: the state went, the commit is refused and names it") {
    model::Model m = with_code();
    const CodeBlockRef ref = state_ref(CodeBlock::StateEnter, "idle");
    // The diagram behind the window deletes the state.
    ui::DeleteState del("src_proc", "idle");
    REQUIRE(del.apply(m) == EditError::Ok);

    auto cmd = ui::commit_code_block(m, ref, "seen += 99;\n");
    REQUIRE_FALSE(cmd.has_value());
    CHECK(cmd.error().error == EditError::NoSuchObject);
    CHECK(cmd.error().message.find("'idle'") != std::string::npos);
    // It does not recreate the state, and it does not discard the text: the caller still holds it.
    CHECK(machine(m).states.size() == 2);

    SECTION("reading it answers the same way") {
        auto text = ui::read_code_block(m, ref);
        REQUIRE_FALSE(text.has_value());
        CHECK(text.error().error == EditError::NoSuchObject);
    }
    SECTION("and the command itself refuses too, in case a caller skipped the check") {
        ui::SetStateCode c("src_proc", "idle", CodeBlock::StateEnter, "x");
        refused(m, c, EditError::NoSuchObject);
    }
}

TEST_CASE("COMMITTING INTO A HOLE: the transition moved, so the index means something else") {
    model::Model m = with_code();
    const CodeBlockRef ref = transition_ref(CodeBlock::TransitionCondition, 1, m);
    ui::DeleteTransition del("src_proc", 0);
    REQUIRE(del.apply(m) == EditError::Ok);  // everything shuffles down one

    auto cmd = ui::commit_code_block(m, ref, "return false;\n");
    REQUIRE_FALSE(cmd.has_value());
    CHECK(cmd.error().error == EditError::NoSuchObject);
    CHECK(cmd.error().message.find("position 2") != std::string::npos);

    SECTION("a transition index past the end is refused as a range error") {
        CodeBlockRef gone = ref;
        gone.transition = 99;
        gone.fingerprint.clear();
        auto bad = ui::commit_code_block(m, gone, "x");
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.error().error == EditError::IndexOutOfRange);
    }
}

TEST_CASE("a process model that is gone, and a state table this build cannot read") {
    model::Model m = with_code();
    CodeBlockRef ref = state_ref(CodeBlock::StateEnter, "idle");
    ref.process_model = "nope";
    auto cmd = ui::commit_code_block(m, ref, "x");
    REQUIRE_FALSE(cmd.has_value());
    CHECK(cmd.error().error == EditError::NoSuchObject);
    CHECK(cmd.error().message.find("'nope'") != std::string::npos);

    SECTION("an unreadable table") {
        m.process_models.front().state_table = model::Value::compound(
            {model::NamedValue{"fsm_version", model::Value::integer(99)}});
        auto bad = ui::commit_code_block(m, state_ref(CodeBlock::StateEnter, "idle"), "x");
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.error().error == EditError::ValueInvalid);
    }
}

TEST_CASE("a state whose name is empty is a block like any other") {
    model::Model m = sample();
    process::FsmDef def;
    def.model = "src_proc";
    def.states = {process::StateDef{"", false, "", "", "", "x = 1;\n", ""}};
    m.process_models.front().state_table = ui::encode_fsm(def);
    CHECK(read(m, state_ref(CodeBlock::StateEnter, "")) == "x = 1;\n");
    commit(m, state_ref(CodeBlock::StateEnter, ""), "x = 2;\n");
    CHECK(machine(m).states.front().enter_code == "x = 2;\n");
}

TEST_CASE("a title keeps several open windows apart") {
    CHECK(ui::code_block_title(state_ref(CodeBlock::StateEnter, "idle")) ==
          "src_proc / idle / enter");
    CHECK(ui::code_block_title(state_ref(CodeBlock::StateExit, "idle")) ==
          "src_proc / idle / exit");
    CHECK(ui::code_block_title(model_ref(CodeBlock::Function)) == "src_proc / function");
    CodeBlockRef t;
    t.process_model = "src_proc";
    t.block = CodeBlock::TransitionCondition;
    t.transition = 2;
    CHECK(ui::code_block_title(t) == "src_proc / transition 3 / condition");
}

TEST_CASE("two windows on the same block are the same window, whatever the fingerprint says") {
    CodeBlockRef a;
    a.process_model = "p";
    a.block = CodeBlock::TransitionCondition;
    a.transition = 3;
    a.fingerprint = "then";
    CodeBlockRef b = a;
    b.fingerprint = "now";
    CHECK(a.same_block(b));
    b.transition = 4;
    CHECK_FALSE(a.same_block(b));
    CHECK_FALSE(state_ref(CodeBlock::StateEnter, "idle")
                    .same_block(state_ref(CodeBlock::StateExit, "idle")));
    CHECK_FALSE(state_ref(CodeBlock::StateEnter, "idle")
                    .same_block(state_ref(CodeBlock::StateEnter, "send")));
}

TEST_CASE("OPEN ITEM 7: all three gestures commit, and a refusal never completes one") {
    for (CommitTrigger t : {CommitTrigger::Apply, CommitTrigger::FocusLost,
                            CommitTrigger::WindowClosing}) {
        CHECK(ui::commits_on(t));
        CHECK_FALSE(ui::proceeds_after_refusal(t));
    }
}

TEST_CASE("the block kinds and the generator's own kinds are the same ten, both ways") {
    for (CodeBlock b : {CodeBlock::StateEnter, CodeBlock::StateExit,
                        CodeBlock::TransitionCondition, CodeBlock::TransitionExecutive,
                        CodeBlock::Header, CodeBlock::StateVars, CodeBlock::TempVars,
                        CodeBlock::Function, CodeBlock::Diagnostic, CodeBlock::Termination}) {
        CHECK(ui::block_of(ui::kind_of(b)) == b);
        CHECK(is_state_block(b) + is_transition_block(b) + is_model_block(b) == 1);
    }
}
