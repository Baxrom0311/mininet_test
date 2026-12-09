#include "netlab/ethernet/station.hpp"

#include <utility>

#include "netlab/ethernet/formats.hpp"
#include "netlab/ethernet/topology.hpp"

namespace netlab::ethernet {

using namespace process::kp;
using process::IntrptType;

const FsmDef& MacInterface::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "ethernet_mac_interface";
        d.initial = "init";
        d.states = {
            {"init", false, "init_enter", "init_exit", "register as mac_if, create the request ICI"},
            {"wait", false, "wait_enter", "wait_exit", "find the MAC and the streams"},
            {"idle", false, "", "idle_exit", "forward packets in both directions"},
        };
        d.transitions = {
            {"init", "wait", "SELF", "", "tr_0"},
            {"init", "init", "default", "", "tr_init_wait"},
            {"wait", "idle", "SELF", "", "tr_1"},
            {"wait", "wait", "default", "", "tr_wait"},
            {"idle", "idle", "default", "", "tr_2"},
        };
        d.attributes = {
            {"low dest address", process::AttrValue{std::int64_t{-2}}, "",
             "lowest destination address; -2 = Minimum Dest Address, -1 = Broadcast",
             {{"Minimum Dest Address", -2.0}, {"Broadcast", -1.0}}},
            {"high dest address", process::AttrValue{std::int64_t{-2}}, "",
             "highest destination address; -2 = Maximum Dest Address, -1 = Broadcast",
             {{"Maximum Dest Address", -2.0}, {"Broadcast", -1.0}}},
        };
        d.intrpts.begsim = true;
        d.doc = "Generic LLC: chooses destination MAC addresses and builds the mac_request ICI.";
        return d;
    }();
    return def;
}

void MacInterface::bind(Binder& b) {
    b.exec("init_enter", &MacInterface::init_enter);
    b.exec("init_exit", &MacInterface::init_exit);
    b.exec("wait_enter", &MacInterface::wait_enter);
    b.exec("wait_exit", &MacInterface::wait_exit);
    b.exec("idle_exit", &MacInterface::idle_exit);
    b.cond("SELF", &MacInterface::c_self);
}

bool MacInterface::c_self() const { return intrpt().type == IntrptType::Self; }

