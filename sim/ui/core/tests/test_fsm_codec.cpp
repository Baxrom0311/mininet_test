// The seam between the process editor and the engine: a machine must survive the round trip
// through `ProcessModel::state_table`, both ways.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "netlab/model/io.hpp"
#include "netlab/process/fsm.hpp"
#include "netlab/ui/fsm_codec.hpp"
#include "sample.hpp"

using namespace netlab;
using netlab::ui::decode_fsm;
using netlab::ui::encode_fsm;
using netlab::ui::test::sample;
using netlab::ui::test::sample_fsm;

TEST_CASE("a machine survives the round trip to a state table and back") {
    const process::FsmDef def = sample_fsm();
    const model::Value table = encode_fsm(def);
    const auto back = decode_fsm(table);
    REQUIRE(back.has_value());

    // `FsmDef` has no `operator==`, so the comparison is written out - which is the point: a
    // field added to the engine's table and forgotten here shows up as a field this test does
    // not mention, and the next reader can see exactly what the encoding carries.
    CHECK(back->model == def.model);
    CHECK(back->initial == def.initial);
    CHECK(back->doc == def.doc);
    CHECK(back->subqueue_count == def.subqueue_count);
    REQUIRE(back->states.size() == def.states.size());
    for (std::size_t i = 0; i < def.states.size(); ++i) {
        CHECK(back->states[i].name == def.states[i].name);
        CHECK(back->states[i].forced == def.states[i].forced);
        CHECK(back->states[i].enter_exec == def.states[i].enter_exec);
        CHECK(back->states[i].exit_exec == def.states[i].exit_exec);
        CHECK(back->states[i].enter_code == def.states[i].enter_code);
        CHECK(back->states[i].exit_code == def.states[i].exit_code);
        CHECK(back->states[i].doc == def.states[i].doc);
    }
    REQUIRE(back->transitions.size() == def.transitions.size());
    for (std::size_t i = 0; i < def.transitions.size(); ++i) {
        CHECK(back->transitions[i].from == def.transitions[i].from);
        CHECK(back->transitions[i].to == def.transitions[i].to);
        CHECK(back->transitions[i].condition == def.transitions[i].condition);
        CHECK(back->transitions[i].executive == def.transitions[i].executive);
        CHECK(back->transitions[i].name == def.transitions[i].name);
    }
    REQUIRE(back->attributes.size() == def.attributes.size());
    for (std::size_t i = 0; i < def.attributes.size(); ++i) {
        CHECK(back->attributes[i].name == def.attributes[i].name);
        CHECK(back->attributes[i].default_value == def.attributes[i].default_value);
        CHECK(back->attributes[i].units == def.attributes[i].units);
        CHECK(back->attributes[i].doc == def.attributes[i].doc);
        CHECK(back->attributes[i].symbols == def.attributes[i].symbols);
    }
    CHECK(back->state_vars == def.state_vars);
    CHECK(back->temp_vars == def.temp_vars);
    CHECK(back->intrpts.begsim == def.intrpts.begsim);
    CHECK(back->intrpts.endsim == def.intrpts.endsim);
    CHECK(back->intrpts.failure == def.intrpts.failure);
    CHECK(back->intrpts.recovery == def.intrpts.recovery);
    CHECK(back->intrpts.interval == def.intrpts.interval);
    CHECK(back->intrpts.priority == def.intrpts.priority);
    CHECK(back->intrpts.super_priority == def.intrpts.super_priority);
}

TEST_CASE("the encoding is canonical: a decoded machine re-encodes to the same value") {
    // This is what makes `.nlm` a format two saved documents can be compared in: the same
    // machine must always produce the same state table, byte for byte.
    const model::Value table = encode_fsm(sample_fsm());
    const auto back = decode_fsm(table);
    REQUIRE(back.has_value());
    CHECK(encode_fsm(*back) == table);
}

