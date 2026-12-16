#pragma once
// Compile and load: the emitted translation unit of an authored model becomes a shared object, the
// shared object is opened, and its one `extern "C"` entry point registers the model under the
// author's own name. Phase 3.3 of sim/docs/model-authoring.md.
//
// The shape of it:
//
//     generate(def)  ->  source text        (generate.hpp, a pure function, no toolchain)
//     compile_model  ->  a cached .so       (this header: a compiler is run, or the cache answers)
//     load_model     ->  a registered model (this header: dlopen + one entry point)
//
// Four things are worth knowing before reading the rest.
//
// **A compiler is a runtime requirement of the authoring half only.** Nothing in this header is
// reached by a document whose models carry no code, nothing in `netlab_process` needs a compiler
// to BUILD, and a run that needs no compilation never calls any of it. Where a model does carry
// code and no compiler can be found, `find_toolchain` fails with `LoadErrc::NoCompiler` and
// `load_models` refuses the whole set before compiling any of it - see
// sim/docs/model-authoring.md section 6 item 3 for why refusing beats running the rest.
//
// **The artefact is cached beside the document, never inside it.** The cache is a directory of
// `<key>.so` files keyed on a hash of the emitted source, the compiler's own identity, the flags
// and the headers it was built against. See `cache_key` and section 6 item 4 of the design.
//
// **The flags are not a matter of taste.** A shared object loaded into this process must have
// been built with the same C++ standard and the same sanitizers as the process that loads it, or
// the loader fails or - worse - succeeds and misbehaves. `host_flags()` reports what this build
// put on its own targets; it comes from CMake rather than from a guess here.
//
// **Nothing here affects determinism of a run.** The artefact is a function of the model, the
// registration happens before the run, and the kernel calls the author's code at instants it had
// already scheduled. What the author's code DOES can break determinism, and that is the subject
// of `lint_determinism` below.
#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/fsm.hpp"
#include "netlab/process/generate.hpp"
#include "netlab/process/process.hpp"

