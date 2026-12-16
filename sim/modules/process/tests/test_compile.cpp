// Compile and load (sim/docs/model-authoring.md section 3.3): an authored model becomes a shared
// object, the shared object is opened, and the model runs.
//
// HOW THESE TESTS ARE GUARDED. Everything here that needs a C++ compiler asks for one first and
// SKIPs when there is none, so the suite passes on a machine with no toolchain - which is the
// promise section 4 of the design makes about the simulator half of this product. The cases that
// need no compiler (the policy when there is none, the determinism lint, which models carry code
// at all) are not guarded and run everywhere.
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/process/compile.hpp"
#include "netlab/process/models.hpp"
#include "netlab/process/module.hpp"

using namespace netlab;
using namespace netlab::process;

namespace fs = std::filesystem;

namespace {

bool has(std::string_view hay, std::string_view needle) {
    return hay.find(needle) != std::string_view::npos;
}

// What went wrong, for an INFO: the message and the compiler's own output. A compile that fails
// in a test is worth reading in full, because the test is then about either the model or the
// flags, and the two look nothing alike.
template <class T>
std::string why_not(const std::expected<T, LoadError>& e) {
    return e.has_value() ? std::string() : e.error().message + "\n" + e.error().output;
}

// The include path this source tree has, handed in by CMake. A shipped product reads
// NETLAB_MODEL_INCLUDE_PATH instead; nothing of this machine is baked into the library.
std::vector<fs::path> test_include_path() {
    std::vector<fs::path> out;
    std::string s = NETLAB_MODEL_TEST_INCLUDE_PATH;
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

const Toolchain* toolchain() {
    static const std::expected<Toolchain, LoadError> tc = find_toolchain();
    return tc ? &*tc : nullptr;
}

// A cache of its own per case, so that a from_cache assertion is about this test's compile and
// not about something another run left behind.
struct ScratchCache {
    fs::path dir;
    explicit ScratchCache(std::string_view name) {
        dir = fs::temp_directory_path() /
              ("netlab_model_cache_" + std::string(name) + "_" + std::to_string(::getpid()));
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    ~ScratchCache() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    ScratchCache(const ScratchCache&) = delete;
    ScratchCache& operator=(const ScratchCache&) = delete;
};

CompileOptions opts_for(const ScratchCache& c) {
    CompileOptions o;
    o.cache_dir = c.dir;
    o.include_dirs = test_include_path();
    o.gen.origin = "test.nlm";
    if (const Toolchain* tc = toolchain()) o.toolchain = *tc;
    return o;
}

// The model under test, and it is a real one: it registers two statistics, draws from the
// process's own generator, counts in a state variable and in a temporary, sends a packet on an
// output stream, writes a scalar from its termination block and prints from its diagnostic one.
// Every block of the six carries something.
FsmDef counter_model(std::string name = "authored_counter") {
    FsmDef d;
    d.model = std::move(name);
    d.initial = "INIT";
    d.intrpts.begsim = true;  // something has to start it
    d.header_block =
        "#include <utility>\n"
        "namespace kp = netlab::process::kp;";
    d.function_block =
        "    double next_gap() { return 0.5 + rng().uniform01(); }\n"
        "    double at_next() { return kp::op_sim_time_sec().value_or(0.0) + next_gap(); }";
    d.state_vars = {"int seen", "netlab::process::Stathandle seen_stat",
                    "netlab::process::Stathandle scratch_stat"};
    d.temp_vars = {"int scratch"};
    d.diagnostic_block = "    (void)kp::op_prg_odb_print_major(\"seen=\" + std::to_string(seen));";
    d.termination_block =
        "    (void)kp::op_stat_scalar_write(\"authored.seen\", static_cast<double>(seen));";

    StateDef init;
    init.name = "INIT";
    init.forced = true;
    init.enter_code =
        "    if (auto h = kp::op_stat_reg(\"Authored.Seen\", netlab::process::kStatIndexNone,\n"
        "                                 netlab::process::StatScope::Local)) seen_stat = *h;\n"
        "    if (auto h = kp::op_stat_reg(\"Authored.Scratch\", netlab::process::kStatIndexNone,\n"
        "                                 netlab::process::StatScope::Local)) scratch_stat = *h;\n"
        "    (void)kp::op_intrpt_schedule_self(at_next(), 1);";
    d.states.push_back(init);

    StateDef idle;
    idle.name = "idle";
    // The exit executive of an unforced state is what runs when its next interrupt arrives.
    idle.exit_code =
        "    ++seen;\n"
        "    ++scratch;\n"
        "    (void)kp::op_stat_write(seen_stat, static_cast<double>(seen));\n"
        "    (void)kp::op_stat_write(scratch_stat, static_cast<double>(scratch));\n"
        "    if (auto pk = kp::op_pk_create(1024)) (void)kp::op_pk_send(std::move(*pk), 0);\n"
        "    (void)kp::op_intrpt_schedule_self(at_next(), 1);";
    d.states.push_back(idle);

    TransitionDef boot;
    boot.from = "INIT";
    boot.to = "idle";
    boot.name = "tr_boot";
    d.transitions.push_back(boot);

    TransitionDef tick;
    tick.from = "idle";
    tick.to = "idle";
    tick.name = "tr_tick";
    d.transitions.push_back(tick);
    return d;
}

}  // namespace

TEST_CASE("which models need a compiler at all", "[authoring]") {
    FsmDef plain;
    plain.model = "plain";
    StateDef s;
    s.name = "idle";
    s.enter_exec = "idle_enter";  // a model that binds its own compiled-in C++
    plain.states.push_back(s);
    CHECK_FALSE(carries_code(plain));

    CHECK(carries_code(counter_model()));

    FsmDef one_line = plain;
    one_line.states[0].enter_code = "seen = 0;";
    CHECK(carries_code(one_line));
}

TEST_CASE("with no compiler the whole set is refused, naming every model that needed one",
          "[authoring]") {
    // The decision of sim/docs/model-authoring.md section 6 item 3: a document whose models carry
    // code, opened where there is no compiler, refuses the RUN - it does not run the models that
    // happen to need no compilation and leave the rest as holes in the network.
    const FsmDef a = counter_model("needs_a_compiler");
    FsmDef b = counter_model("also_needs_one");
    FsmDef plain;
    plain.model = "plain";
    StateDef s;
    s.name = "idle";
    plain.states.push_back(s);

    ProcessModelRegistry reg;
    CompileOptions o;
    o.include_dirs = test_include_path();
    // A toolchain that cannot exist. find_toolchain() looks at NETLAB_MODEL_CXX first, so this is
    // how the no-compiler machine is simulated on a machine that has one.
    o.toolchain.reset();
    ::setenv("NETLAB_MODEL_CXX", "/nonexistent/no-such-compiler", 1);
    const char* old_cxx = std::getenv("CXX");
    const std::string saved_cxx = old_cxx != nullptr ? old_cxx : "";
    ::setenv("CXX", "/nonexistent/no-such-compiler-either", 1);
    // PATH emptied so that `c++`, `g++` and `clang++` cannot be found either.
    const char* old_path = std::getenv("PATH");
    const std::string saved_path = old_path != nullptr ? old_path : "";
    ::setenv("PATH", "/nonexistent", 1);

    auto r = load_models({&a, &plain, &b}, reg, o);

    ::unsetenv("NETLAB_MODEL_CXX");
    if (saved_cxx.empty()) {
        ::unsetenv("CXX");
    } else {
        ::setenv("CXX", saved_cxx.c_str(), 1);
    }
    ::setenv("PATH", saved_path.c_str(), 1);

    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == LoadErrc::NoCompiler);
    // The message says what is missing, what was tried, and which models it was needed for.
    CHECK(has(r.error().message, "no-such-compiler"));
    CHECK(has(r.error().message, "needs_a_compiler"));
    CHECK(has(r.error().message, "also_needs_one"));
    CHECK(has(r.error().message, "NETLAB_MODEL_CXX"));
    // Nothing was registered: the registry is exactly as it was, so a caller that reports the
    // error and stops cannot accidentally run a network with holes in it.
    CHECK(reg.names().empty());

    // ...and a set with no authored model in it needs no compiler and is not refused.
    auto none = load_models({&plain}, reg, o);
    REQUIRE(none.has_value());
    CHECK(none->empty());
}

TEST_CASE("an empty include path is a configuration mistake with its own message", "[authoring]") {
    // Not left to the compiler: with no include path the unit fails on its first `#include` with a
    // diagnostic about a file the author never wrote.
    ScratchCache cache("noinc");
    CompileOptions o;
    o.cache_dir = cache.dir;
    o.include_dirs.clear();
    if (const Toolchain* tc = toolchain()) o.toolchain = *tc;
    ::unsetenv("NETLAB_MODEL_INCLUDE_PATH");
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    auto r = compile_model(counter_model(), o);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == LoadErrc::NoIncludePath);
    CHECK(has(r.error().message, "NETLAB_MODEL_INCLUDE_PATH"));
}

