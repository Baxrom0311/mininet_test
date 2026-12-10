#pragma once
// The IS-IS simulation log (spec-isis.md section 20): seven handles, of which three are ever
// written to, and the eight writer functions, each with its own message.
//
// The KP layer's `op_prg_log_handle_create` does not enforce the per-category entry limit, so
// the limit of spec 16.3 (default 25) is counted here, per category, per node.
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/isis/config.hpp"
#include "netlab/isis/const.hpp"
#include "netlab/isis/id.hpp"
#include "netlab/isis/pdu.hpp"
#include "netlab/process/module.hpp"

namespace netlab::isis {

enum class LogCategory : std::uint8_t { Protocol, Configuration, Lowlevel, Results };

// The seven handles of spec 20.1, in declaration order.
enum class LogHandleId : std::uint8_t {
    ProtocolError = 0,
    ProtocolWarning,
    ConfigError,
    ConfigWarning,
    KpError,
    ResultsWarning,
    PacketDiscard,
};
inline constexpr std::size_t kNumLogHandles = 7;

LogCategory category_of(LogHandleId h);
std::string_view category_name(LogCategory c);
std::string_view subclass_name(LogHandleId h);

// The eight writers of spec 20.2.
enum class LogKind : std::uint8_t {
    NoNetConfigured,            // configuration error
    InvalidNet,                 // configuration error
    TooManyNets,                // configuration warning
    NetsWithDifferentSystemId,  // configuration error
    MisconfiguredInterface,     // configuration warning
    MissingInterfaceAttrRow,    // configuration warning
    IntfMetricTooLarge,         // configuration warning
    DiscardPacket,              // packet discard
    // Our own addition: the model is simply silent on a node that is failed at the IS-IS start
    // time, because the interrupts that would start it stay disabled (spec 4.1).
    NodeFailedAtStart,          // configuration warning
};
LogHandleId handle_of(LogKind k);
std::string_view log_name(LogKind k);

struct LogEntry {
    LogKind kind = LogKind::NoNetConfigured;
    LogHandleId handle = LogHandleId::ConfigError;
    std::string text;
};

// One per node. Creates the seven handles on first use, enforces the per-category limits, and
// keeps a history the tests read. The history is bounded by the limits, so it cannot grow.
class Logger {
public:
    void init(const SimAttrs& attrs);
    void write(LogKind kind, std::string text);
    // True when `write` would keep an entry of this kind. A false answer ACCOUNTS the
    // suppression exactly as `write` does, so a hot writer can skip formatting its message
    // without changing `entries()`, the handle writes or `suppressed()`. It exists because the
    // packet-discard message is built once per discarded PDU -- for every hello of every other
    // member of a LAN whose hub keeps forwarding after one circuit goes down, for the rest of
    // the run -- and was formatted and then thrown away past the limit.
    bool would_write(LogKind kind);
    const std::vector<LogEntry>& entries() const { return entries_; }
    std::size_t count(LogKind k) const;
    std::size_t count(LogHandleId h) const;
    std::size_t suppressed() const { return suppressed_; }

    // The two unconditional diagnostics of spec 20.3, routed to the network log at the same
    // severities rather than to a debugger.
    static void diagnostic_major(std::string_view text);
    static void diagnostic_minor(std::string_view text);

private:
    int limit_of(LogCategory c) const;
    std::array<process::ProcessorModule::LogHandle, kNumLogHandles> handles_{};
    std::array<int, 4> limits_{kLogLimitDefault, kLogLimitDefault, kLogLimitDefault, kLogLimitDefault};
    std::array<std::size_t, 4> written_{};
    std::vector<LogEntry> entries_;
    std::size_t suppressed_ = 0;
    bool created_ = false;
};

// ---- the eight messages ------------------------------------------------------------------------
// Each one says what the user has to know: the node, the offending value and the consequence.
void isisnl_no_net_configured(Logger& log, std::string_view node);
void isisnl_invalid_net(Logger& log, std::string_view node, std::string_view net);
void isisnl_too_many_nets(Logger& log, std::string_view node, std::size_t num, std::size_t max);
void isisnl_nets_with_different_system_id(Logger& log, std::string_view node, std::string_view net1,
                                          std::string_view net2, std::size_t id_str_len);
void isisnl_misconfigured_interface(Logger& log, std::string_view node, std::string_view iface, Level circuit_type,
                                    Level system_type);
void isisnl_missing_interface_attr_row(Logger& log, std::string_view node, std::string_view iface);
void isisnl_intf_metric_too_large(Logger& log, std::string_view node, std::string_view iface, Level level,
                                  std::uint64_t configured, std::uint32_t max);
void isisnl_discard_packet(Logger& log, std::string_view node, const PduHeader& header, std::string_view reason);
void isisnl_node_failed_at_start(Logger& log, std::string_view node);

}  // namespace netlab::isis
