// Compile and load (sim/docs/model-authoring.md section 3.3). See compile.hpp for the shape of
// it and for the decisions; this file is the mechanism.
#include "netlab/process/compile.hpp"

#include <dlfcn.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <system_error>
#include <utility>

#ifndef NETLAB_MODEL_HOST_FLAGS
// Only reached by a build that does not define it, which this project's CMake always does. The
// fallback is the minimum that makes an artefact loadable at all.
#define NETLAB_MODEL_HOST_FLAGS "-std=c++23 -fPIC"
#endif

namespace netlab::process {
namespace {

namespace fs = std::filesystem;

std::string env_or(const char* name, std::string fallback) {
    const char* v = std::getenv(name);
    return (v != nullptr && *v != '\0') ? std::string(v) : std::move(fallback);
}

std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= s.size()) {
        const std::size_t at = s.find(sep, start);
        const std::size_t end = at == std::string_view::npos ? s.size() : at;
        if (end > start) out.emplace_back(s.substr(start, end - start));
        if (at == std::string_view::npos) break;
        start = at + 1;
    }
    return out;
}

// What the compiler said, and how it ended. `status` is the exit code, or 127 when the command
// could not be run at all, which is how "no such compiler" arrives here.
struct CommandResult {
    int status = 127;
    std::string output;
    bool ran = false;  // false: the command itself could not be started
};