TEST_CASE("an authored model compiles, loads and runs", "[authoring][toolchain]") {
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    ScratchCache cache("run");
    const FsmDef def = counter_model();

    Network net({.seed = 99, .partitions = 1, .threads = 1});
    models::register_std_models(net.models());
    auto loaded = load_model(def, net.models(), opts_for(cache));
    INFO(why_not(loaded));
    REQUIRE(loaded.has_value());
    CHECK(loaded->valid());
    CHECK(loaded->model() == "authored_counter");
    CHECK(fs::exists(loaded->artefact().artefact));
    REQUIRE(net.models().find("authored_counter") != nullptr);

    const ObjId n_src = *net.add_node("src", 0);
    const ObjId n_dst = *net.add_node("dst", 0);
    ModuleAttrs sa;
    sa.process_model = "authored_counter";
    const ObjId src = *net.add_module(n_src, "gen", ModuleKind::Processor, sa);
    ModuleAttrs ka;
    ka.process_model = "sink";
    const ObjId sink = *net.add_module(n_dst, "sink", ModuleKind::Processor, ka);
    (void)net.add_stream(src, sink, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = SimTime::from_ms(1)});

    REQUIRE(net.run_until(SimTime::from_seconds(100)).has_value());
    CHECK(net.errors().empty());

    // The author's own statistic exists and counted.
    const std::vector<Sample>* seen = net.local_stat(src, "Authored.Seen");
    REQUIRE(seen != nullptr);
    CHECK(seen->size() > 50);
    CHECK(seen->back().value == static_cast<double>(seen->size()));  // 1, 2, 3, ... n

    // A TEMPORARY does not survive an invocation, and a state variable does. Both are counted by
    // the same `++` in the same block, so this is the deviation of section 3.2 closed.
    const std::vector<Sample>* scratch = net.local_stat(src, "Authored.Scratch");
    REQUIRE(scratch != nullptr);
    REQUIRE(scratch->size() == seen->size());
    for (const Sample& s : *scratch) CHECK(s.value == 1.0);

    // The packets the author's code sent arrived at a model compiled into this build.
    const std::vector<Sample>* got = net.local_stat(sink, "Traffic Sink.Traffic Received (packets)");
    REQUIRE(got != nullptr);
    CHECK(got->size() == seen->size());

    // The TERMINATION block ran, once, at the end of the run.
    const std::vector<ScalarRecord> scalars = net.scalars();
    std::size_t written = 0;
    for (const ScalarRecord& s : scalars) {
        if (s.name == "authored.seen") {
            ++written;
            CHECK(s.value == static_cast<double>(seen->size()));
        }
    }
    CHECK(written == 1);

    // ...and the DIAGNOSTIC block runs when something asks for it, and not otherwise.
    for (const std::string& l : net.logs()) CHECK_FALSE(has(l, "seen="));
    REQUIRE(net.diagnose(src).has_value());
    bool printed = false;
    for (const std::string& l : net.logs()) {
        if (has(l, "seen=" + std::to_string(seen->size()))) printed = true;
    }
    CHECK(printed);
}

