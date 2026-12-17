// Phase 3.4: a compiler's output becomes places in the author's own blocks.
//
// Most of this needs no compiler at all - the parser is a text scan and the placing is a lookup
// in a `LineMap` the generator produces, and `generate` is a pure function. The two cases that
// DO drive a real compiler ask for one first and SKIP where there is none, the same way
// `netlab_process_tests` does, so this suite passes on a machine with no toolchain.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <unistd.h>

#include "netlab/process/compile.hpp"
#include "netlab/process/generate.hpp"
#include "netlab/ui/diagnostics.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/model_compile.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::CodeBlock;
using netlab::ui::DiagnosticSet;
using netlab::ui::DiagSeverity;
using netlab::ui::test::sample;

namespace fs = std::filesystem;

namespace {

// A model with something in enough blocks to be compiled, and one state whose enter block is
// broken on purpose in the cases that want a real diagnostic.
process::FsmDef authored(std::string enter = "seen += 1;\n") {
    process::FsmDef d;
    d.model = "my_mac";
    d.initial = "idle";
    d.states = {process::StateDef{"idle", false, "enter_idle", "", "", std::move(enter), ""},
                process::StateDef{"busy", true, "", "", "", "", ""}};
    d.transitions = {process::TransitionDef{"idle", "busy", "", "", "tr_again", "return seen > 1;\n", ""},
                     process::TransitionDef{"busy", "idle", "default", "", "tr_back", "", ""}};
    d.state_vars = {"int seen"};
    d.function_block = "int doubled() { return seen * 2; }\n";
    return d;
}

process::LineMap map_of(const process::FsmDef& d) {
    process::GenOptions o;
    o.origin = "my_mac.nlm";
    auto unit = process::generate(d, o);
    REQUIRE(unit.has_value());
    return unit->map;
}

const process::Toolchain* toolchain() {
    static const std::expected<process::Toolchain, process::LoadError> tc =
        process::find_toolchain();
    return tc ? &*tc : nullptr;
}

std::vector<fs::path> model_include_path() {
    std::vector<fs::path> out;
    const std::string s = NETLAB_UI_MODEL_INCLUDE_PATH;
    std::size_t start = 0;
    while (start <= s.size()) {
        const std::size_t at = s.find(':', start);
        const std::size_t end = at == std::string::npos ? s.size() : at;
        if (end > start) out.emplace_back(s.substr(start, end - start));
        if (at == std::string::npos) break;
        start = at + 1;
    }
    return out;
}

model::Model document_with(const process::FsmDef& d) {
    model::Model m = sample();
    model::ProcessModel pm;
    pm.name = d.model;
    pm.state_table = ui::encode_fsm(d);
    m.process_models.push_back(pm);
    return m;
}

}  // namespace

TEST_CASE("the shape of a GCC diagnostic is read: file, line, column, severity, message") {
    const auto raw = ui::parse_compiler_output(
        "my_mac.nlm/idle.enter: In member function 'void X::f()':\n"
        "my_mac.nlm/idle.enter:1:3: error: 'seen$' was not declared in this scope; did you mean "
        "'seen'?\n"
        "    1 |   seen$ = 1;\n"
        "      |   ^~~~~\n");
    REQUIRE(raw.size() == 1);
    CHECK(raw[0].file == "my_mac.nlm/idle.enter");
    CHECK(raw[0].line == 1);
    CHECK(raw[0].column == 3);
    CHECK(raw[0].severity == DiagSeverity::Error);
    CHECK(raw[0].message.starts_with("'seen$' was not declared"));
    // The "In member function" header came BEFORE the diagnostic and belongs to it; the excerpt
    // and the caret came after. All three are kept.
    REQUIRE(raw[0].context.size() == 3);
    CHECK(raw[0].context[0].find("In member function") != std::string::npos);
    CHECK(raw[0].context[2] == "|   ^~~~~");
}