TEST_CASE("every attribute default kind survives") {
    process::FsmDef def;
    def.states = {process::StateDef{"only", false, "", "", ""}};
    process::AttrDef i, d, s, o;
    i.name = "i";
    i.default_value = std::int64_t{-5};
    d.name = "d";
    d.default_value = 1.5;
    s.name = "s";
    s.default_value = std::string("text");
    o.name = "o";
    o.default_value = process::ObjId{42};
    def.attributes = {i, d, s, o};
    const auto back = decode_fsm(encode_fsm(def));
    REQUIRE(back.has_value());
    REQUIRE(back->attributes.size() == 4);
    CHECK(back->attributes[0].default_value == process::AttrValue{std::int64_t{-5}});
    CHECK(back->attributes[1].default_value == process::AttrValue{1.5});
    CHECK(back->attributes[2].default_value == process::AttrValue{std::string("text")});
    CHECK(back->attributes[3].default_value == process::AttrValue{process::ObjId{42}});
}

TEST_CASE("an empty state table is an empty machine, not a corrupt one") {
    // What a freshly created ProcessModel holds.
    const model::ProcessModel pm;
    const auto def = decode_fsm(pm);
    REQUIRE(def.has_value());
    CHECK(def->states.empty());
    CHECK(def->transitions.empty());
    CHECK(def->initial.empty());
}

TEST_CASE("a state table this build cannot read is refused with the path of the trouble") {
    SECTION("a version from the future") {
        model::Value table = encode_fsm(sample_fsm());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name == "fsm_version") nv.value = model::Value::integer(99);
        }
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "fsm_version");
        CHECK(def.error().to_string().find("99") != std::string::npos);
    }
    SECTION("a field of the wrong kind, named by its path") {
        model::Value table = encode_fsm(sample_fsm());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name != "states") continue;
            for (model::NamedValue& f : nv.value.items[1].fields) {
                if (f.name == "forced") f.value = model::Value::integer(1);
            }
        }
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "states[1].forced");
    }
    SECTION("a missing list") {
        model::Value table = encode_fsm(sample_fsm());
        std::erase_if(table.fields,
                      [](const model::NamedValue& nv) { return nv.name == "transitions"; });
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "transitions");
    }
    SECTION("an interrupt mode that is not one") {
        model::Value table = encode_fsm(sample_fsm());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name != "intrpts") continue;
            for (model::NamedValue& f : nv.value.fields) {
                if (f.name == "failure") f.value = model::Value::string("sometimes");
            }
        }
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "intrpts.failure");
    }
    SECTION("something that is not a compound at all") {
        const auto def = decode_fsm(model::Value::integer(3));
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path.empty());
    }
}

TEST_CASE("a state table the codec wrote is one the model format accepts") {
    // The encoding has to live inside a `.nlm`, which means it has to pass the loader's value
    // rules: no empty names in a compound, nesting inside the depth limit, finite doubles.
    model::Model m = sample();
    m.process_models.front().state_table = encode_fsm(sample_fsm());
    const auto ok = model::validate(m);
    CHECKED_IF(!ok.has_value()) { FAIL(ok.error().to_string()); }
    REQUIRE(ok.has_value());

    // And it survives the writer and the loader, which is the real round trip: a value tree that
    // cannot be written is one the editor could build and never save.
    const auto bytes = model::write(m);
    REQUIRE(bytes.has_value());
    const auto loaded = model::load(*bytes);
    REQUIRE(loaded.has_value());
    const auto back = decode_fsm(loaded->process_models.front());
    REQUIRE(back.has_value());
    CHECK(encode_fsm(*back) == encode_fsm(sample_fsm()));
}

TEST_CASE("a machine the codec round-tripped still compiles and runs in the engine") {
    // The seam's real test. The editor saves a state table; the engine has to be able to compile
    // the machine that comes back out of it and run it with the transitions in the order they
    // were drawn. The conditions and executives are bound as plain functions here, which is also
    // how a generated process model will bind them: nothing in the codec assumes a name is a C++
    // identifier a programmer chose.
    process::FsmDef def = sample_fsm();
    const auto back = decode_fsm(encode_fsm(def));
    REQUIRE(back.has_value());

    std::vector<std::string> ran;
    bool ready = false;
    process::Binder b(nullptr);
    for (const char* name : {"enter_init", "enter_idle", "exit_idle", "enter_send", "count_it"}) {
        b.exec(name, [&ran, name] { ran.emplace_back(name); });
    }
    b.cond("packet_ready", [&ready] { return ready; });

    auto engine = process::FsmEngine::compile(*back, b);
    REQUIRE(engine.has_value());

    // First invocation: `init` is forced, so it runs and leaves at once, and the machine blocks
    // in the unforced `idle`.
    REQUIRE(engine->invoke().has_value());
    CHECK(engine->state_name() == "idle");
    CHECK(ran == std::vector<std::string>{"enter_init", "enter_idle"});

    // With the condition false, the default transition out of `idle` is the one taken, and it
    // comes back to `idle`.
    REQUIRE(engine->invoke().has_value());
    CHECK(engine->state_name() == "idle");

    // With it true, the first transition whose condition holds wins: `idle` -> `send`, whose
    // executive runs, and `send` is forced so the machine comes back to `idle` in the same
    // invocation.
    ready = true;
    ran.clear();
    REQUIRE(engine->invoke().has_value());
    CHECK(engine->state_name() == "idle");
    CHECK(ran == std::vector<std::string>{"exit_idle", "count_it", "enter_send", "enter_idle"});
}


