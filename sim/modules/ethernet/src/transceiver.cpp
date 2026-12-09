#include "netlab/ethernet/transceiver.hpp"

#include <utility>

#include "netlab/ethernet/formats.hpp"
#include "netlab/netmodel/pipeline.hpp"

namespace netlab::ethernet {

using namespace process::kp;

namespace {
double attr_dbl(ObjId obj, std::string_view name, double fallback) {
    double v = fallback;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}
}  // namespace

// ---- transmitter ------------------------------------------------------------------------------

const FsmDef& PtpTransmitter::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_pt_tx";
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "read the channel data rate, register the busy statistic"},
            {"idle", false, "", "handle", "serialise transmissions on the channel"},
        };
        d.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        d.attributes = {
            {"data rate", AttrValue{kRate100M}, "bits/sec", "channel 0 data rate", {}},
            {"delay", AttrValue{0.0}, "sec", "propagation delay of the attached link", {}},
            {"transceiver", AttrValue{std::string("tx")}, "", "marks the module as a transmitter", {}},
            {"peer rx", AttrValue{std::int64_t{-1}}, "", "object id of the receiver at the far end", {}},
        };
        d.intrpts.begsim = true;
        d.doc = "Point-to-point transmitter: transmission delay, busy statistic, abort command.";
        return d;
    }();
    return def;
}

void PtpTransmitter::bind(Binder& b) {
    b.exec("init", &PtpTransmitter::init_enter);
    b.exec("handle", &PtpTransmitter::idle_exit);
}

void PtpTransmitter::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    rate_ = attr_dbl(self_, "data rate", kRate100M);
    prop_delay_ = SimTime::from_seconds(attr_dbl(self_, "delay", 0.0));
    std::int64_t peer = -1;
    (void)op_ima_obj_attr_get(self_, "peer rx", peer);
    peer_rx_ = peer < 0 ? process::kInvalidObjId : static_cast<ObjId>(peer);
    if (auto h = op_stat_reg(stat_name::kTxBusy, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) busy_stat_ = *h;
    (void)op_stat_write(busy_stat_, 0.0);
}

void PtpTransmitter::start_next() {
    if (queue_.empty()) return;
    packet::Packet pk = std::move(queue_.front());
    queue_.pop_front();
    const std::uint64_t bits = pk.size_bits();
    busy_ = true;
    (void)op_stat_write(busy_stat_, 1.0);
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (auto ev = op_intrpt_schedule_self(now + bit_time(bits, rate_), kTrxTxDone)) done_ = *ev;
    // The frame reaches the far receiver when its first bit arrives: the stream carries the
    // link's propagation delay.
    (void)op_pk_send(std::move(pk), 0);
}

void PtpTransmitter::idle_exit() {
    const process::Interrupt& in = intrpt();
    switch (in.type) {
        case process::IntrptType::Stream: {
            auto pk = op_pk_get(in.strm);
            if (!pk) return;
            queue_.push_back(std::move(*pk));
            if (!busy_) start_next();
            return;
        }
        case process::IntrptType::Self:
            if (in.code == kTrxTxDone) {
                busy_ = false;
                done_ = Evhandle{};
                (void)op_stat_write(busy_stat_, 0.0);
                start_next();
            }
            return;
        case process::IntrptType::Remote:
            if (in.code == kTrxAbort) {
                // The MAC jammed and aborted: stop the remainder of the frame and tell the far
                // receiver, which sees the truncated transmission after the propagation delay.
                if (busy_) {
                    (void)op_ev_cancel_if_pending(done_);
                    done_ = Evhandle{};
                    busy_ = false;
                    (void)op_stat_write(busy_stat_, 0.0);
                    if (peer_rx_ != process::kInvalidObjId) {
                        const SimTime now = op_sim_time().value_or(SimTime{});
                        (void)op_intrpt_schedule_remote(now + prop_delay_, kTrxAbort, peer_rx_);
                    }
                }
                start_next();
            }
            return;
        default: return;
    }
}

// ---- receiver ---------------------------------------------------------------------------------

const FsmDef& PtpReceiver::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_pt_rx";
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "read the channel data rate, register the busy statistic"},
            {"idle", false, "", "handle", "time the reception and deliver the frame"},
        };
        d.transitions = {{"init", "idle", "default", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        d.attributes = {
            {"data rate", AttrValue{kRate100M}, "bits/sec", "channel 0 data rate", {}},
            {"ber", AttrValue{0.0}, "", "bit error probability of the attached link", {}},
            {"ecc threshold", AttrValue{0.0}, "", "highest tolerated fraction of bit errors", {}},
            {"transceiver", AttrValue{std::string("rx")}, "", "marks the module as a receiver", {}},
        };
        d.intrpts.begsim = true;
        d.doc = "Point-to-point receiver: busy statistic from first to last bit, error/ecc stages.";
        return d;
    }();
    return def;
}

void PtpReceiver::bind(Binder& b) {
    b.exec("init", &PtpReceiver::init_enter);
    b.exec("handle", &PtpReceiver::idle_exit);
}

void PtpReceiver::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    rate_ = attr_dbl(self_, "data rate", kRate100M);
    ber_ = attr_dbl(self_, "ber", 0.0);
    ecc_threshold_ = attr_dbl(self_, "ecc threshold", 0.0);
    if (auto h = op_stat_reg(stat_name::kRxBusy, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) busy_stat_ = *h;
    (void)op_stat_write(busy_stat_, 0.0);
}

void PtpReceiver::idle_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type == process::IntrptType::Stream) {
        auto pk = op_pk_get(in.strm);
        if (!pk) return;
        const std::uint64_t bits = pk.value().size_bits();
        rx_.push_back(std::move(*pk));
        (void)op_stat_write(busy_stat_, 1.0);
        const SimTime now = op_sim_time().value_or(SimTime{});
        if (auto ev = op_intrpt_schedule_self(now + bit_time(bits, rate_), kTrxRxDone)) done_ = *ev;
        return;
    }
    if (in.type == process::IntrptType::Self && in.code == kTrxRxDone) {
        done_ = Evhandle{};
        if (rx_.empty()) return;
        packet::Packet pk = std::move(rx_.front());
        rx_.pop_front();
        bool accept = true;
        if (ber_ > 0) {
            const std::uint64_t bits = pk.size_bits();
            const std::int64_t errors = netmodel::stages::sample_bit_errors(rng(), bits, ber_);
            accept = bits == 0 || static_cast<double>(errors) / static_cast<double>(bits) <= ecc_threshold_;
        }
        // The frame is delivered first and the falling edge of `busy` follows, so a module sees
        // the end-of-reception stream interrupt before the statistic interrupt.
        if (accept) {
            (void)op_pk_send(std::move(pk), 0);
        } else {
            (void)op_pk_destroy(pk);
        }
        (void)op_stat_write(busy_stat_, 0.0);
        return;
    }
    if (in.type == process::IntrptType::Remote && in.code == kTrxAbort) {
        (void)op_ev_cancel_if_pending(done_);
        done_ = Evhandle{};
        if (!rx_.empty()) {
            packet::Packet pk = std::move(rx_.front());
            rx_.pop_front();
            (void)op_pk_destroy(pk);
        }
        (void)op_stat_write(busy_stat_, 0.0);
        return;
    }
}

void register_transceiver_models(process::ProcessModelRegistry& reg) {
    (void)reg.add<PtpTransmitter>("eth_pt_tx");
    (void)reg.add<PtpReceiver>("eth_pt_rx");
}

}  // namespace netlab::ethernet