void MacInterface::init_enter() {
    if (init_entered_) return;
    init_entered_ = true;
    self_ = op_id_self().value_or(process::kInvalidObjId);
    node_ = node_of(self_);
    shared_ = EthShared::of(module().network());
    (void)op_pro_registry_register("mac_if");
    (void)op_pro_registry_attr_set(self(), "location", process::AttrValue{std::string("mac_if")});
    if (auto ici = create_ici(fmt_name::kMacRequest)) req_ = std::move(*ici);
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void MacInterface::init_exit() {
    std::int64_t v = -2;
    if (auto r = op_ima_obj_attr_get(self_, "low dest address", v); r) low_ = v;
    v = -2;
    if (auto r = op_ima_obj_attr_get(self_, "high dest address", v); r) high_ = v;
}

void MacInterface::wait_enter() {
    if (wait_entered_) return;
    wait_entered_ = true;
    (void)op_intrpt_schedule_self(op_sim_time().value_or(SimTime{}), 0);
}

void MacInterface::wait_exit() {
    auto* net = op_kp_network();
    if (net == nullptr) return;
    auto macs = net->registry().discover(node_, "", {{"protocol", process::AttrValue{std::string("mac")}}});
    if (macs.size() != 1) {
        (void)op_sim_end("ethernet_mac_interface: the node must contain exactly one MAC process");
        return;
    }
    if (auto v = op_pro_registry_attr_get(macs.front(), "module objid"))
        if (auto i = process::attr_as_int(*v)) mac_ = static_cast<ObjId>(*i);
    for (const StreamRef& s : out_streams_of(self_))
        if (s.module == mac_) strm_to_mac_ = s.index;
    for (const StreamRef& s : in_streams_of(self_))
        if (s.module == mac_) strm_from_mac_ = s.index;
    if (shared_ != nullptr) my_address_ = shared_->addresses().address_of(mac_).value_or(kUninitAddr);
    if (low_ == kBroadcastAddr && high_ != kBroadcastAddr)
        (void)op_sim_end("ethernet_mac_interface: only one end of the destination range is Broadcast");
}

std::int64_t MacInterface::pick_destination() {
    if (low_ == kBroadcastAddr && high_ == kBroadcastAddr) return kBroadcastAddr;
    if (low_ >= 0 && low_ == high_) return low_;
    if (!destinations_loaded_) {
        destinations_loaded_ = true;
        if (shared_ != nullptr) destinations_ = shared_->addresses().destinations();
    }
    if (destinations_.empty()) return kUninitAddr;
    std::size_t lo = 0, hi = destinations_.size() - 1;
    if (low_ >= 0 || high_ >= 0) {
        for (std::size_t i = 0; i < destinations_.size(); ++i) {
            if (low_ >= 0 && destinations_[i] == low_) lo = i;
            if (high_ >= 0 && destinations_[i] == high_) hi = i;
        }
        if (hi < lo) std::swap(lo, hi);
    }
    const double span = static_cast<double>(hi - lo + 1);
    for (int attempt = 0; attempt < 1024; ++attempt) {
        const auto draw = op_dist_uniform(span).value_or(0.0);
        const std::size_t idx = lo + static_cast<std::size_t>(draw);
        const std::int64_t addr = destinations_[idx < destinations_.size() ? idx : destinations_.size() - 1];
        if (addr != my_address_) return addr;
        if (hi == lo) break;
    }
    return kUninitAddr;
}

void MacInterface::idle_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type != IntrptType::Stream) return;
    auto got = op_pk_get(in.strm);
    if (!got) return;
    packet::Packet pk = std::move(*got);
    if (in.strm == strm_from_mac_) {
        ++received_;
        (void)op_pk_send(std::move(pk), 0);
        return;
    }
    const std::int64_t dest = pick_destination();
    if (dest == kUninitAddr || !req_) {
        (void)op_pk_destroy(pk);
        return;
    }
    (void)op_ici_attr_set_int64(*req_, "dest_addr", dest);
    (void)op_ici_install(*req_);
    ++sent_;
    (void)op_pk_send(std::move(pk), strm_to_mac_);
    (void)op_ici_install(std::nullopt);
}

// ---- eth_sink_v2 ------------------------------------------------------------------------------

const FsmDef& EthSink::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "eth_sink_v2";
        d.initial = "Init";
        // Two states joined by two `PK_ARRIVAL` transitions, and the packet is taken and
        // destroyed in DISCARD's *exit* executive. An unforced state's exit executive runs on
        // the *next* interrupt, so the sink reads each packet one arrival late and the last one
        // stays in its input stream until the end of the run - exactly like the studied model
        // (nothing observable depends on it: the packets are only destroyed). `Init` carries no
        // code, and the process takes no begsim or endsim interrupt.
        d.states = {{"Init", false, "", "", "no code"},
                    {"DISCARD", false, "", "discard", "take and destroy the previous packet"}};
        d.transitions = {{"Init", "DISCARD", "PK_ARRIVAL", "", "t2"},
                         {"DISCARD", "DISCARD", "PK_ARRIVAL", "", "tr_4"}};
        d.doc = "Terminal module of the generic Ethernet station: discards everything.";
        return d;
    }();
    return def;
}

void EthSink::bind(Binder& b) {
    b.exec("discard", &EthSink::discard_exit);
    b.cond("PK_ARRIVAL", [this] { return intrpt().type == IntrptType::Stream; });
}

void EthSink::discard_exit() {
    const process::Interrupt& in = intrpt();
    if (in.type != IntrptType::Stream) return;
    if (auto pk = op_pk_get(in.strm)) {
        ++received_;
        bits_ += pk->size_bits();
        (void)op_pk_destroy(*pk);
    }
}

}  // namespace netlab::ethernet
