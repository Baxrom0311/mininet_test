#include "netlab/ui/run_driver.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <string_view>
#include <vector>

namespace netlab::ui {
namespace {

// The only clock in this library, and it measures nothing that a simulation result depends on:
// how long to wait between asking a stopping child whether it has stopped. The determinism rule
// in sim/CONTRACT.md is about what a run produces, and this is about when a window repaints.
std::int64_t now_ms() {
    const auto t = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(t).count();
}

void sleep_ms(int ms) {
    ::timespec ts{};
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = static_cast<long>(ms % 1000) * 1'000'000L;
    while (::nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        // Interrupted by a signal: finish the remaining time (nanosleep rewrote `ts`).
    }
}

bool parse_double_exact(std::string_view text, double* out) {
    if (text.empty()) return false;
    double v = 0.0;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return false;
    // `from_chars` accepts "nan" and "inf", and the child's stdout and stderr share this pipe:
    // anything a model's own printing puts there is parsed by the same code. A NaN passes every
    // range check that follows it (a comparison with NaN is false), so it would reach a progress
    // bar as a width, and converting it to an int there is undefined behaviour. It is refused
    // here, where there is still a "this is not a progress line" to return.
    if (!std::isfinite(v)) return false;
    *out = v;
    return true;
}

bool parse_u64(std::string_view text, std::uint64_t* out) {
    if (text.empty()) return false;
    std::uint64_t v = 0;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return false;
    *out = v;
    return true;
}

std::vector<std::string_view> split_whitespace(const std::string& line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
        if (i > start) out.emplace_back(line.data() + start, i - start);
    }
    return out;
}

}  // namespace

const char* describe(RunState s) {
    switch (s) {
        case RunState::Idle: return "not started";
        case RunState::Running: return "running";
        case RunState::Finished: return "finished";
        case RunState::Failed: return "failed";
        case RunState::Cancelled: return "cancelled";
    }
    return "unknown";
}

// --- the command line -----------------------------------------------------------------------

std::vector<std::string> RunRequest::command_line() const {
    std::vector<std::string> argv{exe, "run", model_path};
    if (!scenario.empty()) {
        argv.emplace_back("--scenario");
        argv.push_back(scenario);
    }
    if (seed) {
        argv.emplace_back("--seed");
        argv.push_back(std::to_string(*seed));
    }
    if (duration) {
        // Picoseconds, which the duration parser takes with a `ps` suffix. Anything else would
        // go through a decimal number of seconds, and a round trip through a double is how a
        // 1-picosecond difference between what the editor shows and what the run does appears.
        argv.emplace_back("--duration");
        argv.push_back(std::to_string(duration->ps()) + "ps");
    }
    if (!out_dir.empty()) {
        argv.emplace_back("--out");
        argv.push_back(out_dir);
        if (force) argv.emplace_back("--force");
    }
    for (const std::string& s : stats) {
        argv.emplace_back("--stats");
        argv.push_back(s);
    }
    if (threads > 1) {
        argv.emplace_back("--threads");
        argv.push_back(std::to_string(threads));
    }
    if (progress) argv.emplace_back("--progress");
    for (const std::string& a : extra_args) argv.push_back(a);
    return argv;
}

// --- progress parsing -----------------------------------------------------------------------

bool parse_progress_line(const std::string& line, RunProgress* out) {
    bool have_t = false, have_pct = false, have_events = false;
    double sim_seconds = 0.0, pct = 0.0;
    std::uint64_t events = 0;
    for (std::string_view tok : split_whitespace(line)) {
        if (tok.starts_with("t=") && tok.ends_with("s")) {
            if (parse_double_exact(tok.substr(2, tok.size() - 3), &sim_seconds)) have_t = true;
        } else if (tok.ends_with("%")) {
            if (parse_double_exact(tok.substr(0, tok.size() - 1), &pct)) have_pct = true;
        } else if (tok.starts_with("events=")) {
            if (parse_u64(tok.substr(7), &events)) have_events = true;
        }
    }
    // All three, or it is not a progress line. The same stream carries warnings, and a warning
    // that happens to end a word with a per-cent sign must not move the progress bar.
    if (!have_t || !have_pct || !have_events) return false;
    out->known = true;
    out->sim_seconds = sim_seconds;
    out->fraction = pct < 0.0 ? 0.0 : (pct > 100.0 ? 1.0 : pct / 100.0);
    out->events = events;
    return true;
}

