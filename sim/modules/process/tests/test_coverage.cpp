// The KP coverage table matches the header and the checked-in Markdown.
#include <catch2/catch_test_macros.hpp>
#include <fstream>
// GCC 15 raises -Wmaybe-uninitialized false positives from inside its own <regex> headers as
// soon as this translation unit is optimised: std::function's move constructor is inlined into
// std::__detail::_NFA<...>::_M_insert_subexpr_begin/_end, and the diagnostic points at
// std_function.h, not at any code here. The project sets no default CMAKE_BUILD_TYPE and is
// clean that way, but with -Werror the warnings make any optimised configuration (for instance
// -DCMAKE_BUILD_TYPE=RelWithDebInfo, which is -O2 -g -DNDEBUG on top of the project's
// ASan/UBSan flags) fail to build. Suppressed here rather than globally: it is this header's
// bug, and the suppression must not cover our own code.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include <regex>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
#include <set>
#include <sstream>
#include <string>

#include "netlab/process/coverage.hpp"

using namespace netlab::process;

namespace {
std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
}  // namespace

TEST_CASE("every op_* declared in kp.hpp is in the coverage table and vice versa") {
    const std::string hdr = read_file(std::string(NETLAB_PROCESS_SOURCE_DIR) + "/include/netlab/process/kp.hpp");
    REQUIRE(!hdr.empty());
    std::set<std::string> declared;
    std::istringstream lines(hdr);
    std::string line;
    const std::regex decl(R"(\b(op_[a-z0-9_]+)\s*\()");
    while (std::getline(lines, line)) {
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos || line.compare(first, 2, "//") == 0) continue;
        for (std::sregex_iterator it(line.begin(), line.end(), decl), end; it != end; ++it) declared.insert((*it)[1]);
    }
    std::set<std::string> listed;
    for (const auto& r : kp_coverage()) {
        CHECK(listed.insert(std::string(r.name)).second);  // no duplicates
        CHECK(!r.family.empty());
    }
    for (const auto& n : declared) {
        INFO("declared but not in the table: " << n);
        CHECK(listed.contains(n));
    }
    for (const auto& n : listed) {
        INFO("in the table but not declared: " << n);
        CHECK(declared.contains(n));
    }
    CHECK(declared.size() > 250);
}

TEST_CASE("sim/docs/process-kp-coverage.md is the generated table") {
    const std::string doc = read_file(std::string(NETLAB_SIM_DOCS_DIR) + "/process-kp-coverage.md");
    REQUIRE(!doc.empty());
    const std::string gen = kp_coverage_markdown();
    if (doc != gen) {
        INFO("regenerate with: netlab_process_kpcov > sim/docs/process-kp-coverage.md");
        CHECK(doc == gen);
    }
}

TEST_CASE("a procedure name the reference kernel does not export is marked as ours") {
    for (const auto& r : kp_coverage()) {
        if (r.kernel_name) continue;
        INFO("not a kernel name and not marked as ours: " << r.name);
        const std::string note(r.note);
        CHECK((note.find("our addition") != std::string::npos || note.find("our name") != std::string::npos));
    }
    // and a name that is a kernel name must not claim to be ours
    for (const auto& r : kp_coverage()) {
        if (!r.kernel_name) continue;
        INFO("kernel name wrongly marked as ours: " << r.name);
        CHECK(std::string(r.note).find("our name (OPNET") == std::string::npos);
    }
}

TEST_CASE("status names") {
    CHECK(to_string(KpStatusKind::Implemented) == "implemented");
    CHECK(to_string(KpStatusKind::Unimplemented) == "unimplemented");
    CHECK(kp_coverage_markdown().find("| total |") != std::string::npos);
}
