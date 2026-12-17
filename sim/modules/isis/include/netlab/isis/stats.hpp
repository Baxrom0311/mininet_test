#pragma once
// IS-IS statistics (spec-isis.md section 18).
//
// The `isis` process model declares none of its own: the four traffic statistics come from the
// node model's promotion and are never written by OPNET, and the four convergence statistics
// belong to the `oms_routing_convergence` package, which IS-IS only registers with and triggers.
//
// So this header has two parts:
//
//  * the four traffic statistics under the promoted names, written only when the module
//    attribute `write isis traffic stats` is on (default off), so that a default run matches a
//    reference capture sample for sample -- zero samples;
//  * a routing-convergence package equivalent. Spec 21.7 item 2 says it belongs in `results`,
//    shared by OSPF, RIP, BGP, EIGRP and IS-IS; until one of those modules lands it lives here,
//    and `sim/docs/isis.md` records the move. The package's internal timing rule is one of the
//    things the spec could not verify (spec 23.5), so the quiet period after which a
//    convergence cycle is declared closed is an explicit simulation attribute.
#include <cstdint>
#include <optional>
#include <string_view>

#include "netlab/core/time.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::isis {

namespace stat_name {
// The node model's promotion (spec 18.1): the same two statistics in the `ISIS` and the
// `ISIS Process` group.
inline constexpr std::string_view traffic_sent = "ISIS.Traffic Sent (bits/sec)";
inline constexpr std::string_view traffic_received = "ISIS.Traffic Received (bits/sec)";
inline constexpr std::string_view proc_traffic_sent = "ISIS Process.Traffic Sent (bits/sec)";
inline constexpr std::string_view proc_traffic_received = "ISIS Process.Traffic Received (bits/sec)";
// The names IS-IS hands to the convergence package (spec 18.2).
inline constexpr std::string_view router_convergence_duration = "ISIS.Router Convergence Duration";
inline constexpr std::string_view router_convergence_activity = "ISIS.Router Convergence Activity";
inline constexpr std::string_view network_convergence_duration = "ISIS.Network Convergence Duration (sec)";
inline constexpr std::string_view network_convergence_activity = "ISIS.Network Convergence Activity";
}  // namespace stat_name

// The simulation attribute that sets the quiet period, in seconds, after which a convergence
// cycle is closed. Our own, because the package's rule is unverified (spec 23.5).
inline constexpr std::string_view kConvergenceQuietAttr = "Isis_Convergence_Quiet_Period";
inline constexpr double kConvergenceQuietDefault = 1.0;

// `OmsC_Convergence_Undef_Time`: the LSP-install trigger carries no time of its own.
struct Stats {
    // Registered once, so that a statistic with no sample still appears in the results.
    process::Stathandle traffic_sent{};
    // The process model declares `ISIS.Traffic Sent (bits/sec)` twice: once per router and once
    // network-wide (sim/docs/spec-isis.md 18.1). Two scopes of one name are two handles, as in
    // `eigrp`, which declares `EIGRP.Traffic Sent (bits/sec)` the same way.
    process::Stathandle global_traffic_sent{};
    process::Stathandle traffic_received{};
    process::Stathandle proc_traffic_sent{};
    process::Stathandle proc_traffic_received{};
    process::Stathandle router_convergence_duration{};
    process::Stathandle router_convergence_activity{};
    process::Stathandle network_convergence_duration{};
    process::Stathandle network_convergence_activity{};

    bool write_traffic = false;  // the module attribute of spec 18.3
    std::uint64_t bits_sent = 0;
    std::uint64_t bits_received = 0;

    // Convergence state.
    double quiet_period = kConvergenceQuietDefault;
    bool cycle_open = false;
    SimTime cycle_start{};
    SimTime last_activity{};
    process::Evhandle close_check{};
    std::uint64_t cycles_closed = 0;

    void register_all(bool write_traffic_stats);
    // Spec 18.3: a rate statistic is written as the sample followed by a zero at the same time.
    void count_sent(std::uint64_t bits);
    void count_received(std::uint64_t bits);
    // The two trigger sites of spec 18.2. `at` is nullopt for the LSP-install trigger, which
    // carries `OmsC_Convergence_Undef_Time`.
    void convergence_trigger(std::optional<SimTime> at);
    // The scheduled close check; `arg` is the Stats.
    static void close_cycle(void* arg);
};

}  // namespace netlab::isis