// --- RunProcess -----------------------------------------------------------------------------

RunProcess::~RunProcess() {
    // A destructor must not leave a child running: the editor would be gone and the simulation
    // would keep writing into a results directory nobody is watching.
    if (pid_ > 0) {
        ::kill(pid_, SIGKILL);
        reap(true);
    }
    if (fd_ >= 0) ::close(fd_);
}

std::expected<void, std::string> RunProcess::start(const RunRequest& request) {
    if (state_ == RunState::Running) return std::unexpected("a run is already going");
    if (request.exe.empty()) return std::unexpected("no simulator binary was given");
    if (request.model_path.empty()) return std::unexpected("no model file was given");

    // A RunProcess may be started again after a run has ended, and the previous run's read end
    // can still be open - nothing forces a caller to poll until EOF. Closing it here is what
    // keeps starting ten runs from costing ten file descriptors.
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    output_.clear();
    elided_ = 0;
    pending_.clear();
    progress_ = RunProgress{};
    exit_code_ = 0;
    signal_ = 0;
    cancelled_ = false;
    killed_ = false;
    grace_ms_ = 0;
    cancel_at_ms_ = 0;

    std::array<int, 2> fds{-1, -1};
    if (::pipe(fds.data()) != 0) {
        return std::unexpected(std::string("could not make a pipe: ") + std::strerror(errno));
    }
    // The read end never blocks (a view polls it from a timer) and is not inherited by anything
    // this process starts later.
    if (::fcntl(fds[0], F_SETFL, O_NONBLOCK) != 0 || ::fcntl(fds[0], F_SETFD, FD_CLOEXEC) != 0) {
        const std::string why = std::strerror(errno);
        ::close(fds[0]);
        ::close(fds[1]);
        return std::unexpected("could not set up the pipe: " + why);
    }

    const std::vector<std::string> args = request.command_line();
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    ::posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return std::unexpected("could not prepare the child's file descriptors");
    }
    // Both streams go down one pipe, in the order the child wrote them: the run window shows
    // one transcript, and a warning that explains a failure stays next to the failure.
    int rc = ::posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    if (rc == 0) rc = ::posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);
    if (rc == 0) rc = ::posix_spawn_file_actions_addclose(&actions, fds[0]);
    if (rc == 0) rc = ::posix_spawn_file_actions_addclose(&actions, fds[1]);

    ::pid_t pid = -1;
    if (rc == 0) {
        rc = ::posix_spawn(&pid, request.exe.c_str(), &actions, nullptr, argv.data(), ::environ);
    }
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(fds[1]);
    if (rc != 0) {
        ::close(fds[0]);
        return std::unexpected("could not start " + request.exe + ": " + std::strerror(rc));
    }

    pid_ = pid;
    fd_ = fds[0];
    state_ = RunState::Running;
    return {};
}

void RunProcess::consume(const std::string& line) { parse_progress_line(line, &progress_); }

void RunProcess::cap_output() {
    if (output_.size() <= kMaxRunOutputBytes) return;
    // Keep the head, which says what the run is, and the most recent bytes, which say how it is
    // going or what it died of. Trim well below the cap rather than to it, so that this costs
    // one copy per megabyte of output and not one per read. The marker is a fixed string, so
    // what the next trim drops of it is a known number and `elided_` stays a count of the
    // CHILD's bytes.
    static constexpr std::string_view kMarker =
        "\n[... the middle of this run's output is not kept; the beginning and the end are ...]\n";
    const std::size_t drop_from = kRunOutputHeadBytes;
    const std::size_t drop_to = output_.size() - kMaxRunOutputBytes / 2;
    if (drop_to <= drop_from + kMarker.size()) return;
    const std::size_t dropped = drop_to - drop_from;
    elided_ += dropped - (elided_ == 0 ? 0 : kMarker.size());
    output_.replace(drop_from, dropped, kMarker);
}

