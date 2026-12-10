#pragma once
// Constants, enumerations and names of the RIP model (`rip_v3`), as sim/docs/spec-rip.md
// sections 2, 9, 15 and 16 record them. The identifier names are the reference model's, because
// our implementation has to expose the same names; nothing here is copied from its sources.
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"

namespace netlab::rip {

// ---- spec 2.1: constants ----------------------------------------------------------------------
inline constexpr int RIPC_COMMAND_REQUEST = 1;
inline constexpr int RIPC_COMMAND_RESPONSE = 2;
inline constexpr int RIPC_METRIC_INFINITY = 16;
inline constexpr int RIPC_MAX_METRIC = 16;
inline constexpr int RIPC_PORT_NUMBER = 520;
inline constexpr int RIPNGC_PORT_NUMBER = 521;
// Self-interrupt codes. The two route timers share 10002 and are told apart by the event state
// and the entry's `garbage_collection_started` flag (spec 9).
inline constexpr int RIPC_REGULAR_ROUTE_UPDATE = 10000;
inline constexpr int RIPC_TRIGGERED_UPDATE = 10001;
inline constexpr int RIPC_RTE_TIMEOUT = 10002;
// Bits charged per route entry (20 bytes) and entries per message.
inline constexpr std::uint64_t RIPC_RTE_UPDATE_SIZE = 160;
inline constexpr std::size_t RIPC_MAX_NUM_UPDATES = 25;
inline constexpr int RIPC_INVAL_TAG = 0;  // route_tag written for a RIPv1-sourced entry
inline constexpr int RIPC_VAL_TAG = 1;    // route_tag written for a RIPv2-sourced entry
inline constexpr double RIPC_TIMER_INFINITY = 1e100;
inline constexpr int CONNECTION_CLASS_1 = 1;  // the connection class RIP asks UDP for
inline constexpr int RIPC_REDIST_METRIC_NOT_CONFIGURED = -1;
// The timer kinds a Timeouts log entry names (spec 16.2).
inline constexpr int RIPC_TIMEOUT_TIMER = 0;
inline constexpr int RIPC_GARBAGE_COLL_TIMER = 1;

inline constexpr netaddr::Ipv4Address ripc_mcast_address() { return netaddr::Ipv4Address{224, 0, 0, 9}; }
// 254.254.254.254: the model's IPC_ADDR_INVALID. A route whose next hop is this address and
// whose metric is below infinity is a redistributed route (spec 8.5).
inline constexpr netaddr::Ipv4Address ipc_addr_invalid() { return netaddr::Ipv4Address{254, 254, 254, 254}; }

// ---- spec 2.2: enumerations (the numbers are the attribute symbol values) ----------------------
enum class Compat : int { Bcast = 1, Both = 2 };
enum class VersionMode : int { None = 0, RIPv1 = 1, RIPv2 = 2, RIPv1_2 = 3, Default = 4 };
enum class SimEffMode : int { Disabled = 0, Enabled = 1 };
enum class AdvertiseMode : int { Actual = 0, SplitHorizon = 1, SplitHorizonWithPoisonReverse = 2 };
enum class OperationalMode : int { ListenOnly = 0, Active = 1, Disabled = 2 };
enum class RipType : int { Rip = 0, Ripng = 1 };

// ---- spec 3 / 19.1: model and registry names ---------------------------------------------------
inline constexpr std::string_view kModelRipV3 = "rip_v3";
inline constexpr std::string_view kModelRipNg = "rip_ng";
inline constexpr std::string_view kProtocolRip = "rip";
inline constexpr std::string_view kProtocolIp = "ip";
inline constexpr std::string_view kProtocolUdp = "udp";

// ---- spec 15: statistic names ------------------------------------------------------------------
inline constexpr std::string_view kStatSentBits = "RIP.Traffic Sent (bits/sec)";
inline constexpr std::string_view kStatSentPkts = "RIP.Traffic Sent (packets/sec)";
inline constexpr std::string_view kStatRcvdBits = "RIP.Traffic Received (bits/sec)";
inline constexpr std::string_view kStatRcvdPkts = "RIP.Traffic Received (packets/sec)";
// Convergence (spec 15.3). The local pair is per node, the global pair per network.
inline constexpr std::string_view kStatConvDuration = "RIP.Router Convergence Duration";
inline constexpr std::string_view kStatConvActivity = "RIP.Router Convergence Activity";
inline constexpr std::string_view kStatNetConvDuration = "RIP.Network Convergence Duration (sec)";
inline constexpr std::string_view kStatNetConvActivity = "RIP.Network Convergence Activity";

// ---- spec 16.1: log handles --------------------------------------------------------------------
// Category / subcategory pairs, in the order `rip_notification_log_init` creates them. The four
// UDP handles belong to the udp module and are not created here.
enum class LogSite : std::uint8_t {
    AttributeSettings = 0,      // Configuration / RIP / Attribute Settings
    NeighborModules,            // Configuration / RIP / Neighbor Modules
    RoutingTableConfiguration,  // Configuration / RIP / Routing Table Configuration (never written)
    Timeouts,                   // Protocol / RIP / Timeouts
    Performance,                // Results / RIP / Performance
    CreateUdpRcvPort,           // Low-level / RIP / Create UDP Receive Port
    Count
};
inline constexpr std::size_t kLogSiteCount = static_cast<std::size_t>(LogSite::Count);
std::string_view log_category(LogSite s);
std::string_view log_subcategory(LogSite s);
// The message-limit kind each handle belongs to (spec 14.4).
enum class LogLimitKind : std::uint8_t { Configuration = 0, Protocol, Results, LowLevel };
LogLimitKind log_limit_kind(LogSite s);

// ---- spec 14.4: simulation attributes ----------------------------------------------------------
inline constexpr std::string_view kSimAttrSimEfficiency = "RIP Sim Efficiency";
inline constexpr std::string_view kSimAttrStopTime = "RIP Stop Time";
inline constexpr std::string_view kSimAttrConfigLogLimit = "RIP Configuration Log Message Limit";
inline constexpr std::string_view kSimAttrProtocolLogLimit = "RIP Protocol Log Message Limit";
inline constexpr std::string_view kSimAttrResultsLogLimit = "RIP Results Log Message Limit";
inline constexpr std::string_view kSimAttrLowLevelLogLimit = "RIP Low-Level Log Message Limit";
inline constexpr std::string_view kSimAttrExportImport = "IP Routing Table Export/Import";

// The shipped defaults of the two attributes `rip_v3` declares, and the code defaults of the
// four log limits (spec 14.4: none of the four is declared by the process model, so the code
// default is the only value a scenario that does not define them ever sees).
inline constexpr SimEffMode kSimEffDefault = SimEffMode::Enabled;
inline constexpr double kStopTimeDefault = 65.0;
inline constexpr int kConfigLogLimitDefault = 64;
inline constexpr int kProtocolLogLimitDefault = 128;
inline constexpr int kResultsLogLimitDefault = 128;
inline constexpr int kLowLevelLogLimitDefault = 32;

// `IP Routing Table Export/Import` values (spec 2.1).
inline constexpr int kExportImportNotUsed = 0;
inline constexpr int kExportImportExport = 1;
inline constexpr int kExportImportImport = 2;
inline constexpr int kExportImportNonDet = -1;

// ---- spec 16.3: the ODB trace tags -------------------------------------------------------------
// The ten tag strings the reference tests, in the order section 16.3 lists them. Our engine's
// `op_prg_odb_ltrace_active` is always false (sim/docs/process-kp-coverage.md), so every trace
// block is dead by construction; the tags are kept so that a future debugger can switch them on
// under the same names.
namespace odb {
inline constexpr std::string_view rip = "rip";                      // the umbrella tag
inline constexpr std::string_view route_table = "rip_route_table";  // the whole route table
inline constexpr std::string_view rte_table = "rip_rte_table";      // the dump's second alias
inline constexpr std::string_view send = "rip_send";
inline constexpr std::string_view receive = "rip_receive";
inline constexpr std::string_view failure_recovery = "rip_failure_recovery";
inline constexpr std::string_view ot = "rip_ot";
inline constexpr std::string_view ip_redist = "ip_redist";          // IP's tag, used by RIP
inline constexpr std::string_view udp = "udp";                      // tested in both modules
inline constexpr std::string_view per_prefix_distance = "per_prefix_distance";
}  // namespace odb
// Every tag above, for a debugger's tag list and for the test that keeps it in step with 16.3.
const std::vector<std::string_view>& odb_tags();
// True when `tag` or the umbrella tag `rip` is active. Always false in our engine.
bool odb_trace_active(std::string_view tag);

// ---- spec 18.12: the fidelity switches -------------------------------------------------------
// Each flag restores the reference model's behaviour where this implementation fixes a defect of
// it. They are off by default, i.e. the fixed behaviour is what a run gets, and a test asserts
// both sides.
struct Deviations {
    // 18.12a: hand IP the classful default mask of the destination instead of the route's own
    // mask when the FIB asks RIP to re-install a route.
    bool opnet_rip_install_mask = false;
    // 18.12c: a redistribution withdrawal sets `garbage_collection_started` but schedules no
    // flush timer and leaves IP's entry alone, so the poisoned route is advertised for ever.
    bool opnet_rip_redist_withdraw = false;
};

}  // namespace netlab::rip
