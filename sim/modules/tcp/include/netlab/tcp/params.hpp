#pragma once
// The `TCP Parameters` compound attribute: base defaults, the symbol maps of every row, the
// node-level presets and the loader (sim/docs/spec-tcp.md section 7).
//
// A node carries the compound as the module attribute "TCP Parameters" whose value is a preset
// name ("Default", "Reno", "Solaris 2.6", ...). Individual rows are overridden with the
// attribute "TCP Parameters.<row name>", which is how the GUI edits a single row; the loader
// applies the preset first and the explicit rows afterwards.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/types.hpp"
#include "netlab/tcp/constants.hpp"

namespace netlab::tcp {

struct RetransThresholds {
    RetransLimitMode mode = RetransLimitMode::attempts_based;
    std::int64_t connect_attempts = 3;    // -1 = "Not Applicable"
    std::int64_t data_attempts = 6;       // -1 = "Not Applicable"
    double connect_interval = 180.0;      // -1 = "Not Applicable"
    double data_interval = 480.0;         // -1 = "Not Applicable"
};

struct TcpParams {
    std::int64_t mss = TCPC_MSS_AUTO_ASSIGNED;
    std::int64_t recv_buffer = 8760;  // -1 = "Default" -> min(4*MSS, 65535)
    BufferAdjust recv_buffer_adjust = BufferAdjust::none;
    double recv_buffer_threshold = 0.0;
    DelayedAckMode delayed_ack = DelayedAckMode::segment_and_clock;
    double max_ack_delay = 0.2;
    std::int64_t max_ack_segments = 2;
    std::int64_t slow_start_initial_count = 2;  // -1 = "As defined in RFC-2414"
    bool fast_retransmit = false;
    std::int64_t dup_ack_threshold = 3;
    FastRecovery fast_recovery = FastRecovery::none;
    OptStatus window_scaling = OptStatus::disabled;
    OptStatus sack = OptStatus::disabled;
    OptStatus ecn = OptStatus::disabled;
    SendThreshold segment_send_threshold = SendThreshold::mss_boundary;
    std::int64_t active_conn_threshold = -1;  // -1 = Unlimited
    NagleMode nagle = NagleMode::disabled;
    bool karn = true;
    OptStatus timestamp = OptStatus::disabled;
    double timestamp_clock_tick_ms = 500.0;
    std::int64_t initial_seq_num = TCPC_ISS_AUTO_COMPUTE;
    RetransThresholds retrans{};
    double initial_rto = 3.0;
    double rto_min = 1.0;
    double rto_max = 64.0;
    double rtt_gain = 0.125;
    double deviation_gain = 0.25;
    double deviation_coefficient = 4.0;
    double timer_granularity = 0.5;  // -1 = "Not Used"
    double persistence_timeout = 1.0;
    bool print_connection_info = false;
    bool accelerated_open = false;
    bool send_fin_with_data = false;
    std::string version_flavor = "Unspecified";

    // Internal congestion-control flavour (section 4.5). `sack_negotiated` forces Reno when the
    // flavour would otherwise be Basic or Tahoe.
    Flavour flavour(bool sack_negotiated, std::vector<std::string>* log = nullptr) const;
    SimTime granularity() const;  // SimTime{} when "Not Used"
};

struct PresetResult {
    TcpParams params;
    int overrides = 0;                  // rows the preset overrides (section 7.2 bracket counts)
    std::vector<std::string> warnings;  // e.g. a symbol outside the row's enumeration
};

// Named preset of the compound's symbol map; nullopt when the name is unknown.
std::optional<PresetResult> tcp_preset(std::string_view name);
std::vector<std::string_view> tcp_preset_names();

// Applies one row of the compound. Returns an error string when the value cannot be used (the
// caller logs it and keeps the previous value, as the model's loader does).
std::optional<std::string> apply_tcp_attr(TcpParams& p, std::string_view row, const process::AttrValue& v);

// Row names of the compound, in the order of section 7.1 (used by the loader and by tests).
std::vector<std::string_view> tcp_attr_rows();

}  // namespace netlab::tcp