// ------------------------------------------------------------------------------------------
// State-table version 2: the user's code.
//
// The engine binds a state's executive BY NAME and never reads a body, so these fields are
// cargo as far as `FsmEngine` is concerned. They still have to survive the round trip exactly,
// because the generator (sim/docs/model-authoring.md) reads them to emit the methods those
// names then refer to - and a body that comes back changed is a program that comes back
// changed.
// ------------------------------------------------------------------------------------------

namespace {

// A machine with code in every place that can hold it, including the characters a format is
// most likely to mangle: newlines, tabs, quotes, braces and a non-ASCII byte.
process::FsmDef authored_machine() {
    process::FsmDef d;
    d.model = "authored";
    d.initial = "idle";
    d.header_block = "#include <cstdint>\n// a header block\n";
    d.function_block = "static int twice(int x) { return 2 * x; }\n";
    d.diagnostic_block = "printf(\"seen %d\\n\", packets_seen);";
    d.termination_block = "/* nothing to free */";
    d.state_vars = {"int packets_seen", "double last_arrival"};
    d.temp_vars = {"int i"};

    process::StateDef idle;
    idle.name = "idle";
    idle.enter_exec = "enter_idle";
    idle.enter_code = "packets_seen = 0;\n\tprintf(\"idle: \\\"start\\\"\\n\");\n";
    idle.exit_exec = "exit_idle";
    idle.exit_code = "/* \xc3\xbc */ last_arrival = op_sim_time();";
    process::StateDef send;
    send.name = "send";
    send.forced = true;
    send.enter_exec = "enter_send";
    send.enter_code = "if (packets_seen > 0) { twice(packets_seen); }";
    d.states = {idle, send};

    process::TransitionDef tr;
    tr.from = "idle";
    tr.to = "send";
    tr.condition = "READY";
    tr.condition_code = "return packets_seen > 0;";
    tr.executive = "count_it";
    tr.executive_code = "++packets_seen;";
    tr.name = "tr_0";
    d.transitions = {tr};
    return d;
}

std::int64_t version_of(const model::Value& table) {
    for (const model::NamedValue& nv : table.fields) {
        if (nv.name == "fsm_version") return nv.value.i;
    }
    return -1;
}

// Drops the version-2 fields and relabels the table as version 1 - what a document written
// before authoring existed actually looks like.
model::Value as_version_1(model::Value table) {
    static const std::vector<std::string> gone = {"header_block", "function_block",
                                                  "diagnostic_block", "termination_block"};
    static const std::vector<std::string> gone_per_item = {"enter_code",     "exit_code",
                                                           "condition_code", "executive_code",
                                                           "x",              "y",
                                                           "has_position"};
    auto strip = [](std::vector<model::NamedValue>& fields, const std::vector<std::string>& names) {
        std::erase_if(fields, [&](const model::NamedValue& f) {
            return std::find(names.begin(), names.end(), f.name) != names.end();
        });
    };
    strip(table.fields, gone);
    for (model::NamedValue& nv : table.fields) {
        if (nv.name == "fsm_version") nv.value = model::Value::integer(1);
        if (nv.name == "states" || nv.name == "transitions") {
            for (model::Value& it : nv.value.items) strip(it.fields, gone_per_item);
        }
    }
    return table;
}

// Relabels a table as version 2 and drops the version-3 fields: what a document written after
// authoring and before stored geometry actually looks like.
model::Value as_version_2(model::Value table) {
    static const std::vector<std::string> gone_per_state = {"x", "y", "has_position"};
    for (model::NamedValue& nv : table.fields) {
        if (nv.name == "fsm_version") nv.value = model::Value::integer(2);
        if (nv.name != "states") continue;
        for (model::Value& it : nv.value.items) {
            std::erase_if(it.fields, [](const model::NamedValue& f) {
                return std::find(gone_per_state.begin(), gone_per_state.end(), f.name) !=
                       gone_per_state.end();
            });
        }
    }
    return table;
}

}  // namespace