TEST_CASE("loading over a model that is already registered is refused, not ignored",
          "[authoring][toolchain]") {
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    ScratchCache cache("dup");
    const CompileOptions o = opts_for(cache);

    ProcessModelRegistry reg;
    REQUIRE(load_model(counter_model(), reg, o).has_value());
    // The second load of the same name would leave the run using the FIRST registration - the old
    // build of the model during an editing loop - because that is what the registry does with a
    // duplicate. It is refused where it can be seen instead.
    auto again = load_model(counter_model(), reg, o);
    REQUIRE_FALSE(again.has_value());
    CHECK(again.error().code == LoadErrc::AlreadyRegistered);

    // The same is true of a name this product already uses: an author who calls their model
    // `sink` is told, rather than silently running the one compiled in.
    ProcessModelRegistry std_reg;
    models::register_std_models(std_reg);
    auto clash = load_model(counter_model("sink"), std_reg, o);
    REQUIRE_FALSE(clash.has_value());
    CHECK(clash.error().code == LoadErrc::AlreadyRegistered);
    CHECK(has(clash.error().message, "sink"));
}

TEST_CASE("the cache answers for a model whose code did not change", "[authoring][toolchain]") {
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    ScratchCache cache("key");
    const CompileOptions o = opts_for(cache);
    const FsmDef def = counter_model();

    auto first = compile_model(def, o);
    INFO(why_not(first));
    REQUIRE(first.has_value());
    CHECK_FALSE(first->from_cache);
    CHECK(first->compile_seconds > 0);

    auto second = compile_model(def, o);
    REQUIRE(second.has_value());
    CHECK(second->from_cache);
    CHECK(second->key == first->key);
    CHECK(second->artefact == first->artefact);
    CHECK(second->compile_seconds == 0);

    // One character of the author's code is a different artefact.
    FsmDef changed = def;
    changed.states[1].exit_code += "\n    ++seen;";
    auto third = compile_model(changed, o);
    REQUIRE(third.has_value());
    CHECK(third->key != first->key);
    CHECK_FALSE(third->from_cache);

    // And so is a different compiler, or a different flag, without a line of the model changing.
    // The flags are in the key because an artefact built with other sanitizers than the host's
    // either is not checked by them or will not load at all (section 3.3 of the design).
    Toolchain other_compiler = *o.toolchain;
    other_compiler.identity = "some other compiler 1.0";
    Toolchain other_flags = *o.toolchain;
    other_flags.flags.emplace_back("-DEXTRA");
    CHECK(cache_key("x", *o.toolchain, o.include_dirs) !=
          cache_key("x", other_compiler, o.include_dirs));
    CHECK(cache_key("x", *o.toolchain, o.include_dirs) !=
          cache_key("x", other_flags, o.include_dirs));
}

