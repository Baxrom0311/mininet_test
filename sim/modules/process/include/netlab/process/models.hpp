#pragma once
// Textbook process models rebuilt in C++ on the KP layer: an ideal packet source, the
// autonomous FIFO queue (one server, service time = size / service_rate) and the traffic sink.
// Their FSM tables follow the standard-library models studied in sim/docs/process.md section 10.
#include <cstdint>
#include <optional>
#include <string>

#include "netlab/process/kp.hpp"
#include "netlab/process/process.hpp"
#include "netlab/rng/pdf_spec.hpp"

namespace netlab::process::models {

// Attributes, defaults and units as in the studied model: "Packet Interarrival Time"
// ("constant (1.0)", seconds), "Packet Size" ("constant (1024)", bits), "Packet Format"
// ("NONE" = unformatted), "Start Time" (10.0 secs), "Stop Time" ("Infinity" secs); for both
// times the symbol "Infinity" is the number -1.0, which disables the source resp. lets it run
// to the end. Packets leave on output stream 0, their size is rounded up.
// Statistics (local, group "Generator"): "Traffic Sent (bits/sec)", "Traffic Sent
// (packets/sec)", "Packet Size (bits)", "Packet Interarrival Time (secs)".
// The state structure is ours; the attributes, statistics and arithmetic are the model's.
class SimpleSource final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    static constexpr int kCodeStart = 1, kCodeGenerate = 2, kCodeStop = 3;

private:
    void init_enter();
    void generate_exit();
    bool is_stop() const;
    void schedule_next();

    static constexpr double kInfiniteTime = -1.0;  // the value behind the symbol "Infinity"

    std::optional<rng::Distribution> interarrival_, size_;
    std::string format_;
    SimTime start_{}, stop_{};
    bool stop_at_infinity_ = true;
    double next_gap_ = 0;  // interarrival outcome that scheduled the next packet
    Evhandle next_{};
    Stathandle bitssec_, pktssec_, pksize_, interarr_;
    std::uint64_t sent_ = 0;
};

// Attribute "service_rate" (bits/sec, default 9600). Subqueue 0, any number of input streams,
// output stream 0 (forced send on service completion).
class AcbFifo final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void init_enter();
    void arrival_enter();
    void svc_start_enter();
    void svc_compl_enter();
    bool arrival() const;
    bool svc_completion() const;
    bool can_start() const;
    bool queue_not_empty() const;

    bool server_busy_ = false;
    bool insert_ok_ = false;
    double service_rate_ = 9600;
    ObjId own_id_ = kInvalidObjId;
};

// Discards every packet and records "Traffic Sink.Traffic Received (bits | bits/sec | packets |
// packets/sec)" and "Traffic Sink.End-to-End Delay (seconds)", local and global.
class Sink final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

    std::uint64_t received() const { return received_; }

private:
    void init_enter();
    void discard_exit();

    Stathandle bits_, bitssec_, pkts_, pktssec_, delay_;
    Stathandle gbits_, gbitssec_, gpkts_, gpktssec_, gdelay_;
    std::uint64_t received_ = 0;
};

// Passive FIFO: packets are held until the downstream module requests one with an access
// interrupt (op_strm_access on its input stream); then the head is forwarded quietly.
class PcFifo final : public Process {
public:
    static const FsmDef& table();
    const FsmDef& fsm() const override { return table(); }
    void bind(Binder& b) override;

private:
    void ins_tail_enter();
    void send_head_enter();
    bool arrival() const;
    bool service() const;
};

// Registers "simple_source", "acb_fifo", "sink", "pc_fifo".
void register_std_models(ProcessModelRegistry& reg);

}  // namespace netlab::process::models
