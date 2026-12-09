#pragma once
// One call that makes the ARP layer available on a network: the packet and ICI formats plus the
// `ip_arp_v4` process model.
#include "netlab/arp/ip_arp_v4.hpp"
#include "netlab/process/module.hpp"

namespace netlab::arp {

// Registers `ip_arp_v4` in `reg` (idempotent: a second call is a no-op and reports success).
process::KpStatus register_arp_models(process::ProcessModelRegistry& reg);

// Formats + models in one step.
void register_arp(process::Network& net);

}  // namespace netlab::arp
