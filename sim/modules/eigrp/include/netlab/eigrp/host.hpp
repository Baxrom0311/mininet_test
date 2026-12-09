#pragma once
// What the EIGRP engine needs from the node it runs in (sim/docs/spec-eigrp.md sections 17-20),
// and nothing more: the FIB, message transmission, timers, statistics, logs and traces. The
// process models implement it on the `op_*` KP layer and `ip::RouteApi`; the tests implement a
// recording version, which is what makes DUAL testable without a network.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/eigrp/constants.hpp"
#include "netlab/eigrp/message.hpp"
#include "netlab/eigrp/tables.hpp"

namespace netlab::eigrp {

// ---- statistic names (spec 17) ---------------------------------------------------------------
namespace stat_name {
inline constexpr std::string_view sent_bits = "EIGRP.Traffic Sent (bits/sec)";
inline constexpr std::string_view sent_pkts = "EIGRP.Traffic Sent (packets/sec)";
inline constexpr std::string_view rcvd_bits = "EIGRP.Traffic Received (bits/sec)";
inline constexpr std::string_view rcvd_pkts = "EIGRP.Traffic Received (packets/sec)";
inline constexpr std::string_view as_sent_bits = "EIGRP AS.Traffic Sent (bits/sec)";
inline constexpr std::string_view as_sent_pkts = "EIGRP AS.Traffic Sent (packets/sec)";
inline constexpr std::string_view as_rcvd_bits = "EIGRP AS.Traffic Received (bits/sec)";
inline constexpr std::string_view as_rcvd_pkts = "EIGRP AS.Traffic Received (packets/sec)";
inline constexpr std::string_view as_table_size = "EIGRP AS.Routing Table Size";
inline constexpr std::string_view router_conv_duration = "EIGRP.Router Convergence Duration";
inline constexpr std::string_view router_conv_activity = "EIGRP.Router Convergence Activity";
inline constexpr std::string_view network_conv_duration = "EIGRP.Network Convergence Duration";
inline constexpr std::string_view network_conv_activity = "EIGRP.Network Convergence Activity";
}  // namespace stat_name

// The per-AS statistics the child writes, in registration order (spec 17.2).
enum class AsStat : std::uint8_t { SentBits, SentPkts, RcvdBits, RcvdPkts, TableSize };
std::string_view to_string(AsStat s);
// The renamed display form: "<bare name> [AS <id>]" (spec 17.2).
std::string as_stat_display_name(AsStat s, std::int32_t as_id);

// ---- log kinds (spec 18.2) -------------------------------------------------------------------
enum class LogKind : std::uint8_t {
    SimEff,                    // results: EIGRP will be silent after the stop time (once)
    StopTimeChange,            // attribute settings: the stop time was raised
    IpConfErr,                 // neighbour modules: more than one IP process in this node
    IntfTableAttr,             // attribute settings: no interface row, defaults used
    NoConfForAs,               // attribute settings: no sub-row for this AS
    HelloGreaterThanHold,      // attribute settings: hello >= hold
    InvalidPassiveInterface,   // attribute settings: unknown interface name
    NegStartTime,              // attribute settings: start time <= 0, replaced by 5 s
    PktFromUnsuppAs,           // attribute settings: a packet for an AS this node does not run
    AsIntfMismatch,            // its own log: a packet on an interface not in this AS's table
    MsgFromUnknownNeighbour,   // results: an Update/Query/Reply from a node with no adjacency (once)
    RouteImportLineError,      // routing table: a malformed imported line
    RouteImportDiffNetwork,    // routing table: the imported table is another network's
    InternalError,             // a model invariant broke; ends the simulation
    Error,                     // a model error
};
std::string_view to_string(LogKind k);
// Which log handle a kind is written through (spec 18.1).
enum class LogHandleKind : std::uint8_t { AttrSetting, Conf, Results, RouteImport, Own, None };
LogHandleKind handle_of(LogKind k);
// The two writers the reference guards with a static flag, so they appear at most once per
// simulation (spec 18.2).
bool once_per_simulation(LogKind k);

// One FIB operation. The engine decides everything; the host performs it.
enum class FibOp : std::uint8_t { Add, DeleteNextHop, RouteDelete, Update };
struct FibRequest {
    FibOp op = FibOp::Add;
    Ipv4Prefix prefix{};
    Ipv4Address next_hop{};
    std::int32_t out_iface = -1;
    double metric = 0;
    bool external = false;       // chooses the external protocol id and administrative distance
    std::uint32_t admin = kDefaultAdminInternal;
    bool null0 = false;          // a summary's discard route (spec 11.5)
};

class AsHost {
public:
    virtual ~AsHost() = default;

    virtual SimTime now() const = 0;
    // A uniform draw in [0, limit) from this process's own stream (spec 20.7).
    virtual double uniform(double limit) = 0;

    // ---- the forwarding table ----------------------------------------------------------------
    virtual void fib(const FibRequest& r) = 0;
    // The interface a next hop is reachable through, or -1; this is the `port_info` the
    // reference reads uninitialised on three paths (19.6).
    virtual std::int32_t port_of(Ipv4Address next_hop) const = 0;

    // ---- messages ----------------------------------------------------------------------------
    virtual void send(const OutMessage& m) = 0;

    // ---- timers ------------------------------------------------------------------------------
    virtual Timer schedule(SimTime at, int code) = 0;
    virtual void cancel(const Timer& t) = 0;
    virtual bool pending(const Timer& t) const = 0;

    // ---- statistics, logs, traces ------------------------------------------------------------
    virtual void stat(AsStat s, double v) = 0;
    virtual bool stat_collected(AsStat s) const = 0;
    virtual void log(LogKind k, std::string text) = 0;
    virtual void convergence_event() = 0;
    virtual bool trace_active(std::string_view label) const = 0;
    virtual void trace(std::string_view label, std::string text) = 0;
    // `op_sim_end` after an internal error (spec 18.2).
    virtual void internal_error(std::string text) = 0;
};

}  // namespace netlab::eigrp
