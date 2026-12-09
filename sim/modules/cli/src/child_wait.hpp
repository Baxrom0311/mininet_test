#pragma once
// The one POSIX process-control primitive a parallel sweep needs, in its own header so that the
// portable part of the CLI (and `netlab run`) never pulls <sys/types.h> in.
#include <sys/types.h>

namespace netlab::cli {

// waitpid(-1, &status, 0) with EINTR retried. A signal handler installed by whoever hosts the
// library (the CLI itself installs none) must not make a parallel sweep abandon a child that is
// still writing into the sweep directory. Returns the reaped pid, or -1 with errno set for a
// reason that is not EINTR.
pid_t wait_any_child(int& status);

}  // namespace netlab::cli
