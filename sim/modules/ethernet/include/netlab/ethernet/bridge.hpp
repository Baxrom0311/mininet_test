#pragma once
// The bridge/switch: `bridge_dispatch_v2` (root process: configuration, port map, dispatching),
// `bridge_mac_relay_entity_v2` (relay: service time, filtering database, forwarding, VLAN) and
// the state they share with the spanning-tree entity.
// See sim/docs/spec-ethernet-arp.md sections 10-11.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

using process::Binder;
using process::Evhandle;
using process::FsmDef;
using process::ObjId;
using process::Process;
using process::ProHandle;
using process::Stathandle;

// ---- configuration ----------------------------------------------------------------------------

struct VlanMember {
    int vid = 1;
    bool send_tagged = false;
    int priority = 0;
    int cost = kCostLinkSpeedBased;
};

struct BridgeConfig {
    int priority = 32768;
    StpVersion stp = StpVersion::Rstp;
    double bpdu_service_rate = 100000;
    double packet_service_rate = 500000;
    double max_age = 20.0;
    double forward_delay = 15.0;
    double hello_time = 2.0;
    double aging_time = 300.0;
    bool qos = false;
    VlanScheme vlan = VlanScheme::None;
    TreeMode tree_mode = TreeMode::Shared;
    bool sim_efficiency = true;  // simulation attribute `Switch Sim Efficiency`
};

struct PortInfo {
    int port_no = 0;        // mapped port number, 1..N
    int stream = -1;        // stream index on the dispatch
    ObjId mac = process::kInvalidObjId;
    ObjId peer_node = process::kInvalidObjId;  // node at the far end of the port's link
    bool used = false;
    bool enabled = true;    // administrative status (`Status`)
    // Configured activity: `Status` enabled and `Operational Status` not Down. An inactive port
    // takes no part in the spanning tree, drops what arrives on it and is not re-activated by a
    // link failure/recovery of its node.
    bool active = true;
    bool oper_up = true;    // operational status: configured, then the live link state
    double link_speed = 0;
    int priority = 128;
    int cost = kCostLinkSpeedBased;
    std::int64_t mac_address = kUninitAddr;
    bool mac_address_configured = false;
    PortState state = PortState::Blocking;
    FastStart fast_start = FastStart::Default;
    LinkType link_type = LinkType::AutoDetect;
    bool full_duplex = true;
    // VLAN
    PortType type = PortType::NotConfigured;
    int pvid = 1;
    std::vector<VlanMember> vlans;

    bool member_of(int vid) const;
    const VlanMember* vlan(int vid) const;
};

// Filtering database: 109 hash buckets, newest entry at the head of its bucket, lazy aging.
class FilteringDatabase {
public:
    struct Entry {
        std::int64_t address = 0;
        int vid = 0;
        int port = 0;
        bool early_aging = false;
        SimTime stamp{};
    };

    // `shared_vlan` = SVL mode: an entry matches any VLAN.
    const Entry* search(std::int64_t address, int vid, bool remove_if_aged, SimTime now, double aging,
                        double forward_delay, bool shared_vlan);
    void learn(std::int64_t address, int vid, int port, SimTime now, bool early_aging, bool shared_vlan);
    void flush_aged(SimTime now, double aging, double forward_delay);
    void flush_port(int port);
    void swap_port(int from, int to);
    std::size_t size() const;
    std::vector<Entry> entries() const;  // bucket order, for tests

private:
    static std::size_t bucket_of(std::int64_t address);
    bool aged(const Entry& e, SimTime now, double aging, double forward_delay) const;

    std::array<std::vector<Entry>, kFdbBuckets> buckets_{};
};

class BridgeProtocolEntity;

// State shared by the dispatch, the relay and the spanning-tree entity (the studied model keeps
// it in module-wide shared memory).
struct BridgeShared {
    BridgeConfig cfg;
    std::vector<PortInfo> ports;  // index = stream index
    std::vector<int> used_ports;  // stream indices of the used ports, in port-number order
    int num_ports = 0;
    std::int64_t bridge_address = kUninitAddr;
    BridgeId bridge_id = 0;
    FilteringDatabase fdb;
    double current_aging = 300.0;
    bool relay_busy = false;
    bool bpe_busy = false;
    ObjId dispatch = process::kInvalidObjId;
    EthShared* eth = nullptr;

    PortInfo* port_by_number(int port_no);
    const PortInfo* port_by_number(int port_no) const;
    PortInfo* port_by_stream(int stream);
    bool shared_vlan() const { return cfg.vlan == VlanScheme::None || cfg.tree_mode == TreeMode::Shared; }
};

// ---- bridge_dispatch_v2 -----------------------------------------------------------------------

class BridgeDispatch final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    BridgeShared& shared() { return *shared_; }
    const BridgeShared& shared() const { return *shared_; }
    ProHandle relay() const { return relay_; }
    ProHandle bpe() const { return bpe_; }

private:
    void register_enter();
    void wait_enter();
    void init_enter();
    void init_exit();
    void spawn_enter();
    void spawn_exit();
    void idle_exit();
    bool c_self() const;

    void parse_configuration();
    void build_port_map();
    void choose_bridge_address();
    void handle_failrec(bool recover, ObjId source_node);
    void log(std::string line) const;

    std::shared_ptr<BridgeShared> shared_;
    ObjId self_ = process::kInvalidObjId;
    ObjId node_ = process::kInvalidObjId;
    ProHandle relay_{}, bpe_{};
    Stathandle dropped_, gdropped_, rcv_bitsec_, rcv_pksec_;
    bool entered_[4] = {false, false, false, false};  // register, wait, init, spawn
};

// ---- bridge_mac_relay_entity_v2 ---------------------------------------------------------------

class BridgeRelay final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void idle_exit();
    void busy_enter();
    void busy_exit();
    bool c_service_start() const;
    bool c_service_complete() const;
    bool c_queue_empty() const;

    void process_pkt(packet::Packet pk);
    void forward(packet::Packet pk, const PortInfo& in_port, int vid, int user_priority);
    void send_to_port(packet::Packet pk, PortInfo& out, int vid, int user_priority);
    void flood(packet::Packet pk, const PortInfo& in_port, int vid, int user_priority);
    void log(std::string line) const;
    Stathandle& vlan_stat(int vid, int which);

    BridgeShared* shared_ = nullptr;
    ObjId self_ = process::kInvalidObjId;
    SimTime service_time_{};
    std::optional<packet::Ici> req_;
    Stathandle filtered_, fwd_pk_, fwd_bits_, fwd_pksec_, fwd_bitsec_;
    struct VlanStats {
        int vid = 0;
        std::array<Stathandle, 6> h{};
    };
    std::vector<VlanStats> vlan_stats_;
    std::vector<PortInfo*> targets_;  // reused by flood(), never outlives one frame
};

}  // namespace netlab::ethernet
