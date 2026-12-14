// The generator (sim/docs/model-authoring.md section 3.2). It is a pure function from model to
// text, which is exactly why these tests need no compiler: they assert the text.
//
// What is NOT asserted here, deliberately: that the emitted unit compiles. That is phase 3's
// test, it needs a toolchain, and asserting it here would make this suite refuse to run on a
// machine with no compiler for the sake of a property the compiler itself proves.
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/process/generate.hpp"

using namespace netlab;
using namespace netlab::process;

namespace {

// A state with just a name. Written as a function rather than `StateDef{"a"}` because the struct
// is filled POSITIONALLY in this project and an aggregate with most of its fields left out is
// exactly the shape -Werror=missing-field-initializers exists to catch.
StateDef st(std::string name) {
    StateDef s;
    s.name = std::move(name);
    return s;
}

bool has(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

std::size_t count_of(std::string_view hay, std::string_view needle) {
    std::size_t n = 0;
    for (std::size_t i = hay.find(needle); i != std::string_view::npos;
         i = hay.find(needle, i + needle.size())) {
        ++n;
    }
    return n;
}

std::vector<std::string> lines_of(const std::string& s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '\n') {
            if (i != s.size() || i != start) out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}

// An authored model with something in every one of the six blocks and in every per-item place.
FsmDef authored() {
    FsmDef d;
    d.model = "my_mac";
    d.initial = "INIT";
    d.header_block = "#include <cstdio>\nstatic int shared_counter = 0;";
    d.function_block = "    int twice(int n) { return 2 * n; }";
    d.diagnostic_block = "    std::printf(\"seen %d\\n\", seen);";
    d.termination_block = "    shared_counter = seen;";
    d.state_vars = {"int seen", "double last_time"};
    d.temp_vars = {"int scratch"};

    StateDef init;
    init.name = "INIT";
    init.forced = true;
    init.enter_code = "seen = 0;\nlast_time = 0.0;";
    d.states.push_back(init);

    StateDef idle;
    idle.name = "idle";
    idle.enter_code = "++seen;";
    idle.exit_code = "scratch = twice(seen);";
    d.states.push_back(idle);

    TransitionDef t0;
    t0.from = "INIT";
    t0.to = "idle";
    t0.name = "tr_boot";
    d.transitions.push_back(t0);

    TransitionDef t1;
    t1.from = "idle";
    t1.to = "idle";
    t1.name = "tr_again";
    t1.condition_code = "return seen < 10;";
    t1.executive_code = "last_time = 1.0;";
    d.transitions.push_back(t1);
    return d;
}

}  // namespace

TEST_CASE("a name becomes a C++ identifier, and a name that cannot is refused") {
    CHECK(identifier_of("idle") == "idle");
    CHECK(identifier_of("WAIT_FOR_ACK") == "WAIT_FOR_ACK");
    CHECK(identifier_of("send packet") == "send_packet");
    CHECK(identifier_of("rx-0") == "rx_0");
    CHECK(identifier_of("2nd") == "_2nd");   // a leading digit is pushed along, not dropped
    CHECK(identifier_of("switch") == "switch_");  // a keyword is a reasonable name for a state
    CHECK(identifier_of("") == "_");

    FsmDef d;
    d.model = "***";
    d.states.push_back(st("a"));
    auto r = generate(d);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == GenErrc::BadModelName);
}

