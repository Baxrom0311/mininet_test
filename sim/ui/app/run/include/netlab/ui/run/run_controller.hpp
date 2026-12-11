// One simulation, watched from a timer.
//
// `ui::RunProcess` (sim/ui/core) owns the child process and promises one thing this class is
// built around: `poll()` NEVER BLOCKS. So there is no thread here, no `waitpid` in the event
// loop and nothing that can make the interface stop repainting while a simulation runs - a
// `QTimer` asks the run how it is getting on, and the answer is two signals.
//
// WHO OWNS THE RUN. The controller is owned by the run EDITOR, not by the run dialog, and that
// is the decision behind "what happens to a run when the window closes" (sim/docs/ui-run.md):
// closing the dialog closes a VIEW of the run, and the run goes on. The run ends when the
// editor goes, which is when the application goes - `RunProcess`'s destructor sends SIGKILL and
// reaps, because a simulation still writing into a results directory that nothing is watching
// any more is worse than one that stops.
#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

#include "netlab/ui/run_driver.hpp"

namespace netlab::ui::run {

// How often the run is asked how far it has got. 100 ms is four frames at 40 Hz: slow enough
// that a run producing a line per event does not spend the interface's whole budget being
// drained, fast enough that a Cancel feels immediate. `netlab run --progress` reports a hundred
// times over a run, so for anything longer than ten seconds the bar moves before the timer is
// the limit.
inline constexpr int kPollIntervalMs = 100;

class RunController final : public QObject {
    Q_OBJECT

public:
    explicit RunController(QObject* parent = nullptr);
    ~RunController() override;

    // Starts `request`. False with `*error` set when the child could not be started at all (a
    // simulator that is not there, which is the common one); the state is then unchanged and
    // `finished` is NOT emitted, because nothing ran.
    bool start(const ui::RunRequest& request, QString* error);

    // Asks the run to stop: SIGTERM, then SIGKILL after `grace_ms`, which `RunProcess` escalates
    // from inside `poll()`. A run that ends after this reports `Cancelled` whatever its exit
    // status was.
    void cancel(int grace_ms = 2000);

    bool busy() const { return process_.running(); }
    ui::RunState state() const { return process_.state(); }
    const ui::RunProcess& process() const { return process_; }
    const ui::RunRequest& request() const { return request_; }
    // Where the finished run wrote its results, or "" when it was asked not to write any.
    QString out_dir() const;
    // One line for a status area: what the run is doing, or how it ended.
    QString status_line() const;

Q_SIGNALS:
    // The run said something: new progress, new output, or both. Emitted from the timer, at most
    // once per tick, and only while the run is going.
    void progressed();
    // The run has ended, whichever way. `state()` says how. Emitted exactly once per run.
    void finished();

private:
    void tick();

    ui::RunProcess process_;
    ui::RunRequest request_;
    QTimer timer_;
};

}  // namespace netlab::ui::run
