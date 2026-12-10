#pragma once
// Configuration of the two Frame Relay modules, written as the attribute tree the models read.
//
// `apply_config` writes plain structs into the network's attribute store before the run, and
// `read_config` reads them back the way the process does, so a round trip is testable and the
// same tree can come from a model file instead (sim/docs/framerelay.md section 9).
#include <cstdint>
#include <string>
#include <vector>

#include "netlab/framerelay/constants.hpp"
#include "netlab/framerelay/pvc.hpp"
#include "netlab/process/module.hpp"

namespace netlab::framerelay {

using process::Network;
using process::ObjId;

// ---- the switch --------------------------------------------------------------------------------

// One row of the switching table, both directions written separately.
struct SwitchRowConfig {
    std::int32_t in_port = 0;
    std::int32_t in_dlci = kDlciUserMin;
    std::int32_t out_port = 0;
    std::int32_t out_dlci = kDlciUserMin;
};

// Buffer thresholds, as fractions of the per-subqueue buffer capacity. The six defaults are the
// reference's own; `validate()` says when a set is not monotone.
struct CongestionThresholds {
    double enable_congestion = kDefaultEnableCongestion;
    double start_discarding_de = kDefaultStartDiscardingDe;
    double start_discarding_all = kDefaultStartDiscardingAll;
    double stop_discarding_all = kDefaultStopDiscardingAll;
    double stop_discarding_de = kDefaultStopDiscardingDe;
    double disable_congestion = kDefaultDisableCongestion;

    // Empty when the set is usable. The reference does not check this at all, and a set that is
    // not monotone there silently produces a switch that never leaves a discard state; we only
    // report it (the process logs it and carries on with the configured numbers) rather than
    // changing the behaviour, so the reference's own result is still reproducible.
    std::vector<std::string> problems() const;
};

struct SwitchConfig {
    std::int32_t port_count = 2;
    std::uint64_t buffer_capacity_bits = kDefaultBufferCapacityBits;
    // "Network action on DE bit": when on, the switch itself sets DE on a frame that arrives
    // while the output buffer is above the congestion threshold. The reference's default is on.
    bool network_action_on_de = true;
    CongestionThresholds thresholds{};
    // Line rate of each port, bits/s, used for the serialisation delay out of the subqueue.
    // One entry per port; a missing entry means `default_rate_bps`.
    std::vector<double> port_rate_bps;
    double default_rate_bps = kRateT1;
    std::vector<SwitchRowConfig> table;
    // Register the `Frame Relay Cloud.*` local statistics as well as the two global ones.
    bool cloud_statistics = true;
};

void apply_config(Network& net, ObjId switch_module, const SwitchConfig& cfg);
SwitchConfig read_switch_config(ObjId switch_module);

// ---- the access (FRAD) module ------------------------------------------------------------------

struct AccessConfig {
    // One row per PVC. The row order is the PVC index the per-PVC statistics are dimensioned by,
    // which is how the reference indexes them (its `conn_index`).
    std::vector<AccessPvc> pvcs;
    // Line rate of each port, bits/s (one entry per port; missing means `default_rate_bps`).
    std::vector<double> port_rate_bps;
    double default_rate_bps = kRateT1;
    // Largest frame the network carries, octets, including the frame's own overhead. A payload
    // that does not fit is dropped (we do not segment; deviation FR-D4). 4032 is the
    // reference's own default for this attribute, and it refuses anything below 262 octets.
    std::uint32_t max_frame_octets = 4032;
    // SNAP instead of NLPID encapsulation for IP.
    bool snap_encapsulation = false;
    // Per-PVC statistics are only registered for indices below this, which is what the
    // reference does with its own per-connection statistic limit. 1024 is the limit the
    // reference compiles in.
    std::int32_t pvc_statistic_limit = 1024;
};

void apply_config(Network& net, ObjId access_module, const AccessConfig& cfg);
AccessConfig read_access_config(ObjId access_module);

}  // namespace netlab::framerelay