namespace netlab::process {

enum class LoadErrc {
    NoCompiler,     // no C++ compiler was found, so an authored model cannot be run at all
    NoIdentity,     // a compiler was found and would not say what it is
    NoIncludePath,  // nothing says where netlab's own headers are, so nothing can be compiled
    WriteFailed,    // the cache directory or the source file could not be written
    CompileFailed,  // the compiler refused the unit; `output` carries its diagnostics verbatim
    OpenFailed,     // the artefact exists and the dynamic loader refused it
    NoEntryPoint,   // the artefact has no `extern "C"` entry point of the expected name
    NotRegistered,  // the entry point ran and the model is not in the registry
    // The registry already holds a model of that name. Refused rather than ignored: the registry
    // keeps the FIRST registration of a name, so loading on top of one would leave the run using
    // the model that was already there - the old build of the same model during an editing loop,
    // or a model compiled into this product whose name the author happened to reuse. A run builds
    // its own registry, so the ordinary edit-compile-run loop never meets this.
    AlreadyRegistered,
    Generate,       // the generator refused the model before a compiler was ever involved
};
std::string_view to_string(LoadErrc e);

struct LoadError {
    LoadErrc code = LoadErrc::NoCompiler;
    std::string message;  // one line, for a person
    // The compiler's own stdout and stderr, verbatim and unparsed. Phase 3.4 maps it back to the
    // author's blocks through `GeneratedUnit::map` and the `#line` tags; nothing here parses it,
    // because a parser of compiler output belongs to the editor and not to the loader.
    std::string output;
    std::string model;
};

// The compiler this build will drive, and the flags an artefact must carry to be loadable into
// this process. `identity` is the compiler's own answer to `--version`, first line only, and goes
// into the cache key: the same source built by a different compiler is a different artefact.
struct Toolchain {
    std::string command;
    std::string identity;
    std::vector<std::string> flags;
};

// What this build compiled ITSELF with, as far as an artefact has to match it: the C++ standard,
// position independence, and the sanitizers. Supplied by CMake (NETLAB_MODEL_HOST_FLAGS) so that
// a build with -DNETLAB_SANITIZE=OFF or -DNETLAB_TSAN=ON produces matching artefacts without
// anything here having to deduce it.
std::vector<std::string> host_flags();

// Where the compiler is looked for, in this order: $NETLAB_MODEL_CXX, $CXX, then `c++`, `g++`,
// `clang++` on $PATH. Fails with LoadErrc::NoCompiler, whose message names every one of those.
std::expected<Toolchain, LoadError> find_toolchain();

// The include path the emitted unit is compiled against - the directories holding
// `netlab/process/*.hpp` and the headers those pull in. From $NETLAB_MODEL_INCLUDE_PATH
// (colon-separated), empty when it is unset, which a caller that knows better overrides.
std::vector<std::filesystem::path> default_include_path();

// `$NETLAB_MODEL_CACHE`, else `$XDG_CACHE_HOME/netlab/models`, else `$HOME/.cache/netlab/models`.
std::filesystem::path default_cache_dir();

struct CompileOptions {
    std::filesystem::path cache_dir;                   // empty = default_cache_dir()
    std::vector<std::filesystem::path> include_dirs;   // empty = default_include_path()
    GenOptions gen;                                    // passed straight to generate()
    std::optional<Toolchain> toolchain;                // empty = find_toolchain()
    bool read_cache = true;                            // off: compile even if the key is present
    bool write_cache = true;                           // off: build into a temporary and leave it
    // Extra flags, appended after the host's own. For a caller that knows its artefact needs
    // something this build does not; never for changing the standard or the sanitizers.
    std::vector<std::string> extra_flags;
};

struct CompiledModel {
    std::string model;          // the author's own name, which is the registry key
    std::string class_name;     // the class the unit declares
    std::string register_name;  // the entry point that registers it
    std::filesystem::path artefact;
    std::string key;            // the hash the artefact is cached under
    bool from_cache = false;    // true: no compiler was run
    double compile_seconds = 0; // wall time of the compiler, 0 on a cache hit
    std::string compiler_output;  // warnings, kept even on success, for 3.4
    LineMap map;                // the generator's map, for 3.4
};

// The cache key: a hash of (the emitted source, the compiler's identity, every flag, the headers
// the unit is compiled against). The last of those is not in the design's own list and is here
// because the design's list does not hold in a development tree: the headers change under the
// cache, and an artefact built against yesterday's `Process` loaded into today's binary is an
// undiagnosable crash. In a shipped product the headers travel with the binary and the compiler's
// identity would have covered it. They enter the key as the newest modification time found under
// the include path, which costs a few hundred stat() calls and nothing measurable.
std::string cache_key(std::string_view source, const Toolchain& tc,
                      const std::vector<std::filesystem::path>& include_dirs);

// Generate, then compile - or answer from the cache. Does not open the artefact.
std::expected<CompiledModel, LoadError> compile_model(const FsmDef& def,
                                                      const CompileOptions& opt = {});

// A loaded artefact and the model it registered.
//
// It does NOT close the shared object, ever, and that is deliberate rather than forgotten. The
// registry holds a factory that lives in the artefact's code, every process created from it has a
// vtable pointing into that code, and its `FsmDef` is a static inside it. Closing it while any of
// those exists turns a model into a crash with no line of ours in the trace. The handle is kept
// for the life of the process; a model recompiled during an editing session loads a NEW artefact
// (its source hashed to a new key, so a new file), and the old one stays mapped, costing the
// tens of kilobytes it occupies.
class LoadedModel {
public:
    LoadedModel() = default;
    LoadedModel(void* handle, CompiledModel art) : handle_(handle), art_(std::move(art)) {}
    bool valid() const { return handle_ != nullptr; }
    const CompiledModel& artefact() const { return art_; }
    const std::string& model() const { return art_.model; }

private:
    void* handle_ = nullptr;  // non-owning by design: see above
    CompiledModel art_;
};

// Compile (or take from the cache), open, run the entry point, and confirm the model is in the
// registry under the author's own name. `reg` must outlive the run, as it already must.
std::expected<LoadedModel, LoadError> load_model(const FsmDef& def, ProcessModelRegistry& reg,
                                                 const CompileOptions& opt = {});

// Whether this model needs a compiler at all: true if any of its blocks carries a line of the
// author's code. A document of models for which this is false everywhere runs on a machine with
// no toolchain, which is the promise section 4 of the design makes.
bool carries_code(const FsmDef& def);

// Every model of `defs` that carries code, compiled and registered. The toolchain is found FIRST,
// before any of them is compiled, so that a machine with no compiler produces one error naming
// every model that would have needed one, rather than a partly populated registry and a run whose
// results silently came from a network with holes in it. Models that carry no code are skipped,
// not refused - they need no artefact.
std::expected<std::vector<LoadedModel>, LoadError> load_models(
    const std::vector<const FsmDef*>& defs, ProcessModelRegistry& reg,
    const CompileOptions& opt = {});

// ---- the determinism lint ---------------------------------------------------------------------
// The author's code runs inside the simulation process and can break determinism in ways a
// compiler is happy with: a wall clock, a random device, a hash-ordered container, the address of
// an object used as a value. The lint is a scan over the author's blocks for the names that do
// that. It is deliberately a text scan and not a parse: a false positive costs a warning the
// author can ignore, a parser costs a second C++ front end that disagrees with the first.
//
// It WARNS and never refuses. A model that reads a clock is a model whose results are not
// reproducible, which is the author's decision to make and ours to point out.
struct LintFinding {
    BlockKind kind = BlockKind::Header;
    std::string owner;         // the state or transition, empty for a model-wide block
    std::size_t line = 0;      // 1-based line within that block
    std::string text;          // what was found
    std::string why;           // why it costs determinism
};

std::vector<LintFinding> lint_determinism(const FsmDef& def);

}  // namespace netlab::process