TEST_CASE("notes, warnings, fatal errors and a driver error without a place") {
    const auto raw = ui::parse_compiler_output(
        "a.cpp:3:1: warning: unused variable 'x' [-Wunused-variable]\n"
        "a.cpp:9:2: note: in expansion of macro 'M'\n"
        "a.cpp:1:1: fatal error: netlab/process/process.hpp: No such file or directory\n"
        "g++: error: unrecognized command-line option '-fnope'\n");
    REQUIRE(raw.size() == 4);
    CHECK(raw[0].severity == DiagSeverity::Warning);
    CHECK(raw[1].severity == DiagSeverity::Note);
    CHECK(raw[2].severity == DiagSeverity::Fatal);
    CHECK(raw[2].message.starts_with("netlab/process/process.hpp"));
    CHECK(raw[3].severity == DiagSeverity::Error);
    CHECK(raw[3].file == "g++");
    CHECK(raw[3].line == 0);
}

TEST_CASE("a line with no colon-digits place still parses, and one with no place at all") {
    auto raw = ui::parse_compiler_output("error: linker command failed\n");
    REQUIRE(raw.size() == 1);
    CHECK(raw[0].file.empty());
    CHECK(raw[0].severity == DiagSeverity::Error);
    CHECK(raw[0].message == "linker command failed");

    raw = ui::parse_compiler_output("my_mac.nlm/function: error: something\n");
    REQUIRE(raw.size() == 1);
    CHECK(raw[0].file == "my_mac.nlm/function");
    CHECK(raw[0].line == 0);
}

TEST_CASE("output nothing can be read out of becomes one fatal diagnostic, never silence") {
    const auto raw = ui::parse_compiler_output("Segmentation fault (core dumped)\n");
    REQUIRE(raw.size() == 1);
    CHECK(raw[0].severity == DiagSeverity::Fatal);
    REQUIRE(raw[0].context.size() == 1);
    CHECK(raw[0].context[0] == "Segmentation fault (core dumped)");

    CHECK(ui::parse_compiler_output("").empty());
    CHECK(ui::parse_compiler_output("   \n\n").empty());
}

TEST_CASE("a warning whose own message contains 'error:' stays a warning") {
    const auto raw =
        ui::parse_compiler_output("a.cpp:1:1: warning: this looks like: error: not really\n");
    REQUIRE(raw.size() == 1);
    CHECK(raw[0].severity == DiagSeverity::Warning);
    CHECK(raw[0].file == "a.cpp");
}

TEST_CASE("template spew is capped and SAYS it was capped") {
    std::string output;
    for (int i = 0; i < 900; ++i) {
        output += "a.cpp:" + std::to_string(i + 1) + ":1: error: number " + std::to_string(i) +
                  "\n";
    }
    const auto raw = ui::parse_compiler_output(output);
    CHECK(raw.size() == 501);  // the cap, and one note saying there were more
    CHECK(raw.back().severity == DiagSeverity::Note);
    CHECK(raw.back().message.find("not listed") != std::string::npos);
}

