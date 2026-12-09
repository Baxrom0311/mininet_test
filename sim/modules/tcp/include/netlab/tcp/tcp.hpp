#pragma once
// One-call set-up of the TCP module: registers the packet and ICI formats and the process models
// `tcp_manager_v3` and `tcp_conn_v3` in a network.
#include "netlab/process/module.hpp"

namespace netlab::tcp {

void register_tcp(process::Network& net);

}  // namespace netlab::tcp
