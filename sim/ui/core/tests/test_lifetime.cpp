// Who owns what, and for how long.
//
// Two kinds of mistake live here. The first is C++ ownership: this layer hands out pointers and
// references into things it owns, and a container that grows moves what it holds. The second is
// an operating-system resource: the run driver owns a process and a pipe, and both outlive a
// `return` unless something ends them.
#include <catch2/catch_test_macros.hpp>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "netlab/ui/commands.hpp"
#include "netlab/ui/document.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "netlab/ui/fsm_commands.hpp"
#include "netlab/ui/palette.hpp"
#include "netlab/ui/run_driver.hpp"
#include "sample.hpp"

namespace netlab::ui::test {
namespace {

std::size_t open_descriptors() {
    DIR* d = ::opendir("/proc/self/fd");
    if (d == nullptr) return 0;
    std::size_t n = 0;
    while (::readdir(d) != nullptr) ++n;
    ::closedir(d);
    return n;
}

model::Model library_named(const std::string& node_model) {
    model::Model m = sample();
    m.name = node_model;
    m.node_models[0].name = node_model;
    for (model::Node& n : m.nodes) n.node_model = node_model;
    return m;
}

// Per process: two builds of this suite can be running at once, and one of them rewriting the
// model or the script the other is running is a failure that is not in the code.
std::string scratch(const char* leaf) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        ("netlab_ui_core_lifetime_" + std::to_string(static_cast<long long>(::getpid())));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / leaf).string();
}

RunRequest long_run() {
    RunRequest r;
    r.exe = NETLAB_UI_SIM_EXE;
    r.model_path = scratch("lifetime.nlm");
    r.duration = SimTime::from_ms(3600 * 1000);
    r.progress = true;
    return r;
}

}  // namespace

TEST_CASE("a library's model stays where the palette said it was") {
    // A view does exactly this: it asks the palette which model an entry came out of, keeps that
    // while the user looks at the entry, and only then collects the import. Opening another
    // library in between must not take the first one's model away: `sources_` growing is not
    // something the caller can see or defend against.
    Palette p = Palette::from_document(library_named("station"));
    const PaletteEntry* entry = p.find(PaletteKind::NodeModel, "station");
    REQUIRE(entry != nullptr);
    const model::Model* source = p.source_model(*entry);
    REQUIRE(source != nullptr);

    for (int i = 0; i < 8; ++i) {
        p.add_library(library_named("extra" + std::to_string(i)), "lib" + std::to_string(i));
    }
    // Still the document's own model, with its own node model in it.
    CHECK(source->name == "station");
    CHECK(collect_node_model(*source, "station").has_value());

    // And a pointer taken to a library's model survives later libraries too.
    const PaletteEntry* first = p.find(PaletteKind::NodeModel, "extra0");
    REQUIRE(first != nullptr);
    const model::Model* lib0 = p.source_model(*first);
    REQUIRE(lib0 != nullptr);
    for (int i = 0; i < 8; ++i) {
        p.add_library(library_named("more" + std::to_string(i)), "more" + std::to_string(i));
    }
    CHECK(lib0->name == "extra0");
}

TEST_CASE("runs that are dropped without being polled cost nothing permanent") {
    REQUIRE(model::write_file(sample(), long_run().model_path).has_value());
    const std::size_t before = open_descriptors();

    SECTION("ten runs through one driver, each cancelled and never drained") {
        {
            RunProcess run;
            for (int i = 0; i < 10; ++i) {
                REQUIRE(run.start(long_run()).has_value());
                run.cancel(0);
                REQUIRE(run.wait(20000));
                CHECK(run.state() == RunState::Cancelled);
            }
        }
        CHECK(open_descriptors() <= before);
    }
    SECTION("ten drivers that go out of scope while their run is going") {
        for (int i = 0; i < 10; ++i) {
            RunProcess run;
            REQUIRE(run.start(long_run()).has_value());
            // No poll, no cancel, no wait: the destructor is the only thing that ends it.
        }
        CHECK(open_descriptors() <= before);
        // Nothing left to reap: a zombie would be the editor's child for ever.
        CHECK(::waitpid(-1, nullptr, WNOHANG) == -1);
        CHECK(errno == ECHILD);
    }
    SECTION("a run cancelled and then dropped before the signal lands") {
        for (int i = 0; i < 10; ++i) {
            RunProcess run;
            REQUIRE(run.start(long_run()).has_value());
            run.cancel(60000);  // a minute of grace that nobody will ever poll for
        }
        CHECK(open_descriptors() <= before);
        CHECK(::waitpid(-1, nullptr, WNOHANG) == -1);
        CHECK(errno == ECHILD);
    }
}

