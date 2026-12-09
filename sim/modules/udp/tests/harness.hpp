#pragma once
// Test scaffolding: a scripted application process, a minimal stand-in for the ip_encap module
// (the ip module is built separately, so these tests supply only what UDP needs of it) and a
// builder for small end-node networks.
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"
#include "netlab/udp/tpal.hpp"
#include "netlab/udp/udp.hpp"

namespace netlab::udp::testing {

using process::Network;
using process::ObjId;
using process::Process;

// ---- application stub ---------------------------------------------------------------------------

// What the application saw. Collected under one lock, since partitions run on several threads.
struct AppEvent {
    std::string module;
    process::IntrptType type = process::IntrptType::Invalid;
    int code = 0;
    int strm = -1;
    SimTime time{};
    std::optional<Indication> ind;
    packet::PacketId pk = 0;
    std::uint64_t pk_bits = 0;
};

struct AppHooks {
    // Runs in the `init` state's enter executive, at t = 0 (a begsim interrupt).
    std::function<void(Process&)> on_init;
    // Runs on a self interrupt whose code is `wake_code`, scheduled by `wake_at` if set.
    std::function<void(Process&)> on_wake;
    std::optional<SimTime> wake_at;
    int wake_code = 77;
    // Runs for every other interrupt, after the event has been recorded.
    std::function<void(Process&, const process::Interrupt&)> on_intrpt;
    std::vector<AppEvent>* log = nullptr;
    bool take_packets = true;
};

std::mutex& log_mutex();

class AppStub final : public Process {
public:
    explicit AppStub(std::shared_ptr<AppHooks> h) : hooks_(std::move(h)) {}
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    ObjId tpal() const { return tpal_; }

private:
    void init_enter();
    void wait_exit();

    std::shared_ptr<AppHooks> hooks_;
    ObjId tpal_ = process::kInvalidObjId;
};

// ---- ip_encap stub -----------------------------------------------------------------------------

// Registers itself as `protocol = "ip_encap"` with a `primary address`, carries one datagram
// from the udp module of its node to the ip_encap stub of the peer node over a packet stream
// and hands it up again. Attributes: "Primary IP Address" (on the node), "data rate" (bits/s,
// 0 = no transmission delay) and "peer" (the objid of the peer stub, set by the builder).
class IpEncapStub final : public Process {
public:
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    static constexpr int kStrmUp = 0;        // towards udp
    static constexpr int kFirstNetStrm = 1;  // towards the first peer node

    std::uint64_t forwarded() const { return forwarded_; }
    std::uint64_t unroutable() const { return unroutable_; }

private:
    void init_enter();
    void init_exit();
    void wait_exit();

    // One peer reachable over an output stream, and the address that selects it.
    struct Route {
        InetAddress addr;
        int out_strm = -1;
    };
    int route_to(const InetAddress& dest) const;

    ObjId own_mod_ = process::kInvalidObjId;
    ObjId own_node_ = process::kInvalidObjId;
    std::vector<Route> routes_;  // ordered by stream index: deterministic
    InetAddress own_addr_;
    double data_rate_ = 0;
    std::uint64_t forwarded_ = 0;
    std::uint64_t unroutable_ = 0;
};

// ---- network builder ---------------------------------------------------------------------------

// One end node: app -> tpal -> udp -> ip_encap, each pair joined by two streams.
struct NodeModules {
    ObjId node = process::kInvalidObjId;
    ObjId app = process::kInvalidObjId;
    ObjId tpal = process::kInvalidObjId;
    ObjId udp = process::kInvalidObjId;
    ObjId ip = process::kInvalidObjId;
};

// Registers AppStub (under `app_model`) and IpEncapStub on `net` once.
void register_test_models(Network& net, const std::string& app_model, std::shared_ptr<AppHooks> hooks);

// Builds one node. `address` becomes the node's "Primary IP Address"; the TPAL address is the
// node's name. `with_ip` adds the ip_encap stub (a UDP-only node leaves it out).
NodeModules add_node(Network& net, const std::string& name, const std::string& address,
                     const std::string& app_model, kernel::PartitionId part = 0, bool with_ip = true);

// Builds a node without TPAL: the application talks to the udp module directly, the way a
// routing protocol does. `app` is joined to `udp` on index 0, `ip_encap` on index 1.
NodeModules add_udp_node(Network& net, const std::string& name, const std::string& address,
                         const std::string& app_model, kernel::PartitionId part = 0, bool with_ip = true);

// Joins two nodes' ip_encap stubs with a pair of streams of `delay` and sets the stubs' rate.
void link(Network& net, const NodeModules& a, const NodeModules& b, SimTime delay, double data_rate);

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

// The samples of one local statistic of a module, or an empty vector.
std::vector<process::Sample> stat(const Network& net, ObjId module, std::string_view name);

}  // namespace netlab::udp::testing