// Runs a command with its output (both streams) captured. No shell: the arguments go to the
// program as they are, so nothing a model's name or an include path contains can be read as a
// shell operator.
CommandResult run_command(const std::vector<std::string>& argv) {
    CommandResult res;
    if (argv.empty()) return res;
    int fds[2] = {-1, -1};
    if (::pipe(fds) != 0) {
        res.output = std::string("pipe: ") + std::strerror(errno);
        return res;
    }
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const std::string& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);

    posix_spawn_file_actions_t acts;
    posix_spawn_file_actions_init(&acts);
    posix_spawn_file_actions_addclose(&acts, fds[0]);
    posix_spawn_file_actions_adddup2(&acts, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&acts, fds[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&acts, fds[1]);

    ::pid_t pid = -1;
    const int rc = ::posix_spawnp(&pid, cargv[0], &acts, nullptr, cargv.data(), environ);
    posix_spawn_file_actions_destroy(&acts);
    ::close(fds[1]);
    if (rc != 0) {
        ::close(fds[0]);
        res.output = argv[0] + ": " + std::strerror(rc);
        return res;
    }
    std::array<char, 4096> buf{};
    for (;;) {
        const ssize_t n = ::read(fds[0], buf.data(), buf.size());
        if (n > 0) {
            res.output.append(buf.data(), static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    ::close(fds[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    res.ran = true;
    res.status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return res;
}

// FNV-1a twice over the same bytes, with a different offset basis AND a different multiplier each
// time, hex-encoded: 128 bits of key from twenty lines of code and no dependency. The multipliers
// differ because two FNV streams that share one would not be independent - the two halves would
// carry little more than the 64 bits of either. A cache key has to be stable across runs and
// across machines of the same kind, which rules out std::hash, and needs no cryptographic property
// at all, which rules in this.
struct Hash128 {
    static constexpr std::uint64_t kPrimeA = 0x100000001b3ull;        // FNV-1a's own
    static constexpr std::uint64_t kPrimeB = 0xff51afd7ed558ccdull;   // another odd multiplier
    std::uint64_t a = 0xcbf29ce484222325ull;
    std::uint64_t b = 0x9ae16a3b2f90404full;
    void feed(std::string_view s) {
        for (unsigned char c : s) {
            a = (a ^ c) * kPrimeA;
            b = (b ^ c) * kPrimeB;
        }
        // A separator, so that feeding ("ab", "c") and ("a", "bc") are different keys.
        a = (a ^ 0xffu) * kPrimeA;
        b = (b ^ 0xfeu) * kPrimeB;
    }
    std::string hex() const {
        char out[33];
        std::snprintf(out, sizeof out, "%016llx%016llx", static_cast<unsigned long long>(a),
                      static_cast<unsigned long long>(b));
        return std::string(out);
    }
};

// The newest modification time of any header under `dirs`, as a decimal string. This is the
// "which headers was it built against" part of the key: in a development tree the headers move
// under the cache, and an artefact built against an older `Process` than the binary loading it
// is a crash with no line of ours in the trace.
std::string header_stamp(const std::vector<fs::path>& dirs) {
    std::int64_t newest = 0;
    for (const fs::path& d : dirs) {
        std::error_code ec;
        fs::recursive_directory_iterator it(d, fs::directory_options::skip_permission_denied, ec);
        if (ec) continue;
        // Stepped by hand with an error_code rather than with a range-for, because a range-for
        // increments without one and throws when a directory moves under it - and an exception
        // out of this module's API is what CONTRACT.md forbids.
        const fs::recursive_directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec) || ec) continue;
            const fs::path ext = it->path().extension();
            if (ext != ".hpp" && ext != ".h") continue;
            const auto t = fs::last_write_time(it->path(), ec);
            if (ec) continue;
            const auto ticks = t.time_since_epoch().count();
            if (ticks > newest) newest = static_cast<std::int64_t>(ticks);
        }
    }
    return std::to_string(newest);
}

LoadError gen_error(const FsmDef& def, const GenError& e) {
    return LoadError{LoadErrc::Generate,
                     "the model \"" + def.model + "\" cannot be generated: " + e.message, "",
                     def.model};
}

}  // namespace

std::string_view to_string(LoadErrc e) {
    switch (e) {
        case LoadErrc::NoCompiler: return "no C++ compiler was found";
        case LoadErrc::NoIdentity: return "the compiler would not say what it is";
        case LoadErrc::NoIncludePath: return "the include path for the generated unit is empty";
        case LoadErrc::WriteFailed: return "the model cache could not be written";
        case LoadErrc::CompileFailed: return "the compiler refused the model";
        case LoadErrc::OpenFailed: return "the artefact could not be opened";
        case LoadErrc::NoEntryPoint: return "the artefact has no registration entry point";
        case LoadErrc::NotRegistered: return "the artefact registered no model of that name";
        case LoadErrc::AlreadyRegistered: return "a model of that name is already registered";
        case LoadErrc::Generate: return "the model cannot be generated";
    }
    return "?";
}

std::vector<std::string> host_flags() { return split(NETLAB_MODEL_HOST_FLAGS, ' '); }

std::vector<fs::path> default_include_path() {
    std::vector<fs::path> out;
    for (const std::string& d : split(env_or("NETLAB_MODEL_INCLUDE_PATH", ""), ':')) {
        out.emplace_back(d);
    }
    return out;
}

fs::path default_cache_dir() {
    const std::string explicit_dir = env_or("NETLAB_MODEL_CACHE", "");
    if (!explicit_dir.empty()) return fs::path(explicit_dir);
    const std::string xdg = env_or("XDG_CACHE_HOME", "");
    if (!xdg.empty()) return fs::path(xdg) / "netlab" / "models";
    return fs::path(env_or("HOME", ".")) / ".cache" / "netlab" / "models";
}

std::expected<Toolchain, LoadError> find_toolchain() {
    std::vector<std::string> candidates;
    for (const char* var : {"NETLAB_MODEL_CXX", "CXX"}) {
        const std::string v = env_or(var, "");
        if (!v.empty()) candidates.push_back(v);
    }
    for (const char* c : {"c++", "g++", "clang++"}) candidates.emplace_back(c);

    std::string tried;
    for (const std::string& cmd : candidates) {
        if (!tried.empty()) tried += ", ";
        tried += cmd;
        const CommandResult r = run_command({cmd, "--version"});
        if (!r.ran || r.status != 0) continue;
        std::string identity = r.output.substr(0, r.output.find('\n'));
        if (identity.empty()) {
            return std::unexpected(LoadError{LoadErrc::NoIdentity,
                                             cmd + " ran and printed no version line", r.output,
                                             ""});
        }
        return Toolchain{cmd, std::move(identity), host_flags()};
    }
    return std::unexpected(LoadError{
        LoadErrc::NoCompiler,
        "a model that carries its author's code needs a C++ compiler to run, and none of these "
        "could be run: " + tried +
            " (set NETLAB_MODEL_CXX to the compiler to use)",
        "", ""});
}

std::string cache_key(std::string_view source, const Toolchain& tc,
                      const std::vector<fs::path>& include_dirs) {
    Hash128 h;
    h.feed(source);
    h.feed(tc.command);
    h.feed(tc.identity);
    for (const std::string& f : tc.flags) h.feed(f);
    for (const fs::path& d : include_dirs) h.feed(d.string());
    h.feed(header_stamp(include_dirs));
    return h.hex();
}

std::expected<CompiledModel, LoadError> compile_model(const FsmDef& def,
                                                      const CompileOptions& opt) {
    auto unit = generate(def, opt.gen);
    if (!unit) return std::unexpected(gen_error(def, unit.error()));

    Toolchain tc;
    if (opt.toolchain) {
        tc = *opt.toolchain;
    } else {
        auto found = find_toolchain();
        if (!found) {
            LoadError e = found.error();
            e.model = def.model;
            return std::unexpected(e);
        }
        tc = std::move(*found);
    }
    for (const std::string& f : opt.extra_flags) tc.flags.push_back(f);

    const std::vector<fs::path> incs =
        opt.include_dirs.empty() ? default_include_path() : opt.include_dirs;
    // Caught here rather than left to the compiler: with no include path the unit fails on its
    // first `#include` with a diagnostic about a file the author never wrote, which is the most
    // confusing possible symptom of a plain configuration mistake.
    if (incs.empty()) {
        return std::unexpected(LoadError{
            LoadErrc::NoIncludePath,
            "the generated unit includes netlab's own headers and nothing says where they are: "
            "set NETLAB_MODEL_INCLUDE_PATH, or pass CompileOptions::include_dirs",
            "", def.model});
    }
    const fs::path dir = opt.cache_dir.empty() ? default_cache_dir() : opt.cache_dir;

    CompiledModel out;
    out.model = def.model;
    out.class_name = unit->class_name;
    out.register_name = unit->register_name;
    out.map = std::move(unit->map);
    out.key = cache_key(unit->source, tc, incs);
    out.artefact = dir / (out.key + ".so");

    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec && !fs::is_directory(dir)) {
        return std::unexpected(LoadError{LoadErrc::WriteFailed,
                                         "the model cache " + dir.string() +
                                             " could not be created: " + ec.message(),
                                         "", def.model});
    }
    if (opt.read_cache && fs::exists(out.artefact, ec)) {
        out.from_cache = true;
        return out;
    }

    // The source is written beside the artefact and kept. It is what a compiler diagnostic is
    // about, so deleting it would make the one thing 3.4 may need to show unavailable; it is also
    // how a person reads what their model became.
    const fs::path src = dir / (out.key + ".cpp");
    {
        std::ofstream f(src, std::ios::binary | std::ios::trunc);
        f << unit->source;
        if (!f) {
            return std::unexpected(LoadError{
                LoadErrc::WriteFailed, "cannot write " + src.string(), "", def.model});
        }
    }

    // Built into a unique temporary and renamed, so that a half-written artefact is never
    // visible under its key - two editors compiling the same model at once is an ordinary thing.
    // The pid is not enough on its own: two threads of one process compiling the same model would
    // then choose the same temporary and each would see half of the other's artefact.
    static std::atomic<unsigned> tmp_seq{0};
    const fs::path tmp = dir / (out.key + ".so.tmp." +
                                std::to_string(static_cast<long long>(::getpid())) + "." +
                                std::to_string(tmp_seq.fetch_add(1)));
    std::vector<std::string> argv{tc.command, "-shared", "-o", tmp.string()};
    for (const std::string& f : tc.flags) argv.push_back(f);
    for (const fs::path& d : incs) argv.push_back("-I" + d.string());
    argv.push_back(src.string());

    // A wall clock, in a tool, measuring a compiler. Nothing in a simulation run reads it, which
    // is the line CONTRACT.md draws.
    const auto t0 = std::chrono::steady_clock::now();
    const CommandResult r = run_command(argv);
    out.compile_seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    out.compiler_output = r.output;
    if (!r.ran || r.status != 0) {
        fs::remove(tmp, ec);
        return std::unexpected(LoadError{
            LoadErrc::CompileFailed,
            "the compiler refused the model \"" + def.model + "\" (" + tc.command + " exit " +
                std::to_string(r.status) + ")",
            r.output, def.model});
    }
    if (opt.write_cache) {
        fs::rename(tmp, out.artefact, ec);
        if (ec) {
            // Losing the race to another process that built the same key is not a failure: the
            // artefact under the key is byte-identical by construction.
            if (!fs::exists(out.artefact)) {
                fs::remove(tmp, ec);
                return std::unexpected(LoadError{LoadErrc::WriteFailed,
                                                 "cannot place " + out.artefact.string(), r.output,
                                                 def.model});
            }
            fs::remove(tmp, ec);
        }
    } else {
        out.artefact = tmp;
    }
    return out;
}