TEST_CASE("a drag is one undo step, not one per mouse event") {
    // `MoveNode::merge` existed and was tested, and nothing could reach it: `Document::run`
    // never collapsed anything, so a canvas issuing a move per mouse event got a hundred undo
    // entries and a hundred revalidations for one drag. `run_coalescing` is the way in.
    Document doc(sample());
    const model::Model before = doc.model();
    doc.mark_saved();

    REQUIRE(doc.run(std::make_unique<MoveNode>("a", 1.0, 1.0)) == EditError::Ok);
    for (int i = 2; i <= 100; ++i) {
        REQUIRE(doc.run_coalescing(std::make_unique<MoveNode>(
                    "a", static_cast<double>(i), static_cast<double>(i))) == EditError::Ok);
    }
    // One entry for the whole drag, and the model holds where the pointer ended.
    CHECK(doc.can_undo());
    CHECK(doc.undo_text() == "move a");
    CHECK(doc.model().nodes[0].x == 100.0);
    CHECK(doc.modified());
    // And undoing it goes back to where the drag STARTED, in one step.
    REQUIRE(doc.undo());
    CHECK(doc.model() == before);
    CHECK_FALSE(doc.can_undo());
    CHECK_FALSE(doc.modified());

    SECTION("a move of another object ends the gesture rather than being swallowed") {
        REQUIRE(doc.redo());
        REQUIRE(doc.run_coalescing(std::make_unique<MoveNode>("b", 7.0, 7.0)) == EditError::Ok);
        CHECK(doc.undo_text() == "move b");
        REQUIRE(doc.undo());
        CHECK(doc.model().nodes[0].x == 100.0);  // the drag of `a` is still there, intact
        REQUIRE(doc.undo());
        CHECK(doc.model() == before);
    }
    SECTION("a command of another kind is never absorbed") {
        REQUIRE(doc.redo());
        REQUIRE(doc.run_coalescing(std::make_unique<RenameNode>("a", "a2")) == EditError::Ok);
        CHECK(doc.undo_text() == "rename a to a2");
    }
    SECTION("coalescing with nothing on the stack is an ordinary edit") {
        Document fresh(sample());
        REQUIRE(fresh.run_coalescing(std::make_unique<MoveNode>("a", 4.0, 4.0)) == EditError::Ok);
        CHECK(fresh.can_undo());
        REQUIRE(fresh.undo());
        CHECK(fresh.model() == sample());
    }
    SECTION("a refused coalescing edit changes nothing at all") {
        const model::Model held = doc.model();
        CHECK(doc.run_coalescing(std::make_unique<MoveNode>("gone", 1.0, 1.0)) ==
              EditError::NoSuchObject);
        CHECK(doc.model() == held);
        CHECK(doc.run_coalescing(nullptr) == EditError::NoSuchObject);
        CHECK(doc.model() == held);
    }
}

