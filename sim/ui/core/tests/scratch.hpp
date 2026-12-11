#pragma once
// A directory for files a test has to put on a real disk, and nothing left behind afterwards.
//
// Two rules, both learned on this machine. The name carries the process id, because two builds of
// this suite can be running at once and one of them truncating the file the other is reading is a
// failure that is not in the code. And the directory goes when the process ends, because TMPDIR
// here is a shared build cache and a suite that is run a few hundred times should not leave a few
// hundred directories in it. `tests/test_run_driver.cpp` has had its own `TempDir` for the same
// reasons for longer; this is the same bargain for test files that want one path at a time rather
// than a directory object to pass around, so each of them declares one of these at file scope.
#include <unistd.h>

#include <filesystem>
#include <string>
#include <system_error>

namespace netlab::ui::test {

class Scratch {
public:
    explicit Scratch(const char* tag)
        : path_(std::filesystem::temp_directory_path() /
                (std::string("netlab_ui_core_") + tag + "_" +
                 std::to_string(static_cast<long long>(::getpid())))) {}

    ~Scratch() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    Scratch(const Scratch&) = delete;
    Scratch& operator=(const Scratch&) = delete;

    // Made on first use, so a filtered run that asks for none of this file's cases makes nothing.
    std::string file(const char* leaf) const {
        std::error_code ec;
        if (!made_) {
            std::filesystem::remove_all(path_, ec);
            std::filesystem::create_directories(path_, ec);
            made_ = true;
        }
        return (path_ / leaf).string();
    }

private:
    std::filesystem::path path_;
    mutable bool made_ = false;
};

}  // namespace netlab::ui::test