std::expected<LoadedModel, LoadError> load_model(const FsmDef& def, ProcessModelRegistry& reg,
                                                 const CompileOptions& opt) {
    // Before anything is compiled: the registry keeps the first registration of a name and
    // reports a duplicate, which the generated entry point has no way to pass back. Loading on top
    // of an existing model would therefore leave the run using the OTHER one, silently.
    if (reg.find(def.model) != nullptr) {
        return std::unexpected(LoadError{
            LoadErrc::AlreadyRegistered,
            "a model named \"" + def.model +
                "\" is already registered, and the registry keeps the first registration: load "
                "into a fresh registry, or rename the model if it collides with one of this "
                "product's own",
            "", def.model});
    }
    auto art = compile_model(def, opt);
    if (!art) return std::unexpected(art.error());

    // RTLD_NOW: every symbol the artefact needs from the loading binary is resolved here, where
    // the failure can be reported with the model's name on it, rather than at the first
    // invocation in the middle of a run. RTLD_LOCAL: one model's symbols are not offered to the
    // next one's, so two models may each have a helper called `checksum`.
    ::dlerror();
    void* handle = ::dlopen(art->artefact.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        const char* err = ::dlerror();
        return std::unexpected(LoadError{LoadErrc::OpenFailed,
                                         "cannot load the artefact of \"" + def.model +
                                             "\": " + (err != nullptr ? err : "unknown"),
                                         art->compiler_output, def.model});
    }
    ::dlerror();
    using Entry = void (*)(ProcessModelRegistry&);
    // The round trip through void* is what dlsym gives and what POSIX blesses for exactly this.
    auto entry = reinterpret_cast<Entry>(::dlsym(handle, art->register_name.c_str()));
    if (entry == nullptr) {
        const char* err = ::dlerror();
        return std::unexpected(LoadError{LoadErrc::NoEntryPoint,
                                         "the artefact of \"" + def.model + "\" has no " +
                                             art->register_name + ": " +
                                             (err != nullptr ? err : "unknown"),
                                         art->compiler_output, def.model});
    }
    entry(reg);
    if (reg.find(def.model) == nullptr) {
        return std::unexpected(LoadError{LoadErrc::NotRegistered,
                                         art->register_name + " ran and \"" + def.model +
                                             "\" is not in the registry",
                                         art->compiler_output, def.model});
    }
    return LoadedModel{handle, std::move(*art)};
}