void RunProcess::drain() {
    if (fd_ < 0) return;
    std::array<char, 4096> buf{};
    for (;;) {
        const ::ssize_t n = ::read(fd_, buf.data(), buf.size());
        if (n > 0) {
            const auto count = static_cast<std::size_t>(n);
            output_.append(buf.data(), count);
            cap_output();
            pending_.append(buf.data(), count);
            // A progress line is short. Megabytes with no newline in them are not one, and
            // holding them all would be a second unbounded buffer: keep the recent tail, which
            // is the only part a line could end in.
            constexpr std::size_t kMaxPendingBytes = 64u * 1024u;
            if (pending_.size() > kMaxPendingBytes &&
                pending_.find('\n') == std::string::npos) {
                pending_.erase(0, pending_.size() - kMaxPendingBytes);
            }
            for (;;) {
                const std::size_t nl = pending_.find('\n');
                if (nl == std::string::npos) break;
                consume(pending_.substr(0, nl));
                pending_.erase(0, nl + 1);
            }
            continue;
        }
        if (n == 0) {
            // Every writer is gone. Close the read end here rather than reading zero for ever.
            ::close(fd_);
            fd_ = -1;
            if (!pending_.empty()) {
                consume(pending_);
                pending_.clear();
            }
            return;
        }
        if (errno == EINTR) continue;
        return;  // EAGAIN: nothing there yet, which is the normal case
    }
}

bool RunProcess::reap(bool blocking) {
    if (pid_ <= 0) return false;
    int status = 0;
    ::pid_t w = 0;
    do {
        w = ::waitpid(pid_, &status, blocking ? 0 : WNOHANG);
    } while (w < 0 && errno == EINTR);
    if (w == 0) return false;  // still running
    if (w < 0) {
        // The child is unreachable - it was reaped elsewhere, or never existed. Report it as a
        // failure rather than waiting for something that will never arrive.
        pid_ = -1;
        state_ = cancelled_ ? RunState::Cancelled : RunState::Failed;
        exit_code_ = -1;
        return true;
    }
    pid_ = -1;
    drain();  // whatever it wrote on its way out
    if (WIFEXITED(status)) {
        exit_code_ = WEXITSTATUS(status);
        signal_ = 0;
        state_ = cancelled_ ? RunState::Cancelled
                            : (exit_code_ == 0 ? RunState::Finished : RunState::Failed);
    } else if (WIFSIGNALED(status)) {
        exit_code_ = -1;
        signal_ = WTERMSIG(status);
        state_ = cancelled_ ? RunState::Cancelled : RunState::Failed;
    } else {
        exit_code_ = -1;
        state_ = cancelled_ ? RunState::Cancelled : RunState::Failed;
    }
    return true;
}

bool RunProcess::poll() {
    if (state_ != RunState::Running) return false;
    drain();
    if (cancelled_ && !killed_ && pid_ > 0 && now_ms() - cancel_at_ms_ >= grace_ms_) {
        // It was asked to stop and did not. A simulation can be inside a model's own loop with
        // no interrupt to come, so there has to be an end to the asking.
        ::kill(pid_, SIGKILL);
        killed_ = true;
    }
    reap(false);
    return state_ == RunState::Running;
}

bool RunProcess::wait(int timeout_ms) {
    const std::int64_t deadline = timeout_ms < 0 ? 0 : now_ms() + timeout_ms;
    for (;;) {
        if (!poll()) return true;  // ended, or was never started
        if (timeout_ms >= 0 && now_ms() >= deadline) return false;
        sleep_ms(2);
    }
}

void RunProcess::cancel(int grace_ms) {
    if (state_ != RunState::Running || pid_ <= 0) return;
    grace_ms_ = grace_ms < 0 ? 0 : grace_ms;
    cancel_at_ms_ = now_ms();
    cancelled_ = true;
    if (grace_ms_ == 0) {
        // No grace means no asking: sending both leaves which signal ends the child to a race,
        // and a caller that allowed no time to close anything down meant the second one.
        ::kill(pid_, SIGKILL);
        killed_ = true;
        return;
    }
    ::kill(pid_, SIGTERM);
}

std::string RunProcess::summary() const {
    switch (state_) {
        case RunState::Idle: return "not started";
        case RunState::Running: return "running";
        case RunState::Finished: return "finished";
        case RunState::Cancelled:
            return signal_ != 0 ? "cancelled (signal " + std::to_string(signal_) + ")" : "cancelled";
        case RunState::Failed:
            if (signal_ != 0) return "stopped (signal " + std::to_string(signal_) + ")";
            return "exit code " + std::to_string(exit_code_);
    }
    return "unknown";
}

}  // namespace netlab::ui
