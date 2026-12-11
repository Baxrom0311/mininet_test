#include "netlab/ui/run/run_controller.hpp"

#include <cstddef>

namespace netlab::ui::run {

RunController::RunController(QObject* parent) : QObject(parent) {
    timer_.setInterval(kPollIntervalMs);
    connect(&timer_, &QTimer::timeout, this, &RunController::tick);
}

// The timer is stopped before the process is destroyed, which is the ordinary order of
// destruction here anyway; it is written out because the destructor of `RunProcess` kills and
// reaps the child, and a tick that ran in between would poll a process that is being torn down.
RunController::~RunController() { timer_.stop(); }

bool RunController::start(const ui::RunRequest& request, QString* error) {
    if (process_.running()) {
        if (error != nullptr) *error = QStringLiteral("a run is already going");
        return false;
    }
    const auto started = process_.start(request);
    if (!started) {
        // `RunProcess::start` hands back a sentence rather than an errno, because there is
        // nothing a caller can do with an errno but say it.
        if (error != nullptr) *error = QString::fromStdString(started.error());
        return false;
    }
    request_ = request;
    timer_.start();
    return true;
}

void RunController::cancel(int grace_ms) {
    if (!process_.running()) return;
    process_.cancel(grace_ms);
    // No poll here: the escalation to SIGKILL happens inside `poll()`, and the next tick is
    // where it belongs. Cancelling does not end the run - the child decides when it goes - so
    // `finished` is emitted from the tick that reaps it, exactly like any other ending.
}

QString RunController::out_dir() const { return QString::fromStdString(request_.out_dir); }

QString RunController::status_line() const {
    switch (process_.state()) {
        case ui::RunState::Idle:
            return QStringLiteral("no run has been started");
        case ui::RunState::Running: {
            const ui::RunProgress& p = process_.progress();
            if (!p.known) {
                // Not "0 %": a bar sitting at zero because the run has not said anything yet
                // looks exactly like a run stuck at zero per cent, and those are different
                // things to a user deciding whether to cancel.
                return QStringLiteral("running (no progress reported yet)");
            }
            return QStringLiteral("running: t = %1 s, %2 %, %3 events")
                .arg(p.sim_seconds, 0, 'g', 6)
                .arg(p.fraction * 100.0, 0, 'f', 1)
                .arg(p.events);
        }
        case ui::RunState::Finished:
            return QStringLiteral("finished");
        case ui::RunState::Cancelled:
            // Whatever its exit status: a simulation killed mid-write may exit any way it likes,
            // and the user asked for it to stop, so this is not a failure (ui-core.md 6).
            return QStringLiteral("cancelled: %1").arg(QString::fromStdString(process_.summary()));
        case ui::RunState::Failed:
            return QStringLiteral("failed: %1").arg(QString::fromStdString(process_.summary()));
    }
    return QStringLiteral("unknown");
}

void RunController::tick() {
    const ui::RunProgress before = process_.progress();
    const std::size_t said = process_.output().size();
    if (!process_.poll()) {
        timer_.stop();
        Q_EMIT finished();
        return;
    }
    if (!(process_.progress() == before) || process_.output().size() != said) Q_EMIT progressed();
}

}  // namespace netlab::ui::run