TEST_CASE("a broken block is reported against that block, not against generated scaffolding",
          "[authoring][toolchain]") {
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    ScratchCache cache("broken");
    FsmDef def = counter_model("broken_model");
    def.states[1].exit_code = "    seen = ;";  // a syntax error, in a known block

    auto r = compile_model(def, opts_for(cache));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == LoadErrc::CompileFailed);
    // The compiler quotes the `#line` file name the generator gave the block, which is what
    // phase 3.4 maps back to a place in the editor. 3.3 only has to carry it out verbatim.
    CHECK(has(r.error().output, "test.nlm/idle.exit"));
    CHECK(r.error().model == "broken_model");
}

TEST_CASE("an authored model's run is bit-identical across partitions and threads",
          "[authoring][toolchain][determinism]") {
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    ScratchCache cache("determinism");
    const CompileOptions o = opts_for(cache);
    const FsmDef def = counter_model();

    struct Result {
        std::vector<Sample> seen, received;
        std::vector<double> scalars;
        std::size_t errors = 0;
    };
    auto run = [&](std::uint32_t parts, std::uint32_t threads) {
        Network net({.seed = 99, .partitions = parts, .threads = threads});
        models::register_std_models(net.models());
        auto loaded = load_model(def, net.models(), o);
        INFO(why_not(loaded));
        REQUIRE(loaded.has_value());
        const ObjId n_src = *net.add_node("src", 0);
        const ObjId n_dst = *net.add_node("dst", parts > 1 ? 1u : 0u);
        ModuleAttrs sa;
        sa.process_model = "authored_counter";
        const ObjId src = *net.add_module(n_src, "gen", ModuleKind::Processor, sa);
        ModuleAttrs ka;
        ka.process_model = "sink";
        const ObjId sink = *net.add_module(n_dst, "sink", ModuleKind::Processor, ka);
        (void)net.add_stream(src, sink,
                             StreamAttrs{.src_index = 0, .dest_index = 0, .delay = SimTime::from_ms(1)});
        REQUIRE(net.run_until(SimTime::from_seconds(200)).has_value());
        Result r;
        r.errors = net.errors().size();
        if (const auto* s = net.local_stat(src, "Authored.Seen")) r.seen = *s;
        if (const auto* s = net.local_stat(sink, "Traffic Sink.Traffic Received (packets)")) {
            r.received = *s;
        }
        for (const ScalarRecord& s : net.scalars()) r.scalars.push_back(s.value);
        return r;
    };

    const Result base = run(1, 1);
    CHECK(base.errors == 0);
    REQUIRE(base.seen.size() > 100);
    for (auto [parts, threads] : {std::pair{1u, 1u}, std::pair{2u, 1u}, std::pair{2u, 2u}, std::pair{2u, 4u}}) {
        const Result r = run(parts, threads);
        INFO("partitions " << parts << " threads " << threads);
        CHECK(r.errors == 0);
        CHECK(r.seen == base.seen);
        CHECK(r.received == base.received);
        CHECK(r.scalars == base.scalars);
    }
}