bool carries_code(const FsmDef& def) {
    if (!def.header_block.empty() || !def.function_block.empty() ||
        !def.diagnostic_block.empty() || !def.termination_block.empty()) {
        return true;
    }
    for (const StateDef& s : def.states) {
        if (!s.enter_code.empty() || !s.exit_code.empty()) return true;
    }
    for (const TransitionDef& t : def.transitions) {
        if (!t.condition_code.empty() || !t.executive_code.empty()) return true;
    }
    return false;
}

std::expected<std::vector<LoadedModel>, LoadError> load_models(
    const std::vector<const FsmDef*>& defs, ProcessModelRegistry& reg, const CompileOptions& opt) {
    std::vector<const FsmDef*> need;
    for (const FsmDef* d : defs) {
        if (d != nullptr && carries_code(*d)) need.push_back(d);
    }
    std::vector<LoadedModel> loaded;
    if (need.empty()) return loaded;

    // The toolchain FIRST, before a single model is compiled. A machine with no compiler then
    // produces one error naming every model that would have needed one, and the registry is left
    // exactly as it was - see sim/docs/model-authoring.md section 6 item 3.
    CompileOptions o = opt;
    if (!o.toolchain) {
        auto tc = find_toolchain();
        if (!tc) {
            LoadError e = tc.error();
            std::string names;
            for (const FsmDef* d : need) {
                if (!names.empty()) names += ", ";
                names += '"' + d->model + '"';
            }
            e.message += ". The models that carry code: " + names;
            e.model = need.front()->model;
            return std::unexpected(e);
        }
        o.toolchain = std::move(*tc);
    }
    loaded.reserve(need.size());
    for (const FsmDef* d : need) {
        auto one = load_model(*d, reg, o);
        if (!one) return std::unexpected(one.error());
        loaded.push_back(std::move(*one));
    }
    return loaded;
}

