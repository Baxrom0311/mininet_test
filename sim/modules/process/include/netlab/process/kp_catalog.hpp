#pragma once
// Catalogue of every kernel procedure name known from the public API, with its status here.
// `netlab_process_kpcov` renders it to sim/docs/process-kp-coverage.md; a test checks the file.
#include <span>
#include <string>
#include <string_view>

namespace netlab::process {

enum class KpStatus {
    Implemented,    // full semantics as specified in sim/docs/process.md
    Partial,        // implemented with a documented restriction
    Unimplemented,  // declared in kp.hpp, returns Errc::unimplemented
    OutOfScope,     // belongs to another module (link/radio/sar/...) or is GUI/debugger/cosim only
};
std::string_view to_string(KpStatus s);

struct KpEntry {
    std::string_view name;
    std::string_view family;
    KpStatus status;
    std::string_view note;
};

std::span<const KpEntry> kp_catalog();
// Markdown table with a summary header. Deterministic (catalog order).
std::string kp_coverage_markdown();

}  // namespace netlab::process
