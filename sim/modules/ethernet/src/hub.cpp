#include "netlab/ethernet/hub.hpp"

#include <format>
#include <utility>

#include "netlab/ethernet/formats.hpp"
#include "netlab/ethernet/topology.hpp"

namespace netlab::ethernet {

using namespace process::kp;
using process::IntrptType;

namespace {
double attr_dbl(ObjId obj, std::string_view name, double fallback) {
    double v = fallback;
    if (auto r = op_ima_obj_attr_get(obj, name, v); !r) return fallback;
    return v;
}
}  // namespace

const FsmDef& EthernetHub::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "ethernet_hub_v2";
        d.initial = "init";
        d.states = {
            {"init", false, "init_enter", "init_exit", "register, build the client table"},
            {"init2", false, "init2_enter", "init2_exit", "read the final client addresses"},
            {"wait", false, "", "wait_exit", "idle: no receiver is busy"},
            {"dfr_on", false, "dfr_on_enter", "", "exactly one receiver is busy"},
            {"pk_send", false, "pk_send_enter", "", "a frame was received: repeat it"},
            {"collsn", true, "collsn_enter", "", "a second receiver became busy: collision"},
            {"dfr_off", true, "dfr_off_enter", "", "release deference after the link delay and IFS"},
            {"hold", false, "", "hold_exit", "wait until every receiver is idle again"},
            {"destroy", true, "destroy_enter", "", "discard a frame that completed during a collision"},
        };
        d.transitions = {
            {"init", "init2", "SELF", "", "tr_120"},
            {"init", "init", "default", "", "tr_init_wait"},
            {"init2", "dfr_off", "SELF", "", "tr_122"},
            {"init2", "init2", "default", "", "tr_init2_wait"},
            {"dfr_off", "wait", "", "", "tr_15"},
            {"wait", "dfr_on", "RX_BUSY_HIGH", "", "tr_1"},
            {"wait", "wait", "default", "", "tr_wait"},
            {"dfr_on", "pk_send", "FRM_ARRVL", "", "tr_3"},
            {"dfr_on", "collsn", "RX_BUSY_HIGH", "", "tr_5"},
            {"dfr_on", "dfr_off", "RX_BUSY_LOW", "DEC_RX_BUSY", "tr_90"},
            {"dfr_on", "dfr_on", "default", "", "tr_dfr_on"},
            {"pk_send", "dfr_off", "RX_BUSY_LOW", "DEC_RX_BUSY", "tr_31"},
            {"pk_send", "pk_send", "default", "", "tr_pk_send"},
            {"collsn", "hold", "", "", "tr_30"},
            {"hold", "destroy", "FRM_ARRVL", "", "tr_61"},
            {"hold", "hold", "RX_BUSY_HIGH", "", "tr_54"},
            {"hold", "dfr_off", "RX_BUSY_LOW_LAST", "", "tr_59"},
            {"hold", "hold", "default", "", "tr_60"},
            {"destroy", "hold", "", "", "tr_62"},
        };
        d.attributes = {};
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"EthShared* shared_",
                        "ObjId self_, node_",
                        "std::vector<Client> clients_",
                        "double bit_rate_",
                        "SimTime ifs_, slot_time_",
                        "int num_rx_busy_, stat_index1_",
                        "SimTime time_busy_start_",
                        "bool optimization_, init_entered_",
                        "BurstStatus burst_",
                        "Stathandle rcv_bitsec_, rcv_pksec_, fwd_bitsec_, fwd_pksec_, util_, coll_"};
        d.intrpts.begsim = true;
        d.doc = "Repeater hub: central deference/collision arbitration and frame repetition.";
        return d;
    }();
    return def;
}