TEST_CASE("the author's code is emitted verbatim, once, in the method named for its owner") {
    const FsmDef d = authored();
    auto r = generate(d);
    REQUIRE(r.has_value());
    const std::string& src = r->source;

    CHECK(r->class_name == "my_mac");
    CHECK(r->register_name == "netlab_register_my_mac");

    // Every block's text is in the unit, and exactly once - a body emitted twice would run twice.
    for (std::string_view body : {std::string_view("static int shared_counter = 0;"),
                                  std::string_view("int twice(int n) { return 2 * n; }"),
                                  std::string_view("seen = 0;"), std::string_view("++seen;"),
                                  std::string_view("scratch = twice(seen);"),
                                  std::string_view("return seen < 10;"),
                                  std::string_view("last_time = 1.0;")}) {
        INFO(body);
        CHECK(count_of(src, body) == 1);
    }

    // Each body is inside the method named after its owner, and the methods are the ones the
    // table and the bindings name.
    CHECK(has(src, "void st_INIT_enter()"));
    CHECK(has(src, "void st_idle_exit()"));
    // INIT has no exit block, so no method is emitted for it: an empty one would be dead code
    // in the artefact, bound to nothing and called by nothing.
    CHECK_FALSE(has(src, "void st_INIT_exit()"));
    CHECK(has(src, "bool tr_tr_again_cond()"));
    CHECK(has(src, "void tr_tr_again_exec()"));
    CHECK(has(src, "b.exec(\"st_INIT_enter\", &my_mac::st_INIT_enter);"));
    CHECK(has(src, "b.cond(\"tr_tr_again_cond\", &my_mac::tr_tr_again_cond);"));

    // A state whose exit block is empty binds nothing for it, and the table keeps the "" the
    // model carried rather than inventing a name no method answers to.
    CHECK_FALSE(has(src, "st_INIT_exit\", &"));

    // The two blocks the kernel calls are definitions, not helpers.
    CHECK(has(src, "void my_mac::diagnostic()"));
    CHECK(has(src, "void my_mac::terminate()"));

    // The unit registers the model under the name the author gave it, not the identifier.
    CHECK(has(src, "extern \"C\" void netlab_register_my_mac("));
    CHECK(has(src, "reg.add<netlab::authored::my_mac>(\"my_mac\");"));
}

TEST_CASE("the table names the generated method where there is code, and the model's name where there is not") {
    FsmDef d;
    d.model = "m";
    StateDef s;
    s.name = "idle";
    s.enter_exec = "hand_written";  // a model that binds its own C++ method, with no body here
    d.states.push_back(s);
    StateDef t;
    t.name = "busy";
    t.enter_code = "int x = 1; (void)x;";
    d.states.push_back(t);

    auto r = generate(d);
    REQUIRE(r.has_value());
    // The bound name is the author's where the author wrote no body...
    CHECK(has(r->source, "process::StateDef{\"idle\", false, \"hand_written\", \"\""));
    // ...and the generated method's where they did, because that is the method that exists.
    CHECK(has(r->source, "process::StateDef{\"busy\", false, \"st_busy_enter\", \"\""));
}

TEST_CASE("a #line puts a compiler's diagnostic on the author's own line") {
    FsmDef d = authored();
    GenOptions opt;
    opt.origin = "models/my_mac.nlm";
    auto r = generate(d, opt);
    REQUIRE(r.has_value());

    // Every author block opens with a #line naming the model, and closes by handing the compiler
    // back our own file - without which every diagnostic AFTER a block would be reported against
    // the author's file at a line it does not have.
    CHECK(count_of(r->source, "#line 1 \"models/my_mac.nlm\"") >= 6);
    CHECK(count_of(r->source, "\"<generated>\"") >= 6);

    // The map resolves a generated line back to the block and the line the author typed.
    const std::vector<std::string> ls = lines_of(r->source);
    for (std::size_t i = 0; i < ls.size(); ++i) {
        if (ls[i] == "last_time = 0.0;") {
            const BlockSpan* s = r->map.at(i + 1);
            REQUIRE(s != nullptr);
            CHECK(s->kind == BlockKind::StateEnter);
            CHECK(s->owner == "INIT");
            CHECK(r->map.author_line(i + 1) == 2);  // the second line of that block
        }
        if (ls[i] == "return seen < 10;") {
            const BlockSpan* s = r->map.at(i + 1);
            REQUIRE(s != nullptr);
            CHECK(s->kind == BlockKind::TransitionCondition);
            CHECK(s->owner == "tr_again");
            CHECK(r->map.author_line(i + 1) == 1);
        }
    }

    // A line of OURS maps to nothing. If it mapped to a block, a diagnostic about generated
    // scaffolding would be shown to the author as an error in code they never wrote.
    for (std::size_t i = 0; i < ls.size(); ++i) {
        if (ls[i] == "class my_mac final : public process::Process {") {
            CHECK(r->map.at(i + 1) == nullptr);
            CHECK(r->map.author_line(i + 1) == 0);
        }
    }

    // Every span is a contiguous run of the author's text with nothing of ours inside it. The
    // author_line arithmetic is only correct because of this, so it is asserted rather than
    // assumed.
    for (const BlockSpan& s : r->map.spans) {
        REQUIRE(s.line_count > 0);
        REQUIRE(s.first_line + s.line_count - 1 <= ls.size());
        for (std::size_t l = s.first_line; l < s.first_line + s.line_count; ++l) {
            CHECK(r->map.at(l) == &s);
        }
    }
}