TEST_CASE("A DIAGNOSTIC LANDS ON THE BLOCK THE AUTHOR WROTE") {
    const process::FsmDef d = authored();
    const process::LineMap map = map_of(d);
    const DiagnosticSet set = ui::map_diagnostics(
        "my_mac.nlm/idle.enter:1:3: error: 'seen$' was not declared in this scope\n"
        "my_mac.nlm/tr_again.cond:1:16: error: expected primary-expression before ';' token\n"
        "my_mac.nlm/function:1:5: warning: unused parameter 'n'\n",
        map);

    REQUIRE(set.items().size() == 3);
    CHECK(set.items()[0].in_author_code);
    CHECK(set.items()[0].block == CodeBlock::StateEnter);
    CHECK(set.items()[0].owner == "idle");
    CHECK(set.items()[0].line == 1);
    CHECK(set.items()[0].column == 3);

    CHECK(set.items()[1].block == CodeBlock::TransitionCondition);
    CHECK(set.items()[1].owner == "tr_again");

    CHECK(set.items()[2].block == CodeBlock::Function);
    CHECK(set.items()[2].owner.empty());
    CHECK(set.items()[2].severity == DiagSeverity::Warning);

    // What the diagram asks, to decide what to mark.
    REQUIRE(set.worst_for_state("idle").has_value());
    CHECK(*set.worst_for_state("idle") == DiagSeverity::Error);
    CHECK_FALSE(set.worst_for_state("busy").has_value());
    REQUIRE(set.worst_for_transition("tr_again").has_value());
    CHECK(*set.worst_for_transition("tr_again") == DiagSeverity::Error);
    CHECK_FALSE(set.worst_for_transition("tr_back").has_value());

    // What a window asks, to mark its own lines.
    CHECK(set.for_block(CodeBlock::StateEnter, "idle").size() == 1);
    CHECK(set.for_block(CodeBlock::StateExit, "idle").empty());
    CHECK(set.elsewhere() == 0);
    CHECK(set.count(DiagSeverity::Error) == 2);
    CHECK(set.summary() == "2 errors, 1 warning");
    CHECK(set.items()[0].summary().starts_with("idle / enter, line 1:3: error:"));
}

TEST_CASE("A DIAGNOSTIC THAT IS NOT IN THE AUTHOR'S CODE IS KEPT AND SAID TO BE ELSEWHERE") {
    const process::LineMap map = map_of(authored());
    const DiagnosticSet set = ui::map_diagnostics(
        "/usr/include/c++/15/vector:1234:5: error: no matching function for call to 'f()'\n"
        "/home/u/.cache/netlab/models/abc.cpp:42:1: error: expected '}' at end of input\n",
        map);
    REQUIRE(set.items().size() == 2);
    for (const auto& d : set.items()) {
        CHECK_FALSE(d.in_author_code);
        CHECK(d.summary().starts_with("not in your code ("));
    }
    CHECK(set.elsewhere() == 2);
    CHECK(set.summary() == "2 errors, 2 not in your code");
}

TEST_CASE("a tag the compiler printed with a directory in front of it still resolves") {
    const process::LineMap map = map_of(authored());
    const DiagnosticSet set =
        ui::map_diagnostics("./models/my_mac.nlm/idle.enter:1:1: error: nope\n", map);
    REQUIRE(set.items().size() == 1);
    CHECK(set.items()[0].in_author_code);
    CHECK(set.items()[0].owner == "idle");
    // ... and a name that merely ENDS the same way without a separator does not.
    const DiagnosticSet other =
        ui::map_diagnostics("notmy_mac.nlm/idle.enter:1:1: error: nope\n", map);
    CHECK_FALSE(other.items()[0].in_author_code);
}

TEST_CASE("with the directives off, the generated LINE is what places a diagnostic") {
    const process::FsmDef d = authored();
    process::GenOptions o;
    o.origin = "my_mac.nlm";
    o.line_directives = false;
    const auto unit = process::generate(d, o);
    REQUIRE(unit.has_value());
    REQUIRE_FALSE(unit->map.spans.empty());

    const process::BlockSpan* enter = nullptr;
    for (const process::BlockSpan& s : unit->map.spans) {
        if (s.kind == process::BlockKind::StateEnter && s.owner == "idle") enter = &s;
    }
    REQUIRE(enter != nullptr);
    const std::string output =
        "gen.cpp:" + std::to_string(enter->first_line) + ":3: error: 'seen$' undeclared\n";
    const DiagnosticSet set = ui::map_diagnostics(output, unit->map, "gen.cpp");
    REQUIRE(set.items().size() == 1);
    CHECK(set.items()[0].in_author_code);
    CHECK(set.items()[0].block == CodeBlock::StateEnter);
    CHECK(set.items()[0].owner == "idle");
    CHECK(set.items()[0].line == 1);  // the author's own first line

    SECTION("a line of OUR scaffolding in the same file is not in the author's code") {
        const DiagnosticSet ours = ui::map_diagnostics("gen.cpp:1:1: error: nope\n", unit->map,
                                                       "gen.cpp");
        CHECK_FALSE(ours.items()[0].in_author_code);
    }
}