void EthernetHub::bind(Binder& b) {
    b.exec("init_enter", &EthernetHub::init_enter);
    b.exec("init_exit", &EthernetHub::init_exit);
    b.exec("init2_enter", &EthernetHub::init2_enter);
    b.exec("init2_exit", &EthernetHub::init2_exit);
    b.exec("wait_exit", &EthernetHub::wait_exit);
    b.exec("dfr_on_enter", &EthernetHub::dfr_on_enter);
    b.exec("pk_send_enter", &EthernetHub::pk_send_enter);
    b.exec("collsn_enter", &EthernetHub::collsn_enter);
    b.exec("dfr_off_enter", &EthernetHub::dfr_off_enter);
    b.exec("hold_exit", &EthernetHub::hold_exit);
    b.exec("destroy_enter", &EthernetHub::destroy_enter);
    b.exec("DEC_RX_BUSY", [this] { if (num_rx_busy_ > 0) --num_rx_busy_; });
    b.cond("SELF", &EthernetHub::c_self);
    b.cond("RX_BUSY_HIGH", &EthernetHub::c_rx_busy_high);
    b.cond("RX_BUSY_LOW", &EthernetHub::c_rx_busy_low);
    b.cond("RX_BUSY_LOW_LAST", &EthernetHub::c_rx_busy_low_last);
    b.cond("FRM_ARRVL", &EthernetHub::c_frm_arrvl);
}

void EthernetHub::log(std::string line) const { module().network().log_at(module(), std::move(line)); }

bool EthernetHub::c_self() const { return intrpt().type == IntrptType::Self; }
bool EthernetHub::c_rx_busy_high() const {
    return intrpt().type == IntrptType::Stat && intrpt().stat_value == 1.0;
}
bool EthernetHub::c_rx_busy_low() const {
    return intrpt().type == IntrptType::Stat && intrpt().stat_value == 0.0;
}
bool EthernetHub::c_rx_busy_low_last() const { return c_rx_busy_low() && num_rx_busy_ == 0; }
bool EthernetHub::c_frm_arrvl() const { return intrpt().type == IntrptType::Stream; }