TEST_CASE("line directives can be switched off, and then nothing else changes about the blocks") {
    GenOptions off;
    off.line_directives = false;
    auto with = generate(authored());
    auto without = generate(authored(), off);
    REQUIRE(with.has_value());
    REQUIRE(without.has_value());
    CHECK_FALSE(has(without->source, "#line"));
    CHECK(has(without->source, "return seen < 10;"));
    CHECK(without->map.spans.size() == with->map.spans.size());
}

TEST_CASE("a byte that is not printable ASCII survives the table as the byte it was") {
    FsmDef d;
    d.model = "m";
    StateDef s;
    s.name = std::string("od\xc3\xa9");  // UTF-8; a state name may be in the author's language
    s.doc = "a\tb\"c\\d\n";
    s.enter_code = "int x = 1; (void)x;";  // so that a method is emitted to be named at all
    d.states.push_back(s);

    auto r = generate(d);
    REQUIRE(r.has_value());
    // The NAME goes out as bytes, escaped; the IDENTIFIER is sanitised, and they are different
    // things on purpose - the registry key must round-trip, the method name need only be legal.
    CHECK(has(r->source, "\\xc3\"\"\\xa9\"\""));
    // Two bytes, so two underscores: the sanitiser works on bytes, not on code points, and a
    // method name is not where the author's language is preserved - the table is.
    CHECK(identifier_of(s.name) == "od__");
    CHECK(has(r->source, "void st_od___enter()"));
    CHECK(has(r->source, "\"a\\tb\\\"c\\\\d\\n\""));
}

TEST_CASE("two names that generate one method are refused, with both named") {
    FsmDef d;
    d.model = "m";
    d.states.push_back(st("send packet"));
    d.states.push_back(st("send-packet"));
    auto r = generate(d);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == GenErrc::NameCollision);
    CHECK(has(r.error().message, "send packet"));
    CHECK(has(r.error().message, "send-packet"));
}

TEST_CASE("a transition carrying code with no name is refused rather than given one") {
    FsmDef d;
    d.model = "m";
    d.states.push_back(st("a"));
    TransitionDef t;
    t.from = "a";
    t.to = "a";
    t.condition_code = "return true;";
    d.transitions.push_back(t);  // no name
    auto r = generate(d);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == GenErrc::UnnamedCodeOwner);

    // An unnamed transition with NO code is fine - most transitions are.
    d.transitions[0].condition_code.clear();
    CHECK(generate(d).has_value());
}

TEST_CASE("a model with no name is refused, and an unnamed state too") {
    FsmDef d;
    d.states.push_back(st("a"));
    CHECK(generate(d).error().code == GenErrc::EmptyModelName);

    d.model = "m";
    d.states.push_back(st(""));
    CHECK(generate(d).error().code == GenErrc::EmptyStateName);
}

TEST_CASE("the generator is a pure function: the same model gives the same bytes") {
    const FsmDef d = authored();
    auto a = generate(d);
    auto b = generate(d);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(a->source == b->source);
    CHECK(a->map.spans.size() == b->map.spans.size());
}

TEST_CASE("a model that carries no code at all still generates, and binds nothing") {
    FsmDef d;
    d.model = "plain";
    StateDef s;
    s.name = "idle";
    s.enter_exec = "idle_enter";
    d.states.push_back(s);
    auto r = generate(d);
    REQUIRE(r.has_value());
    // bind() is emitted and empty: the model's executives are bound by its own C++, not by us.
    CHECK(has(r->source, "void plain::bind(process::Binder& b) {\n}"));
    CHECK(r->map.spans.empty());
}