TEST_CASE("the determinism lint names the block and the line, and warns rather than refuses",
          "[authoring]") {
    FsmDef d = counter_model("linted");
    d.states[0].enter_code = "    int t = std::time(nullptr);\n    (void)t;";
    d.function_block = "    std::unordered_map<int, int> by_id;";
    d.states[1].exit_code += "\n    (void)std::rand();";

    const std::vector<LintFinding> found = lint_determinism(d);
    REQUIRE(found.size() >= 3);
    // One line is reported once per REASON, not once per name that stands for it: `std::rand()`
    // matches both the `std::rand` rule and the bare-`rand()` one, and an author reading the same
    // mistake twice learns nothing the second time.
    for (std::size_t i = 0; i < found.size(); ++i) {
        for (std::size_t j = i + 1; j < found.size(); ++j) {
            const bool same = found[i].kind == found[j].kind && found[i].owner == found[j].owner &&
                              found[i].line == found[j].line && found[i].why == found[j].why;
            CHECK_FALSE(same);
        }
    }
    bool clock = false, hash_order = false, c_rand = false;
    for (const LintFinding& f : found) {
        if (f.text == "std::time") {
            clock = true;
            CHECK(f.kind == BlockKind::StateEnter);
            CHECK(f.owner == "INIT");
            CHECK(f.line == 1);
        }
        if (f.text == "unordered_map") {
            hash_order = true;
            CHECK(f.kind == BlockKind::Function);
            CHECK(f.owner.empty());
        }
        if (f.text == "std::rand") {
            c_rand = true;
            CHECK(f.kind == BlockKind::StateExit);
            CHECK(f.owner == "idle");
            CHECK(f.line == 7);  // the line the author typed it on, within that block
        }
        CHECK_FALSE(f.why.empty());
    }
    CHECK(clock);
    CHECK(hash_order);
    CHECK(c_rand);

    // A model that does none of it is silent, and the lint never refuses anything: it has no way
    // to, which is the point - a false positive costs a warning and nothing else.
    CHECK(lint_determinism(counter_model()).empty());
}

