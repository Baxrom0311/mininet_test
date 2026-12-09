#pragma once
// Test scaffolding: a scenario holding the network, the shared Ethernet state and the builder,
// plus `eth_test_llc`, a higher layer that injects frames on demand and records what it receives.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/ethernet/builder.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/formats.hpp"
#include "netlab/ethernet/mac.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet::testing {

using process::Binder;
using process::FsmDef;
using process::ObjId;
using process::Process;

// Higher layer for tests: a remote interrupt with code N hands N packets to the MAC; every
// packet coming up from the MAC is recorded.
class TestLlc final : public Process {
public:
    struct Rx {
        SimTime time;
        std::uint64_t bits = 0;
        std::int64_t src = 0, dst = 0;
        int type = 0;
        int vlan = 0;
    };

    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    const std::vector<Rx>& received() const { return rx_; }
    std::uint64_t sent() const { return sent_; }

private:
    void init_enter();
    void idle_exit();

    std::vector<Rx> rx_;
    std::uint64_t sent_ = 0;
    ObjId self_ = process::kInvalidObjId;
    int strm_to_mac_ = 0;
    std::uint64_t size_bits_ = 1024;
    std::int64_t dest_ = kBroadcastAddr;
    std::int64_t proto_ = kProtoIp;
    std::int64_t vlan_ = 0;
    std::optional<packet::Ici> req_;
};

void register_test_models(process::Network& net);

// A whole scenario: the network, the shared state and the builder.
struct Scenario {
    explicit Scenario(std::uint64_t seed = 1, std::uint32_t partitions = 1, std::uint32_t threads = 1);

    process::NetworkConfig cfg;
    std::unique_ptr<process::Network> net;
    std::unique_ptr<EthShared> shared;
    std::unique_ptr<EthBuilder> build;

    process::Network& n() { return *net; }
};

// A station whose higher layer is `eth_test_llc`.
StationNode add_test_station(Scenario& s, const std::string& name, bool full_duplex = true,
                             std::int64_t address = kAutoAssignAddr, kernel::PartitionId partition = 0,
                             bool promiscuous = false);
CoaxStation add_test_coax_station(Scenario& s, const std::string& name, const BusNode& bus, int tap,
                                  std::int64_t address = kAutoAssignAddr);

// Configure an injector.
void set_injector(process::Network& net, ObjId llc, std::uint64_t size_bits, std::int64_t dest,
                  std::int64_t proto = kProtoIp, std::int64_t vlan = 0);
// Ask the injector of `llc` to hand `count` packets to the MAC at `at`.
void inject(process::Network& net, ObjId llc, SimTime at, int count = 1);

TestLlc* llc_of(process::Network& net, ObjId module);
EthernetMac* mac_of(process::Network& net, ObjId module);
template <class T>
T* proc_of(process::Network& net, ObjId module) {
    auto* m = net.module(module);
    if (m == nullptr) return nullptr;
    return dynamic_cast<T*>(m->process(m->root()));
}

// Samples of a local statistic (empty when it does not exist).
std::vector<process::Sample> stat(process::Network& net, ObjId module, std::string_view name);
// Dimensioned statistic (the VLAN group is indexed by VLAN id).
std::vector<process::Sample> stat_at(process::Network& net, ObjId module, std::string_view name, int index);
double stat_sum(process::Network& net, ObjId module, std::string_view name);
std::size_t stat_count(process::Network& net, ObjId module, std::string_view name, double value);

inline SimTime us(double v) { return SimTime::from_seconds(v * 1e-6); }

}  // namespace netlab::ethernet::testing
