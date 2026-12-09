#pragma once
// Kernel-procedure coverage table (generates sim/docs/process-kp-coverage.md).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netlab::process {

// Implemented: same name and observable semantics.
// Adapted: implemented with a C++-shaped signature or a documented semantic difference.
// Partial: implemented for the common cases only (see note).
// Unimplemented: declared, returns KpError::Unimplemented.
enum class KpStatusKind { Implemented, Partial, Adapted, Unimplemented };
std::string_view to_string(KpStatusKind k);

struct KpCoverageRow {
    std::string_view family;
    std::string_view name;
    KpStatusKind status;
    // Provenance of the *name*. kernel_name: the simulation kernel of the studied installation
    // exports it. install_uses: call sites in the shipped model library (every .pr.c/.ps.c/.ex.c/
    // .h plus the printable strings of every model file). A name that is not a kernel name is
    // ours and must say so in its note (checked by netlab_process_tests).
    bool kernel_name;
    std::int32_t install_uses;
    std::string_view note;
};

const std::vector<KpCoverageRow>& kp_coverage();
std::string kp_coverage_markdown();

}  // namespace netlab::process
