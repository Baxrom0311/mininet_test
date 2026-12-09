#pragma once
// `ethernet_mac_interface` (the generic LLC between a traffic source/sink and the MAC) and
// `eth_sink_v2` (discards everything). See sim/docs/spec-ethernet-arp.md section 7.
#include <cstdint>
#include <optional>
#include <vector>

#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

using process::Binder;
using process::FsmDef;
using process::ObjId;
using process::Process;

class MacInterface final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t sent() const { return sent_; }
    std::uint64_t received() const { return received_; }

private:
    void init_enter();
    void init_exit();
    void wait_enter();
    void wait_exit();
    void idle_exit();
    bool c_self() const;

    std::int64_t pick_destination();

    EthShared* shared_ = nullptr;
    ObjId self_ = process::kInvalidObjId;
    ObjId node_ = process::kInvalidObjId;
    ObjId mac_ = process::kInvalidObjId;
    int strm_to_mac_ = -1, strm_from_mac_ = -1;
    std::int64_t my_address_ = kUninitAddr;
    std::int64_t low_ = -2, high_ = -2;  // -2 = symbolic minimum/maximum destination
    std::optional<packet::Ici> req_;
    std::vector<std::int64_t> destinations_;
    bool destinations_loaded_ = false;
    std::uint64_t sent_ = 0, received_ = 0;
    bool init_entered_ = false, wait_entered_ = false;
};

class EthSink final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t received() const { return received_; }
    std::uint64_t bits() const { return bits_; }

private:
    void discard_exit();
    std::uint64_t received_ = 0, bits_ = 0;
};

}  // namespace netlab::ethernet
