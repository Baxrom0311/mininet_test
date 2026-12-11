// Starting a simulation, watching it, and stopping it.
//
// A RUN IS A SEPARATE PROCESS, NOT A THREAD. That is the one decision in this file worth
// defending: a simulation that crashes, exhausts memory or gets stuck in a model's own loop must
// not take the user's unsaved document with it. A thread shares the address space, so a bad
// pointer in a model under development ends the editor; a child process ends itself, and the
// editor shows what it said on its way out. The cost is that progress has to travel over a pipe
// instead of a variable, which is what the rest of this file is about.
//
// It is also Qt-free, like everything else in `ui::core`: `posix_spawn`, one pipe, and a
// non-blocking read that a view calls from a timer. The editor's event loop is not involved, so
// a headless test drives exactly the same code the application does.
#pragma once

#include <csignal>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"

namespace netlab::ui {

// What to run. The fields are the options of `netlab run`, because that is the program that runs
// a model in this tree; `command_line()` turns them into the argument vector, which a view can
// show the user and a test can check without starting anything.
struct RunRequest {
    std::string exe;         // the simulator binary (absolute path)
    std::string model_path;  // the .nlm the document was saved to
    std::string scenario;    // empty = the model's first scenario
    std::optional<std::uint64_t> seed;
    std::optional<SimTime> duration;
    std::string out_dir;  // empty = run without writing a results directory
    std::vector<std::string> stats;
    unsigned threads = 1;
    // Progress costs something: the kernel is stepped in windows so that it can report, which
    // cuts more windows than a plain run. It is on by default because an editor that shows no
    // progress for a ten-minute run is worse than a run that takes a little longer.
    bool progress = true;
    bool force = false;  // replace a non-empty output directory
    std::vector<std::string> extra_args;

    std::vector<std::string> command_line() const;
};

enum class RunState : std::uint8_t {
    Idle = 0,   // nothing has been started
    Running,    // the child is alive
    Finished,   // it exited with code 0
    Failed,     // it exited with a non-zero code, or died of a signal
    Cancelled,  // it ended after `cancel()` was asked for
};

const char* describe(RunState s);

// How much of a run's transcript is kept.
//
// The child's stdout and stderr share one pipe, and what comes down it is not under this
// program's control: a model under development with a print in a packet-arrival handler writes a
// line per event, and a simulation left running over lunch can produce gigabytes of them. An
// editor that kept every byte would be an editor that died of someone else's debugging. Past
// this many bytes the MIDDLE is dropped, with a line saying so: the beginning is where a run
// says what it is doing, and the end is where it says what went wrong, and both of those are
// what a user reads.
inline constexpr std::size_t kMaxRunOutputBytes = 4u * 1024u * 1024u;
inline constexpr std::size_t kRunOutputHeadBytes = 1u * 1024u * 1024u;

// What the child has reported about how far it has got. `known` is false until the first
// progress line arrives, which matters: a progress bar that sits at zero because nothing has
// been reported yet should not look like a run that is stuck at zero per cent.
struct RunProgress {
    bool known = false;
    double fraction = 0.0;   // 0..1
    double sim_seconds = 0.0;
    std::uint64_t events = 0;

    bool operator==(const RunProgress&) const = default;
};

// One run. Not copyable and not movable: it owns a process and a file descriptor, and a copy of
// either would be a second owner of the same child.
class RunProcess {
public:
    RunProcess() = default;
    ~RunProcess();
    RunProcess(const RunProcess&) = delete;
    RunProcess& operator=(const RunProcess&) = delete;

    // Starts the child. The error is a sentence for the user ("could not start ...: No such
    // file or directory"), because there is nothing a caller can do with an errno but say it.
    std::expected<void, std::string> start(const RunRequest& request);

    // Reads whatever the child has written, updates the progress and the state, and reaps the
    // child if it has ended. Never blocks. Returns true while the run is still going, so a view
    // can drive it from a timer: `if (!run.poll()) stop_the_timer();`
    bool poll();

    // Polls until the run ends. `timeout_ms` of -1 waits as long as it takes; otherwise it gives
    // up and returns false with the child still running, which is what a test wants and what a
    // "close the window" path wants before it resorts to `cancel()`.
    bool wait(int timeout_ms = -1);

    // Asks the child to stop: SIGTERM first, so that it can close what it has written, and
    // SIGKILL if it is still there `grace_ms` later (the escalation happens inside `poll`, which
    // is where the clock is already being looked at). A `grace_ms` of 0 sends SIGKILL alone -
    // sending both at once would leave which of them ends the child to a race. A run that ends
    // after this reports
    // `RunState::Cancelled` whatever its exit status was - a simulation killed mid-write may
    // exit any way it likes, and the user asked for it to stop, so that is not a failure.
    void cancel(int grace_ms = 2000);

    RunState state() const { return state_; }
    bool running() const { return state_ == RunState::Running; }
    // Valid once the run has ended: the exit code, or -1 when a signal ended it.
    int exit_code() const { return exit_code_; }
    // The signal that ended it, or 0.
    int signal() const { return signal_; }
    const RunProgress& progress() const { return progress_; }
    // What the child wrote to its standard output and standard error, in the order it arrived.
    // This is what the run window shows, and what a failed run is diagnosed from. It is capped
    // at `kMaxRunOutputBytes`; `output_elided()` is how many bytes were dropped out of the
    // middle, and is 0 for every run that says less than that.
    const std::string& output() const { return output_; }
    std::size_t output_elided() const { return elided_; }
    // One line for a status bar: "finished", "exit code 3", "stopped (signal 15)".
    std::string summary() const;

private:
    void drain();              // read what is there, parse progress lines
    void consume(const std::string& line);
    void cap_output();         // drop the middle of a transcript that has outgrown its cap
    bool reap(bool blocking);  // true when the child was reaped

    ::pid_t pid_ = -1;
    int fd_ = -1;  // read end of the child's output pipe
    RunState state_ = RunState::Idle;
    int exit_code_ = 0;
    int signal_ = 0;
    RunProgress progress_;
    std::string output_;
    std::size_t elided_ = 0;
    std::string pending_;  // the tail of a line the last read cut in half
    bool cancelled_ = false;
    bool killed_ = false;
    int grace_ms_ = 0;
    std::int64_t cancel_at_ms_ = 0;
};

// Parses one progress line of `netlab run --progress`, which looks like
//
//   netlab: t=0.5s 50.0% events=12345
//
// (with a `seed=N` tag in front of `t=` in a sweep). Nothing but the three values is taken from
// it, and a line that is not a progress line leaves the result alone - the same stream carries
// warnings and errors, and a warning that happens to contain a per-cent sign must not move the
// progress bar. Exposed so that the parsing is testable without starting a process.
bool parse_progress_line(const std::string& line, RunProgress* out);

}  // namespace netlab::ui