TEST_CASE("the user's code survives the round trip byte for byte") {
    const process::FsmDef def = authored_machine();
    const model::Value table = encode_fsm(def);
    CHECK(version_of(table) == ui::kFsmEncodingVersion);
    CHECK(ui::kFsmEncodingVersion == 3);

    const auto back = decode_fsm(table);
    REQUIRE(back.has_value());
    CHECK(back->header_block == def.header_block);
    CHECK(back->function_block == def.function_block);
    CHECK(back->diagnostic_block == def.diagnostic_block);
    CHECK(back->termination_block == def.termination_block);
    REQUIRE(back->states.size() == 2);
    CHECK(back->states[0].enter_code == def.states[0].enter_code);
    CHECK(back->states[0].exit_code == def.states[0].exit_code);
    CHECK(back->states[1].enter_code == def.states[1].enter_code);
    CHECK(back->states[1].exit_code.empty());
    REQUIRE(back->transitions.size() == 1);
    CHECK(back->transitions[0].condition_code == def.transitions[0].condition_code);
    CHECK(back->transitions[0].executive_code == def.transitions[0].executive_code);

    // The names the engine binds are untouched by any of this: a body is cargo beside its name,
    // never a replacement for it.
    CHECK(back->states[0].enter_exec == "enter_idle");
    CHECK(back->transitions[0].condition == "READY");

    // Canonical: the same machine encodes to the same value, which is what a diff of two saved
    // documents depends on.
    CHECK(encode_fsm(*back) == table);
}

TEST_CASE("a state table written before authoring existed still reads") {
    const model::Value v1 = as_version_1(encode_fsm(authored_machine()));
    REQUIRE(version_of(v1) == 1);

    const auto back = decode_fsm(v1);
    REQUIRE(back.has_value());

    // Everything version 1 carried is there...
    CHECK(back->model == "authored");
    REQUIRE(back->states.size() == 2);
    CHECK(back->states[0].enter_exec == "enter_idle");
    CHECK(back->states[1].forced);
    REQUIRE(back->transitions.size() == 1);
    CHECK(back->transitions[0].condition == "READY");
    CHECK(back->state_vars.size() == 2);

    // ...and every code field is empty, because that is what their absence MEANS in a version-1
    // document - a machine whose behaviour was compiled in, not written.
    CHECK(back->header_block.empty());
    CHECK(back->function_block.empty());
    CHECK(back->diagnostic_block.empty());
    CHECK(back->termination_block.empty());
    CHECK(back->states[0].enter_code.empty());
    CHECK(back->states[0].exit_code.empty());
    CHECK(back->transitions[0].condition_code.empty());
    CHECK(back->transitions[0].executive_code.empty());

    // ...and so is every state's position, because version 1 has no such field either: the
    // machine is unplaced, which is what `ui::layout_fsm` answers for.
    CHECK_FALSE(back->states[0].has_position);
    CHECK_FALSE(back->states[1].has_position);

    // Reading an old document and saving it writes the current version. The machine is the same
    // machine; only the shape it is stored in moves forward.
    CHECK(version_of(encode_fsm(*back)) == 3);
}

