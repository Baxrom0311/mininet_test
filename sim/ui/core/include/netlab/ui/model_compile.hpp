// COMPILING ONE PROCESS MODEL FROM THE EDITOR, and nothing else.
//
// This is the editor's side of phase 3.4: the `Compile` action a person presses, which the
// reference carries as a menu of its own beside `FSM` and `Code Blocks` because the author's loop
// is edit, compile, read diagnostics. The measurement in section 4b of the design is what makes
// it an action rather than something done at the start of a run: a compile is 1.2-1.5 s cold and
// under a millisecond from the cache, so it is worth doing BEFORE it is needed.
//
// WHAT IT DOES NOT DO: load. `process::load_model` opens the artefact and registers the model in
// a registry, and an artefact once loaded is never unloaded (`compile.hpp` says why) - so loading
// from an editor would leave the editing process holding every build of every model its user had
// ever typed, and the FIRST registration of a name is the one that wins, so the second compile of
// a model would be refused. Compiling answers the only question the editor has, which is whether
// the author's code is code.
//
// It is Qt-free and in this layer for the usual reason: what a diagnostic MEANS is a rule, and
// rules are tested headlessly. The test that drives it skips where there is no compiler, exactly
// as `netlab_process_tests` does.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "netlab/model/model.hpp"
#include "netlab/process/compile.hpp"
#include "netlab/ui/diagnostics.hpp"

namespace netlab::ui {

struct ModelCompileOptions {
    // Empty: `process::default_include_path()`, which reads $NETLAB_MODEL_INCLUDE_PATH. An
    // application built from this tree knows better and says so.
    std::vector<std::filesystem::path> include_dirs;
    // Empty: `process::default_cache_dir()`.
    std::filesystem::path cache_dir;
    bool read_cache = true;
};

struct CompileReport {
    // The author's code is code: an artefact exists for it. False with no diagnostics at all is
    // impossible - something is always said.
    bool ok = false;
    // A compiler was actually run. False on a cache hit, which is the ordinary case for a second
    // press of the button with nothing changed.
    bool compiled = false;
    // There is no compiler on this machine, so nothing could be attempted. Its own flag because
    // it is the one failure that is not about the model, and the one whose fix is in the message.
    bool no_compiler = false;
    // Whether the model carries any of the author's code at all. A model with none needs no
    // compiler and no artefact: the action says so and does nothing.
    bool carries_code = false;

    std::string headline;  // one line for a status bar
    DiagnosticSet diagnostics;
    // The determinism lint, which `process::compile_model` does not run: it is a text scan
    // costing 0.028 ms and it warns about the ways an author's code stops being a function of
    // its seed. Warnings, never refusals.
    std::vector<process::LintFinding> lint;
    double seconds = 0;
    std::string artefact;
};

// Compile the named process model of `m` as it stands in the document. Never throws, never
// mutates anything, and answers a report for every input including a model this build cannot
// decode and a machine with no compiler.
CompileReport compile_model_code(const model::Model& m, const std::string& process_model,
                                 const ModelCompileOptions& opt = {});

// Where a lint finding belongs, in the same vocabulary a diagnostic uses, so that a view can mark
// both with one piece of code.
CodeDiagnostic as_diagnostic(const process::LintFinding& f);

}  // namespace netlab::ui
