// Prints the KP coverage table as Markdown (redirect into sim/docs/process-kp-coverage.md).
#include <cstdio>

#include "netlab/process/coverage.hpp"

int main() {
    const std::string md = netlab::process::kp_coverage_markdown();
    std::fwrite(md.data(), 1, md.size(), stdout);
    return 0;
}