TEST_CASE("a version-2 table missing a code field is refused, not patched") {
    SECTION("a state without enter_code") {
        model::Value table = encode_fsm(authored_machine());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name != "states") continue;
            std::erase_if(nv.value.items[0].fields,
                          [](const model::NamedValue& f) { return f.name == "enter_code"; });
        }
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "states[0].enter_code");
    }
    SECTION("a table without function_block") {
        model::Value table = encode_fsm(authored_machine());
        std::erase_if(table.fields,
                      [](const model::NamedValue& f) { return f.name == "function_block"; });
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "function_block");
    }
    SECTION("a code field of the wrong kind") {
        model::Value table = encode_fsm(authored_machine());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name != "transitions") continue;
            for (model::NamedValue& f : nv.value.items[0].fields) {
                if (f.name == "executive_code") f.value = model::Value::integer(7);
            }
        }
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "transitions[0].executive_code");
    }
}

// --- version 3: where each state is drawn ---------------------------------------------------
//
// `sim/docs/model-authoring.md` 4a. The rule is the one version 2 established: read the old,
// write the new, and a version that SHOULD carry a field and does not is refused, not patched.

TEST_CASE("a state's position survives the round trip, and the bytes stay canonical") {
    process::FsmDef def = authored_machine();
    def.states[0].x = -120.5;
    def.states[0].y = 64.25;
    def.states[0].has_position = true;
    // The second is placed at the ORIGIN, which no sentinel coordinate could have expressed...
    def.states[1].x = 0.0;
    def.states[1].y = 0.0;
    def.states[1].has_position = true;

    const model::Value table = encode_fsm(def);
    CHECK(version_of(table) == 3);
    const auto back = decode_fsm(table);
    REQUIRE(back.has_value());
    CHECK(back->states[0].has_position);
    CHECK(back->states[0].x == -120.5);
    CHECK(back->states[0].y == 64.25);
    CHECK(back->states[1].has_position);
    CHECK(back->states[1].x == 0.0);
    CHECK(encode_fsm(*back) == table);

    // ... and one that is not placed at all round-trips as not placed, which is the other half of
    // "optional per state".
    process::FsmDef half = def;
    half.states[1].has_position = false;
    const auto half_back = decode_fsm(encode_fsm(half));
    REQUIRE(half_back.has_value());
    CHECK(half_back->states[0].has_position);
    CHECK_FALSE(half_back->states[1].has_position);
    CHECK(encode_fsm(*half_back) == encode_fsm(half));
}

TEST_CASE("a state table written before positions existed reads with every state unplaced") {
    process::FsmDef def = authored_machine();
    def.states[0].x = 7.0;
    def.states[0].has_position = true;
    const model::Value v2 = as_version_2(encode_fsm(def));
    REQUIRE(version_of(v2) == 2);

    const auto back = decode_fsm(v2);
    REQUIRE(back.has_value());
    // Everything version 2 carried is there, including the code...
    CHECK(back->states[0].enter_code == def.states[0].enter_code);
    CHECK(back->header_block == def.header_block);
    // ... and no state has a position, because that is what the absence of the field MEANS in a
    // version-2 document: a machine nobody has arranged. `ui::layout_fsm` answers for it.
    CHECK_FALSE(back->states[0].has_position);
    CHECK(back->states[0].x == 0.0);
    CHECK_FALSE(back->states[1].has_position);
    // Saving it writes version 3.
    CHECK(version_of(encode_fsm(*back)) == 3);
}

TEST_CASE("a version-3 table missing a position field is refused, not patched") {
    const std::vector<std::string> fields = {"x", "y", "has_position"};
    for (const std::string& drop : fields) {
        model::Value table = encode_fsm(authored_machine());
        for (model::NamedValue& nv : table.fields) {
            if (nv.name != "states") continue;
            std::erase_if(nv.value.items[1].fields,
                          [&](const model::NamedValue& f) { return f.name == drop; });
        }
        INFO("dropped " << drop);
        const auto def = decode_fsm(table);
        REQUIRE_FALSE(def.has_value());
        CHECK(def.error().path == "states[1]." + drop);
    }
}

TEST_CASE("a position of the wrong kind is refused by name") {
    model::Value table = encode_fsm(authored_machine());
    for (model::NamedValue& nv : table.fields) {
        if (nv.name != "states") continue;
        for (model::NamedValue& f : nv.value.items[0].fields) {
            if (f.name == "x") f.value = model::Value::string("over there");
        }
    }
    const auto def = decode_fsm(table);
    REQUIRE_FALSE(def.has_value());
    CHECK(def.error().path == "states[0].x");
    CHECK(def.error().message.find("double") != std::string::npos);
}