TEST_CASE("a model with no code of its own needs no compiler and says so") {
    model::Model m = sample();  // its process models carry names and no bodies
    const ui::CompileReport r = ui::compile_model_code(m, "src_proc");
    CHECK(r.ok);
    CHECK_FALSE(r.carries_code);
    CHECK_FALSE(r.compiled);
    CHECK(r.headline.find("no code of its own") != std::string::npos);
}

TEST_CASE("a process model that is not in the document, and a table that cannot be read") {
    model::Model m = sample();
    const ui::CompileReport r = ui::compile_model_code(m, "nope");
    CHECK_FALSE(r.ok);
    REQUIRE(r.diagnostics.items().size() == 1);
    CHECK(r.diagnostics.items()[0].severity == DiagSeverity::Fatal);

    m.process_models.front().state_table =
        model::Value::compound({model::NamedValue{"fsm_version", model::Value::integer(99)}});
    const ui::CompileReport bad = ui::compile_model_code(m, "src_proc");
    CHECK_FALSE(bad.ok);
    CHECK(bad.headline.find("cannot be read") != std::string::npos);
}

TEST_CASE("a determinism finding is shown in the same vocabulary as a diagnostic") {
    // Not through `compile_model_code`, on purpose: the lint needs no compiler and the point of
    // the case is the placing, not the 1.5 s a compile would cost to reach it.
    const auto found = process::lint_determinism(authored("seen += (int)std::time(nullptr);\n"));
    REQUIRE_FALSE(found.empty());
    const ui::CodeDiagnostic as = ui::as_diagnostic(found.front());
    CHECK(as.in_author_code);
    CHECK(as.severity == DiagSeverity::Warning);
    CHECK(as.block == CodeBlock::StateEnter);
    CHECK(as.owner == "idle");
}

TEST_CASE("a REAL compiler's refusal lands on the author's block") {
    if (toolchain() == nullptr) {
        WARN("no C++ compiler on this machine: skipping the cases that need one");
        return;
    }
    const fs::path cache = fs::temp_directory_path() /
                           ("netlab_ui_diag_" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(cache, ec);

    ui::ModelCompileOptions opt;
    opt.include_dirs = model_include_path();
    opt.cache_dir = cache;

    SECTION("a typo in a state's enter block") {
        const model::Model m = document_with(authored("seen$ = 1;\n"));
        const ui::CompileReport r = ui::compile_model_code(m, "my_mac", opt);
        INFO(r.headline);
        CHECK_FALSE(r.ok);
        CHECK(r.compiled);
        REQUIRE_FALSE(r.diagnostics.empty());
        const auto in_enter = r.diagnostics.for_block(CodeBlock::StateEnter, "idle");
        REQUIRE_FALSE(in_enter.empty());
        CHECK(in_enter.front()->severity == DiagSeverity::Error);
        CHECK(in_enter.front()->line == 1);
        REQUIRE(r.diagnostics.worst_for_state("idle").has_value());
        CHECK(*r.diagnostics.worst_for_state("idle") == DiagSeverity::Error);
    }

    SECTION("a model whose code is code compiles, and the cache answers the second time") {
        const model::Model m = document_with(authored());
        const ui::CompileReport first = ui::compile_model_code(m, "my_mac", opt);
        INFO(first.headline);
        REQUIRE(first.ok);
        CHECK(first.compiled);
        CHECK(first.diagnostics.count(DiagSeverity::Error) == 0);
        const ui::CompileReport again = ui::compile_model_code(m, "my_mac", opt);
        CHECK(again.ok);
        CHECK_FALSE(again.compiled);
        CHECK(again.headline.find("from the cache") != std::string::npos);
    }

    fs::remove_all(cache, ec);
}