// The measurement section 4 of the design asks for, and the only place in this suite that prints
// a number rather than asserting one. It is tagged `[.]`, so `ctest` never runs it; the figures in
// sim/docs/model-authoring.md come from
//
//     ./netlab_process_tests "[measure]" --success
//
// on the build the document names. Several compiles, because the first of anything on this
// machine is the file system warming up and not the compiler.
TEST_CASE("MEASURE: what compiling an authored model costs", "[.][measure][toolchain]") {
    if (toolchain() == nullptr) SKIP("no C++ compiler on this machine");
    ScratchCache cache("measure");
    const CompileOptions base = opts_for(cache);

    auto median = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        return v.empty() ? 0.0 : v[v.size() / 2];
    };
    auto cold_run = [&](const CompileOptions& o, const char* what) {
        std::vector<double> t;
        for (int i = 0; i < 7; ++i) {
            FsmDef d = counter_model();
            // A different nonce is a different key, so every one of these is a real compile.
            d.header_block += "\n// nonce " + std::to_string(i) + " " + what;
            auto r = compile_model(d, o);
            REQUIRE(r.has_value());
            REQUIRE_FALSE(r->from_cache);
            t.push_back(r->compile_seconds);
        }
        std::sort(t.begin(), t.end());
        WARN(std::string(what) + ": min " + std::to_string(t.front()) + " s, median " +
             std::to_string(median(t)) + " s, max " + std::to_string(t.back()) + " s (" +
             std::to_string(t.size()) + " compiles)");
    };

    // 1. The dev build's own flags: what an author waits for while editing in this build.
    cold_run(base, "cold compile, host flags");

    // 2. The same unit with the sanitizers off and -O2, which is what an optimised build asks for.
    CompileOptions shipped = base;
    Toolchain tc = *base.toolchain;
    tc.flags = {"-std=c++23", "-fPIC", "-O2"};
    tc.identity += " (shipping flags)";
    shipped.toolchain = tc;
    cold_run(shipped, "cold compile, -O2 no sanitizers");

    // 3. A cache hit: what a model whose code did not change costs.
    const FsmDef d = counter_model();
    REQUIRE(compile_model(d, base).has_value());
    std::vector<double> hit;
    for (int i = 0; i < 20; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        auto r = compile_model(d, base);
        hit.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        REQUIRE(r.has_value());
        REQUIRE(r->from_cache);
    }
    WARN("cache hit (generate + hash + stat): median " + std::to_string(median(hit)) + " s");

    // 4. Opening the artefact and registering the model, on a cache hit.
    std::vector<double> load;
    for (int i = 0; i < 20; ++i) {
        ProcessModelRegistry reg;
        const auto t0 = std::chrono::steady_clock::now();
        auto r = load_model(d, reg, base);
        load.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        REQUIRE(r.has_value());
    }
    WARN("cached compile + dlopen + register: median " + std::to_string(median(load)) + " s");

    // 5. What ONE INVOCATION of the author's code costs, and what a process boundary would cost
    //    in front of it. This pair is the measurement that decides whether running an authored
    //    model out of process is worth it; see section 4b of the design.
    {
        Network net({.seed = 99, .partitions = 1, .threads = 1});
        models::register_std_models(net.models());
        auto loaded = load_model(d, net.models(), base);
        REQUIRE(loaded.has_value());
        const ObjId n_src = *net.add_node("src", 0);
        const ObjId n_dst = *net.add_node("dst", 0);
        ModuleAttrs sa;
        sa.process_model = d.model;
        const ObjId src = *net.add_module(n_src, "gen", ModuleKind::Processor, sa);
        ModuleAttrs ka;
        ka.process_model = "sink";
        const ObjId sink = *net.add_module(n_dst, "sink", ModuleKind::Processor, ka);
        (void)net.add_stream(src, sink,
                             StreamAttrs{.src_index = 0, .dest_index = 0, .delay = SimTime::from_ms(1)});
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE(net.run_until(SimTime::from_seconds(2000)).has_value());
        const double secs =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const std::uint64_t n = net.module(src)->process(net.module(src)->root())->engine().invocations();
        REQUIRE(n > 1000);
        WARN("one invocation of the authored model (whole run / invocations): " +
             std::to_string(secs / static_cast<double>(n) * 1e6) + " us over " +
             std::to_string(n) + " invocations");
    }
    {
        // A round trip over a pipe to a child that echoes it: the cheapest process boundary there
        // is, and therefore a lower bound on what moving an invocation out of process would cost.
        int to_child[2] = {-1, -1};
        int to_parent[2] = {-1, -1};
        REQUIRE(::pipe(to_child) == 0);
        REQUIRE(::pipe(to_parent) == 0);
        const ::pid_t pid = ::fork();
        REQUIRE(pid >= 0);
        if (pid == 0) {
            ::close(to_child[1]);
            ::close(to_parent[0]);
            char c = 0;
            while (::read(to_child[0], &c, 1) == 1) {
                if (::write(to_parent[1], &c, 1) != 1) break;
            }
            ::_exit(0);
        }
        ::close(to_child[0]);
        ::close(to_parent[1]);
        const int rounds = 2000;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < rounds; ++i) {
            char c = 1;
            REQUIRE(::write(to_child[1], &c, 1) == 1);
            REQUIRE(::read(to_parent[0], &c, 1) == 1);
        }
        const double secs =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        ::close(to_child[1]);
        ::close(to_parent[0]);
        int st = 0;
        (void)::waitpid(pid, &st, 0);
        WARN("one round trip over a process boundary (pipe to a child that echoes): " +
             std::to_string(secs / rounds * 1e6) + " us");
    }

    // 6. The determinism lint, which is the mitigation the latency is being compared against.
    std::vector<double> lint;
    for (int i = 0; i < 200; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto found = lint_determinism(d);
        lint.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        REQUIRE(found.empty());
    }
    WARN("determinism lint over the whole model: median " + std::to_string(median(lint)) + " s");
}