void EthernetHub::init_enter() {
    if (init_entered_) return;
    init_entered_ = true;
    self_ = op_id_self().value_or(process::kInvalidObjId);
    node_ = node_of(self_);
    shared_ = EthShared::of(module().network());
    (void)op_pro_registry_register("eth_hub");
    (void)op_pro_registry_attr_set(self(), "protocol", process::AttrValue{std::string("eth_hub")});
    (void)op_pro_registry_attr_set(self(), "module objid", process::AttrValue{std::int64_t{self_}});

    auto reg = [&](std::string_view name) {
        auto h = op_stat_reg(std::string("Ethernet.") + std::string(name), OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        return h ? *h : Stathandle{};
    };
    rcv_bitsec_ = reg("Traffic Received (bits/sec)");
    rcv_pksec_ = reg("Traffic Received (packets/sec)");
    fwd_bitsec_ = reg("Traffic Forwarded (bits/sec)");
    fwd_pksec_ = reg("Traffic Forwarded (packets/sec)");
    util_ = reg("Utilization");
    coll_ = reg("Collision Count");
    (void)op_stat_write(util_, 0.0);
    (void)op_stat_write(coll_, 0.0);

    if (auto v = op_ima_sim_attr_get("Eth Hub Optimization")) {
        if (auto t = process::attr_as_toggle(*v)) optimization_ = *t;
    }
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void EthernetHub::init_exit() {
    // One client per connected receiver; ports are paired by index (in stream n, out stream n,
    // input statistic n) exactly as the studied hub node models wire them.
    auto* m = op_kp_module();
    if (m == nullptr) return;
    const std::size_t wires = m->in_statwires().size();
    for (std::size_t i = 0; i < wires; ++i) {
        Client c;
        c.stat_index = static_cast<int>(i);
        c.rx = m->in_statwires()[i].src_module;
        if (c.rx == process::kInvalidObjId) continue;
        const double rate = attr_dbl(c.rx, "data rate", 0.0);
        if (!valid_link_rate(rate) || rate == kRate10G) {
            (void)op_sim_end("Ethernet hub: unsupported link data rate on a hub port");
            return;
        }
        if (bit_rate_ == 0) {
            bit_rate_ = rate;
            ifs_ = bit_time(kIfsSize, rate);
            slot_time_ = bit_time(slot_bits(rate), rate);
        } else if (rate != bit_rate_) {
            (void)op_sim_end("Ethernet hub: all ports must run at the same data rate");
            return;
        }
        c.link_delay = SimTime::from_seconds(attr_dbl(c.rx, "delay", 0.0));
        // The client MAC sits behind the transmitter that feeds our receiver.
        ObjId client_tx = process::kInvalidObjId;
        for (const StreamRef& s : in_streams_of(c.rx)) client_tx = s.module;
        if (client_tx == process::kInvalidObjId) continue;
        c.node = node_of(client_tx);
        if (auto peer = in_stream_from_peer(client_tx)) c.mac = peer->module;
        if (node_has_protocol(c.node, "eth_hub")) {
            (void)op_sim_end("Ethernet hub: hubs cannot be concatenated");
            return;
        }
        c.type = node_has_protocol(c.node, "bridge") ? ClientType::Bridge : ClientType::Station;
        // Our transmitter towards this client: the out stream with the same index.
        for (const StreamRef& s : out_streams_of(self_))
            if (s.index == c.stat_index) {
                c.tx = s.module;
                c.out_stream = s.index;
            }
        if (c.mac != process::kInvalidObjId && shared_ != nullptr) {
            c.svars = shared_->svars(c.mac);
            c.svars->hub_busy = 0;
            c.svars->time_def_chng = SimTime{};
            auto cm = op_kp_module_of(c.mac);
            if (cm && (*cm)->partition() != module().partition()) {
                // The hub writes the deference cells of its clients directly (as the studied
                // model writes their state variables), so a client in another partition would
                // read them while the hub writes them: the result would depend on the partition
                // count. A hub and its stations therefore belong to one partition.
                (void)op_sim_end("Ethernet hub: a client MAC is in another partition "
                                 "(a hub and its stations must share one partition)");
                return;
            }
        }
        clients_.push_back(c);
    }
    // Two largest link delays versus the slot time (a warning in the studied model).
    SimTime max1{}, max2{};
    for (const Client& c : clients_) {
        if (c.link_delay > max1) {
            max2 = max1;
            max1 = c.link_delay;
        } else if (c.link_delay > max2) {
            max2 = c.link_delay;
        }
    }
    if (SimTime::from_ps(2 * (max1.ps() + max2.ps())) > slot_time_)
        log("hub: twice the sum of the two largest link delays exceeds the slot time");
    num_rx_busy_ = 0;
    burst_ = BurstStatus::Off;
}

void EthernetHub::init2_enter() {
    if (init2_entered_) return;
    init2_entered_ = true;
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void EthernetHub::init2_exit() {
    if (shared_ == nullptr) return;
    for (Client& c : clients_) c.address = shared_->addresses().address_of(c.mac).value_or(kUninitAddr);
}

void EthernetHub::wait_exit() {
    if (c_rx_busy_high()) {
        time_busy_start_ = op_sim_time().value_or(SimTime{});
        (void)op_stat_write(util_, 1.0);
    }
}

void EthernetHub::dfr_on_enter() {
    stat_index1_ = intrpt().stat;
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (burst_ == BurstStatus::Off) {
        for (Client& c : clients_) {
            if (c.svars == nullptr) continue;
            c.svars->hub_busy = 1;
            c.svars->time_def_chng = now + c.link_delay;
        }
    }
    ++num_rx_busy_;
}

void EthernetHub::pk_send_enter() {
    const int in_strm = intrpt().strm;
    auto got = op_pk_get(in_strm);
    if (!got) return;
    packet::Packet pk = std::move(*got);
    const double bits = static_cast<double>(pk.size_bits());
    (void)op_stat_write(rcv_bitsec_, bits);
    (void)op_stat_write(fwd_bitsec_, bits);
    (void)op_stat_write(rcv_pksec_, 1.0);
    (void)op_stat_write(fwd_pksec_, 1.0);

    const std::int64_t dst = pk.get_int(eth_fd::kDstAddr).value_or(kBroadcastAddr);
    bool sent_any = false;
    for (const Client& c : clients_) {
        if (c.stat_index == in_strm || c.out_stream < 0) continue;
        const bool match = !optimization_ || c.address == dst || c.address == kBroadcastAddr ||
                           dst == kBroadcastAddr || dst == kBridgeBroadcastAddr;
        if (!match) continue;
        if (auto copy = op_pk_copy(pk)) {
            (void)op_pk_send(std::move(*copy), c.out_stream);
            sent_any = true;
        }
    }
    if (optimization_ && !sent_any) {
        // Destination unknown to the hub: every bridge-type client gets a copy.
        for (const Client& c : clients_) {
            if (c.stat_index == in_strm || c.out_stream < 0 || c.type != ClientType::Bridge) continue;
            if (auto copy = op_pk_copy(pk)) (void)op_pk_send(std::move(*copy), c.out_stream);
        }
    }
    if (bit_rate_ == kRate1G) {
        for (const Client& c : clients_)
            if (c.stat_index == in_strm && c.svars != nullptr) burst_ = c.svars->burst;
    }
    (void)op_pk_destroy(pk);
    (void)op_stat_write(rcv_bitsec_, 0.0);
    (void)op_stat_write(fwd_bitsec_, 0.0);
    (void)op_stat_write(rcv_pksec_, 0.0);
    (void)op_stat_write(fwd_pksec_, 0.0);
}

void EthernetHub::collsn_enter() {
    ++num_rx_busy_;
    // Two writes, so that the hub's collision count equals the sum of the stations' counts.
    (void)op_stat_write(coll_, 1.0);
    (void)op_stat_write(coll_, 1.0);
    stat_index2_ = intrpt().stat;
    burst_ = BurstStatus::Off;
    const SimTime now = op_sim_time().value_or(SimTime{});
    for (const Client& c : clients_) {
        if (optimization_ && c.stat_index != stat_index1_ && c.stat_index != stat_index2_) continue;
        if (c.mac == process::kInvalidObjId) continue;
        (void)op_intrpt_schedule_remote(now + c.link_delay, kCollisionOn, c.mac);
    }
}

void EthernetHub::dfr_off_enter() {
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (burst_ == BurstStatus::Off) {
        for (Client& c : clients_) {
            const SimTime defer_time = now == SimTime{} ? SimTime{} : now + c.link_delay + ifs_;
            if (c.svars != nullptr) {
                c.svars->hub_busy = 0;
                c.svars->time_def_chng = defer_time;
            }
            if (c.mac != process::kInvalidObjId)
                (void)op_intrpt_schedule_remote(defer_time, kDeferenceOff, c.mac);
        }
    }
    if (c_rx_busy_low()) {
        (void)op_stat_write(util_, 0.0);
        (void)time_busy_start_;
    }
}

void EthernetHub::hold_exit() {
    if (c_rx_busy_high()) {
        ++num_rx_busy_;
        (void)op_stat_write(coll_, 1.0);
        if (optimization_) {
            const SimTime now = op_sim_time().value_or(SimTime{});
            for (const Client& c : clients_)
                if (c.stat_index == intrpt().stat && c.mac != process::kInvalidObjId)
                    (void)op_intrpt_schedule_remote(now + c.link_delay, kCollisionOn, c.mac);
        }
        return;
    }
    if (c_rx_busy_low()) --num_rx_busy_;
}

void EthernetHub::destroy_enter() {
    auto got = op_pk_get(intrpt().strm);
    if (!got) return;
    const double bits = static_cast<double>(got->size_bits());
    (void)op_stat_write(rcv_bitsec_, bits);
    (void)op_stat_write(rcv_pksec_, 1.0);
    (void)op_pk_destroy(*got);
    (void)op_stat_write(rcv_bitsec_, 0.0);
    (void)op_stat_write(rcv_pksec_, 0.0);
}

}  // namespace netlab::ethernet