TEST_CASE("a long session in the process editor does not grow without end") {
    // Each FSM command keeps the whole previous state table so that its revert cannot lose a
    // field a later encoding added. That is the right trade for one command and the wrong one
    // for ten thousand of them: measured at 334 KiB each on a 200-state machine.
    model::Model m;
    m.name = "fsm";
    process::FsmDef def;
    def.model = "p";
    for (int i = 0; i < 200; ++i) {
        def.states.push_back(
            process::StateDef{"state_number_" + std::to_string(i), false, "", "", ""});
    }
    def.initial = "state_number_0";
    model::ProcessModel pm;
    pm.name = "p";
    pm.state_table = encode_fsm(def);
    m.process_models = {pm};
    model::Scenario s;
    s.name = "base";
    s.seed = 1;
    s.duration = SimTime::from_ms(1);
    m.scenarios = {s};

    Document doc(std::move(m));
    CHECK(doc.history_budget() == kDefaultHistoryBudgetBytes);
    doc.set_history_budget(8u * 1024u * 1024u);
    doc.mark_saved();

    for (int i = 0; i < 2000; ++i) {
        REQUIRE(doc.run(std::make_unique<SetStateForced>("p", "state_number_7", i % 2 == 0)) ==
                EditError::Ok);
    }
    CHECK(doc.history_bytes() <= doc.history_budget());
    CHECK(doc.history_forgotten() > 0);
    // What was forgotten is the beginning. The end is still there, and undo still undoes.
    CHECK(doc.can_undo());
    const bool last_was_odd = 1999 % 2 != 0;
    CHECK(decode_fsm(doc.model().process_models[0])->states[7].forced == !last_was_odd);
    REQUIRE(doc.undo());
    CHECK(decode_fsm(doc.model().process_models[0])->states[7].forced == last_was_odd);
    // And a document that has forgotten the edit it was saved at must not call itself clean.
    while (doc.can_undo()) REQUIRE(doc.undo());
    CHECK(doc.modified());

    SECTION("a thousand ordinary edits forget nothing") {
        Document plain(sample());
        for (int i = 0; i < 1000; ++i) {
            REQUIRE(plain.run(std::make_unique<AddNode>("x" + std::to_string(i), "station",
                                                        1.0 * i, 0.0)) == EditError::Ok);
        }
        CHECK(plain.history_forgotten() == 0);
        CHECK(plain.history_bytes() < 1024u * 1024u);
        for (int i = 0; i < 1000; ++i) REQUIRE(plain.undo());
        CHECK(plain.model() == sample());
    }
}

TEST_CASE("the transcript of a talkative run does not grow without end") {
    // A simulation that prints a line per event, or a model under development with a print in a
    // loop, writes down the same pipe as the progress lines. An editor that keeps every byte of
    // a run that lasts all afternoon is an editor that runs out of memory because of it.
    // A script that says a great deal and then one last thing. It stands in for a model with a
    // print in a packet handler; `command_line()` puts "run" and the model path in front of it,
    // which the script ignores, exactly as a simulator would read them.
    const std::string script = scratch("talkative.sh");
    {
        std::ofstream out(script, std::ios::trunc);
        out << "#!/bin/sh\n"
               "i=0\n"
               "line=$(printf 'a%.0s' $(seq 1 200))\n"
               "while [ $i -lt 60000 ]; do echo \"$i $line\"; i=$((i+1)); done\n"
               "echo 'THE LAST THING IT SAID'\n";
    }
    REQUIRE(::chmod(script.c_str(), 0755) == 0);

    RunRequest r;
    r.exe = script;
    r.model_path = "unused";
    RunProcess run;
    REQUIRE(run.start(r).has_value());
    REQUIRE(run.wait(120000));
    CHECK(run.state() == RunState::Finished);
    // It said about 12 MB. What is kept is bounded, and both ends of it are still there: the
    // first line it printed and the last.
    CHECK(run.output().size() <= kMaxRunOutputBytes);
    CHECK(run.output_elided() > 0);
    CHECK(run.output().starts_with("0 aaa"));
    CHECK(run.output().find("THE LAST THING IT SAID") != std::string::npos);
    // And the cap is not a leak of its own: the same driver run again starts clean.
    RunRequest tiny = r;
    tiny.exe = "/bin/echo";
    REQUIRE(run.start(tiny).has_value());
    REQUIRE(run.wait(20000));
    CHECK(run.output_elided() == 0);
    CHECK(run.output().size() < 1024);
}

}  // namespace netlab::ui::test
