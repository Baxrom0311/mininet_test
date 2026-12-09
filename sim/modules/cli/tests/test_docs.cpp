// sim/docs/cli.md is the module's specification: this test makes it impossible to add a
// subcommand or an option without documenting it.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "helpers.hpp"

using namespace netlab;
using namespace netlab::cli::test;

namespace {

std::string docs() {
    const std::filesystem::path p = std::filesystem::path(NETLAB_CLI_DOCS_DIR) / "cli.md";
    std::ifstream f(p, std::ios::binary);
    REQUIRE(f.good());
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Every "--name" that a subcommand's --help prints.
std::vector<std::string> options_of(const std::string& subcommand) {
    const auto help = run_cli({subcommand, "--help"});
    REQUIRE(help.code == cli::ExitCode::Ok);
    std::vector<std::string> out;
    std::size_t pos = 0;
    while ((pos = help.out.find("  --", pos)) != std::string::npos) {
        pos += 2;
        const auto end = help.out.find_first_of(" \n", pos);
        out.push_back(help.out.substr(pos, end - pos));
        pos = end;
    }
    return out;
}

}  // namespace

TEST_CASE("cli.md documents every subcommand") {
    const auto text = docs();
    for (const auto& sub : cli::subcommands()) {
        CAPTURE(sub.name);
        CHECK(text.find(std::string("netlab ") + std::string(sub.name)) != std::string::npos);
    }
}

TEST_CASE("cli.md documents every option of every subcommand") {
    const auto text = docs();
    for (const auto& sub : cli::subcommands()) {
        for (const auto& opt : options_of(std::string(sub.name))) {
            if (opt == "--help") continue;  // documented once, in the synopsis
            CAPTURE(sub.name, opt);
            CHECK(text.find(opt) != std::string::npos);
        }
    }
}

TEST_CASE("cli.md documents every exit code") {
    const auto text = docs();
    for (const char* line : {"| 0 |", "| 1 |", "| 2 |", "| 3 |", "| 4 |", "| 5 |"}) {
        CAPTURE(line);
        CHECK(text.find(line) != std::string::npos);
    }
    // The run directory and the plugin convention are part of the contract, not of a comment.
    for (const char* heading : {"## RUN DIRECTORY", "## EXIT CODES", "## PLUGINS", "## DESIGN RULES"})
        CHECK(text.find(heading) != std::string::npos);
    CHECK(text.find("NETLAB_CLI_PLUGINS") != std::string::npos);
}

TEST_CASE("every subcommand's help is complete in itself") {
    for (const auto& sub : cli::subcommands()) {
        const auto help = run_cli({std::string(sub.name), "--help"});
        CAPTURE(sub.name, help.out);
        REQUIRE(help.code == cli::ExitCode::Ok);
        CHECK(help.err.empty());
        CHECK(help.out.find("usage: netlab " + std::string(sub.name)) != std::string::npos);
        CHECK(help.out.find("exit codes:") != std::string::npos);
        CHECK_FALSE(options_of(std::string(sub.name)).empty());
        // Nothing in a help text is indented with a tab or ends in a space.
        CHECK(help.out.find('\t') == std::string::npos);
        CHECK(help.out.find(" \n") == std::string::npos);
    }
}