// ---- the determinism lint ---------------------------------------------------------------------

std::vector<LintFinding> lint_determinism(const FsmDef& def) {
    struct Rule {
        std::string_view needle;
        std::string_view why;
    };
    // Names, not syntax. Each one is a way a model's results stop being a function of its seed.
    static constexpr std::array<Rule, 14> kRules{{
        {"random_device", "a random device is a different number every run: use the process's own rng()"},
        {"std::rand", "the C library's generator is global state shared by every process: use rng()"},
        {"srand", "seeding the C library's generator changes every other model's draws too"},
        {"std::chrono", "a clock is wall time, and a result that depends on it differs run to run"},
        {"clock_gettime", "a clock is wall time, and a result that depends on it differs run to run"},
        {"gettimeofday", "a clock is wall time, and a result that depends on it differs run to run"},
        {"std::time", "a clock is wall time, and a result that depends on it differs run to run"},
        {"unordered_map", "iteration order is a hash order, which the standard does not fix"},
        {"unordered_set", "iteration order is a hash order, which the standard does not fix"},
        {"std::hash", "a hash value is not fixed by the standard and may differ between builds"},
        {"getenv", "the environment is not part of the model, so the run is not reproducible"},
        {"std::thread", "a thread of the model's own runs outside the kernel's ordering"},
        {"pthread_", "a thread of the model's own runs outside the kernel's ordering"},
        {"rand()", "the C library's generator is global state shared by every process: use rng()"},
    }};

    std::vector<LintFinding> out;
    auto scan = [&out](BlockKind kind, std::string_view owner, std::string_view text) {
        std::size_t line = 1;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t nl = text.find('\n', start);
            const std::string_view l =
                text.substr(start, (nl == std::string_view::npos ? text.size() : nl) - start);
            for (const Rule& r : kRules) {
                if (l.find(r.needle) == std::string_view::npos) continue;
                // One line, one finding per REASON. Several needles stand for the same problem -
                // `std::rand` and a bare `rand()`, a clock by any of its three names - and
                // reporting a line twice for one mistake is noise the author has to read.
                const bool already = std::any_of(
                    out.begin(), out.end(), [&](const LintFinding& f) {
                        return f.kind == kind && f.owner == owner && f.line == line &&
                               f.why == r.why;
                    });
                if (already) continue;
                out.push_back(LintFinding{kind, std::string(owner), line, std::string(r.needle),
                                          std::string(r.why)});
            }
            if (nl == std::string_view::npos) break;
            start = nl + 1;
            ++line;
        }
    };

    scan(BlockKind::Header, "", def.header_block);
    scan(BlockKind::Function, "", def.function_block);
    scan(BlockKind::Diagnostic, "", def.diagnostic_block);
    scan(BlockKind::Termination, "", def.termination_block);
    for (const StateDef& s : def.states) {
        scan(BlockKind::StateEnter, s.name, s.enter_code);
        scan(BlockKind::StateExit, s.name, s.exit_code);
    }
    for (const TransitionDef& t : def.transitions) {
        scan(BlockKind::TransitionCondition, t.name, t.condition_code);
        scan(BlockKind::TransitionExecutive, t.name, t.executive_code);
    }
    return out;
}

}  // namespace netlab::process
