#pragma once
// Registration of the module's process models and packet formats.
#include "netlab/process/module.hpp"

namespace netlab::framerelay {

// Registers `fr_access` and `fr_switch` in the network's process-model registry and the three
// packet/ICI formats in its format registry. Idempotent.
void register_models(process::Network& net);

}  // namespace netlab::framerelay
