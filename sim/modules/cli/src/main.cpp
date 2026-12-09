// netlab: the simulation driver. All logic lives in netlab_cli so that every command can be
// driven in-process by the tests with captured streams.
#include <iostream>
#include <string_view>
#include <vector>

#include "netlab/cli/commands.hpp"
#include "netlab/cli/registry.hpp"

int main(int argc, char** argv) {
    std::vector<std::string_view> args;
    args.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0);
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i] ? argv[i] : "");
    netlab::cli::Streams io{std::cout, std::cerr};
    const auto code = netlab::cli::dispatch(args, netlab::cli::Registry::global(), io);
    std::cout.flush();
    std::cerr.flush();
    if (!std::cout) return netlab::cli::to_int(netlab::cli::ExitCode::Failed);
    return netlab::cli::to_int(code);
}
