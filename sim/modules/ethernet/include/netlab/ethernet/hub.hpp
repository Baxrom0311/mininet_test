#pragma once
// `ethernet_hub_v2`: the repeater hub. It arbitrates deference and collisions for every attached
// MAC (writing their shared cells and sending them remote interrupts after the link delay) and
// repeats every good frame to the other ports. See sim/docs/spec-ethernet-arp.md section 6.
#include <cstdint>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/shared.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"

namespace netlab::ethernet {

using process::Binder;
using process::FsmDef;
using process::ObjId;
using process::Process;
using process::Stathandle;

class EthernetHub final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    enum class ClientType : std::uint8_t { Station, Bridge };
    struct Client {
        ObjId rx = process::kInvalidObjId;   // our receiver on this port
        ObjId tx = process::kInvalidObjId;   // our transmitter on this port
        ObjId mac = process::kInvalidObjId;  // the client's MAC module
        ObjId node = process::kInvalidObjId;
        int out_stream = -1;
        int stat_index = -1;
        SimTime link_delay{};
        std::int64_t address = kUninitAddr;
        ClientType type = ClientType::Station;
        MacSvars* svars = nullptr;
    };

    std::size_t client_count() const { return clients_.size(); }
    const std::vector<Client>& clients() const { return clients_; }
    int busy_receivers() const { return num_rx_busy_; }
    double bit_rate() const { return bit_rate_; }

private:
    void init_enter();
    void init_exit();
    void init2_enter();
    void init2_exit();
    void wait_exit();
    void dfr_on_enter();
    void pk_send_enter();
    void collsn_enter();
    void dfr_off_enter();
    void hold_exit();
    void destroy_enter();

    bool c_rx_busy_high() const;
    bool c_rx_busy_low() const;
    bool c_frm_arrvl() const;
    bool c_rx_busy_low_more() const;
    bool c_rx_busy_low_last() const;
    bool c_self() const;

    void log(std::string line) const;

    EthShared* shared_ = nullptr;
    ObjId self_ = process::kInvalidObjId;
    ObjId node_ = process::kInvalidObjId;
    std::vector<Client> clients_;
    double bit_rate_ = 0;
    SimTime ifs_{};
    SimTime slot_time_{};
    int num_rx_busy_ = 0;
    int stat_index1_ = -1, stat_index2_ = -1;
    SimTime time_busy_start_{};
    bool optimization_ = false;
    BurstStatus burst_ = BurstStatus::Off;
    bool init_entered_ = false, init2_entered_ = false;

    Stathandle rcv_bitsec_, rcv_pksec_, fwd_bitsec_, fwd_pksec_, util_, coll_;
};

}  // namespace netlab::ethernet
