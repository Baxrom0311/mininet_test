#include "netlab/ui/model_compile.hpp"

#include <utility>

#include "edit_detail.hpp"
#include "netlab/ui/fsm_codec.hpp"

namespace netlab::ui {
namespace {

using detail::find_by_name;

CodeDiagnostic fatal(std::string message) {
    CodeDiagnostic d;
    d.severity = DiagSeverity::Fatal;
    d.message = std::move(message);
    return d;
}

CompileReport one_fatal(std::string message) {
    CompileReport r;
    r.headline = message;
    r.diagnostics = DiagnosticSet({fatal(std::move(message))});
    return r;
}

}  // namespace

CodeDiagnostic as_diagnostic(const process::LintFinding& f) {
    CodeDiagnostic d;
    d.severity = DiagSeverity::Warning;
    d.in_author_code = true;
    d.block = block_of(f.kind);
    d.owner = f.owner;
    d.line = f.line;
    d.message = f.text + ": " + f.why;
    return d;
}

CompileReport compile_model_code(const model::Model& m, const std::string& process_model,
                                 const ModelCompileOptions& opt) {
    const model::ProcessModel* pm = find_by_name(m.process_models, process_model);
    if (pm == nullptr) {
        return one_fatal("the process model '" + process_model + "' is not in this document");
    }
    auto def = decode_fsm(*pm);
    if (!def) {
        return one_fatal("this process model's state table cannot be read: " + def.error().path +
                         ": " + def.error().message);
    }

    CompileReport report;
    report.lint = process::lint_determinism(*def);
    report.carries_code = process::carries_code(*def);
    if (!report.carries_code) {
        // Nothing to compile, and that is not a failure: a model whose behaviour is bound in C++
        // (every model this build ships) has no author code and needs no artefact. Saying "ok"
        // for it would be a claim that a compiler agreed with something.
        report.ok = true;
        report.headline = "this model carries no code of its own: nothing to compile";
        return report;
    }

    process::CompileOptions copt;
    copt.cache_dir = opt.cache_dir;
    copt.include_dirs = opt.include_dirs;
    copt.read_cache = opt.read_cache;
    // THE ORIGIN IS THE MODEL'S OWN NAME, so every `#line` tag reads `my_mac/idle.enter` and the
    // compiler's diagnostic says which block in words the author recognises.
    copt.gen.origin = process_model;

    // Generated HERE as well as inside `compile_model`, because the map is what places a
    // diagnostic and a failed compile does not hand one back. `generate` is a pure function, so
    // the two calls cannot disagree - which is the property `test_generate.cpp` asserts directly.
    auto unit = process::generate(*def, copt.gen);
    if (!unit) {
        std::string where = unit.error().owner.empty() ? std::string() : " (" + unit.error().owner + ")";
        return one_fatal("this model cannot be turned into code: " + unit.error().message + where);
    }

    auto built = process::compile_model(*def, copt);
    if (!built) {
        const process::LoadError& e = built.error();
        report.no_compiler = e.code == process::LoadErrc::NoCompiler;
        if (e.output.empty()) {
            report.diagnostics = DiagnosticSet({fatal(e.message)});
            report.headline = e.message;
            return report;
        }
        // A compiler ran and refused the unit. This is the case the whole phase exists for.
        report.compiled = true;
        report.diagnostics = map_diagnostics(e.output, unit->map);
        report.headline = report.diagnostics.summary();
        return report;
    }

    report.ok = true;
    report.compiled = !built->from_cache;
    report.seconds = built->compile_seconds;
    report.artefact = built->artefact.string();
    // Warnings survive a SUCCESSFUL compile and are the reason `-Wall` is passed and `-Werror` is
    // not: a warning in an author's own code is something to show them, not a refusal to run
    // their model (`compile.hpp`).
    std::filesystem::path source = built->artefact;
    source.replace_extension(".cpp");
    report.diagnostics = map_diagnostics(built->compiler_output, built->map, source.string());
    if (report.diagnostics.empty()) {
        report.headline = built->from_cache ? "compiled (from the cache), no diagnostics"
                                            : "compiled, no diagnostics";
    } else {
        report.headline = "compiled: " + report.diagnostics.summary();
    }
    return report;
}

}  // namespace netlab::ui
