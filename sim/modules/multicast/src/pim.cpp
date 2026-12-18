#include "netlab/multicast/pim.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "netlab/multicast/igmp.hpp"

namespace netlab::multicast {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

SimTime now_time() { return op_sim_time().value_or(SimTime{}); }
double now_sec() { return op_sim_time_sec().value_or(0.0); }
constexpr int kProcedureCode = -50;  // OPC_INT_UNDEF, the code a procedure interrupt carries

Stathandle reg_local(std::string_view name) {
    return op_stat_reg(name, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).value_or(Stathandle{});
}
Stathandle reg_global(std::string_view name) {
    return op_stat_reg(name, OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL).value_or(Stathandle{});
}

bool source_in_prune_list(netaddr::Ipv4Address src, const std::vector<JoinPruneSource>* prunes) {
    if (prunes == nullptr) return false;
    for (const JoinPruneSource& s : *prunes)
        if (s.src_addr == src) return true;
    return false;
}

}  // namespace

void pim_fail_rec_invoke(McastNode& node, FailRecEvent ev) {
    if (!node.pim_sm.valid()) return;
    PimArg arg;
    arg.kind = PimArg::Kind::Observer;
    arg.observer = ev;
    (void)op_pro_invoke(node.pim_sm, &arg);
}

// =================================================================================================
// the FSM table (spec 15.1)
// =================================================================================================
const FsmDef& PimSm::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelPimSm);
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "", "init_exit", "empty; the work is in the transition executive"},
            {"START", false, "", "start_exit", "waits for the multicast start time"},
            {"IDLE", false, "", "idle_exit", "the only blocking state once started"},
        };
        d.transitions = {
            {"INIT", "START", "", "do_init", "tr_0"},
            {"START", "IDLE", "started_cond", "", "START"},
            {"START", "START", "default", "", "tr_1"},
            {"IDLE", "IDLE", "is_rte_plus", "rte_plus", "RTE_PLUS"},
            {"IDLE", "IDLE", "is_join_prune", "join_prune_msg", "JOIN_PRUNE_MSG"},
            {"IDLE", "IDLE", "is_data_pkt", "data_pkt", "DATA_PKT"},
            {"IDLE", "IDLE", "is_register", "register_msg", "REGISTER_MSG"},
            {"IDLE", "IDLE", "is_hello", "hello_msg", "HELLO_MSG"},
            {"IDLE", "IDLE", "is_rte_minus", "rte_minus", "RTE_MINUS"},
            {"IDLE", "IDLE", "is_data_rate_timer", "data_rate_timer_expired", "DATA_RATE_TIMER_EXPD"},
            {"IDLE", "IDLE", "is_register_stop", "register_stop_msg", "REGISTER_STOP_MSG"},
            {"IDLE", "IDLE", "is_rpf_update", "rpf_update", "RPF_UPDATE"},
            {"IDLE", "IDLE", "is_dr_timeout", "dr_timeout", "DR_TIMEOUT"},
            {"IDLE", "IDLE", "is_send_join_prune", "send_periodic_join_prune_msg", "SEND_JOIN_PRUNE_MSG"},
            {"IDLE", "IDLE", "is_send_hello", "send_hello_compute", "SEND_HELLO_MSG"},
            {"IDLE", "IDLE", "is_fail_rec", "fail_recover", "FAILURE_RECOVERY"},
            {"IDLE", "IDLE", "is_end_sim", "flush_convergence", "END_SIM"},
            {"IDLE", "IDLE", "default", "pim_error", "tr_invalid"},
        };
        d.intrpts.endsim = true;
        // Spec 15.5: `PIM-SM Sim Efficiency`, the one attribute `ip_pim_sm.pr.m` declares.
        d.attributes = pim_sm_attribute_defs();
        d.doc = "PIM sparse mode: neighbours, DR election, the multicast route table, join/prune, "
                "register, data forwarding and SPT switchover";
        return d;
    }();
    return def;
}

void PimSm::bind(Binder& b) {
    b.exec("init_exit", &PimSm::init_exit);
    b.exec("do_init", &PimSm::do_init);
    b.exec("start_exit", &PimSm::start_exit);
    b.exec("idle_exit", &PimSm::idle_exit);
    b.exec("rte_plus", &PimSm::rte_plus);
    b.exec("rte_minus", &PimSm::rte_minus);
    b.exec("join_prune_msg", &PimSm::join_prune_msg);
    b.exec("data_pkt", &PimSm::data_pkt);
    b.exec("register_msg", &PimSm::register_msg);
    b.exec("register_stop_msg", &PimSm::register_stop_msg);
    b.exec("hello_msg", &PimSm::hello_msg);
    b.exec("data_rate_timer_expired", &PimSm::data_rate_timer_expired);
    b.exec("rpf_update", &PimSm::rpf_update);
    b.exec("dr_timeout", &PimSm::dr_timeout);
    b.exec("send_periodic_join_prune_msg", &PimSm::send_periodic_join_prune_msg);
    b.exec("send_hello_compute", [this] { send_hello_msg(kComputeInterface); });
    b.exec("fail_recover", &PimSm::fail_recover);
    b.exec("flush_convergence", &PimSm::flush_convergence);
    b.exec("pim_error", &PimSm::pim_error);
    b.cond("started_cond", &PimSm::started_cond);
    b.cond("is_rte_plus", &PimSm::is_rte_plus);
    b.cond("is_join_prune", &PimSm::is_join_prune);
    b.cond("is_data_pkt", &PimSm::is_data_pkt);
    b.cond("is_register", &PimSm::is_register);
    b.cond("is_hello", &PimSm::is_hello);
    b.cond("is_rte_minus", &PimSm::is_rte_minus);
    b.cond("is_data_rate_timer", &PimSm::is_data_rate_timer);
    b.cond("is_register_stop", &PimSm::is_register_stop);
    b.cond("is_rpf_update", &PimSm::is_rpf_update);
    b.cond("is_dr_timeout", &PimSm::is_dr_timeout);
    b.cond("is_send_join_prune", &PimSm::is_send_join_prune);
    b.cond("is_send_hello", &PimSm::is_send_hello);
    b.cond("is_fail_rec", &PimSm::is_fail_rec);
    b.cond("is_end_sim", &PimSm::is_end_sim);
}

void PimSm::init_exit() {}

void PimSm::pim_error() {
    if (node_ != nullptr)
        node_->log.write(LogKind::PimInternalError, now_time(), "an invalid event has occurred in IDLE");
    (void)op_sim_end("ip_pim_sm: an invalid event has occurred",
                     node_ != nullptr ? node_->setup.node_name : std::string{});
}

// =================================================================================================
// initialisation (spec 15.2 - 15.6, 16.0)
// =================================================================================================
void PimSm::do_init() {
    sv_init();
    determine_efficiency_status();
    (void)op_pro_registry_register("pim");
    (void)op_pro_registry_attr_set(self(), "protocol", AttrValue{std::string("pim")});
    // The start self interrupt (code 2).
    (void)op_intrpt_schedule_self(now_sec() + start_time_, kCodeStart);
    if (!is_infinite(timer_info_.join_prune_holdtime)) {
        // Gated on the HOLDTIME being finite, not on the period (spec 15.2).
        (void)op_intrpt_schedule_self(now_sec() + start_time_ + timer_info_.join_prune_period, kCodeSendJoinPrune);
    }
    if (!is_infinite(timer_info_.rpf_update_period)) {
        // A hard-coded constant offset of 50 s after the start time, not one RPF period.
        (void)op_intrpt_schedule_self(now_sec() + start_time_ + kRpfTimerOffset, kCodeRpfUpdate);
    }
}

void PimSm::sv_init() {
    node_ = static_cast<McastNode*>(parmem());
    if (node_ == nullptr) {
        (void)op_sim_end("ip_pim_sm: no parent-to-child memory was installed");
        return;
    }
    if (void* am = argmem(); am != nullptr) {
        const auto* arg = static_cast<const PimArg*>(am);
        if (arg->kind == PimArg::Kind::Start) start_time_ = arg->start_time;
    } else {
        start_time_ = node_->start_time;
    }

    MrouteHooks h;
    h.clock = [] { return now_time(); };
    h.schedule_oif_timeout = [this](RteEntry& e, OifEntry& o) { schedule_oif_timeout(e, o); };
    h.cancel_oif_timeout = [this](OifEntry& o) { cancel_oif_timeout(o); };
    h.cancel_entry_timers = [](RteEntry& e) {
        if (e.data_timeout.valid()) (void)op_ev_cancel_if_pending(e.data_timeout);
        if (e.send_reg_stop.valid()) (void)op_ev_cancel_if_pending(e.send_reg_stop);
        if (e.send_reg.valid()) (void)op_ev_cancel_if_pending(e.send_reg);
    };
    h.convergence = [this](netaddr::Ipv4Address g) { trigger_convergence(g); };
    routes_.set_hooks(h);

    PimNbrHooks nh;
    nh.clock = [] { return now_time(); };
    nh.schedule_dr_timeout = [this](std::int32_t iface, const NbrEntry& n) {
        DrEntry* dr = drs_.at(iface);
        if (dr == nullptr) return;
        if (dr->timeout.valid()) (void)op_ev_cancel_if_pending(dr->timeout);
        const auto ev = op_intrpt_schedule_self(n.expire_time(), dr_timeout_code(iface));
        if (ev) dr->timeout = *ev;
    };
    nh.cancel_dr_timeout = [this](std::int32_t iface) {
        DrEntry* dr = drs_.at(iface);
        if (dr == nullptr || !dr->timeout.valid()) return;
        (void)op_ev_cancel_if_pending(dr->timeout);
        dr->timeout = Evhandle{};
    };
    nbrs_.set_hooks(nh);

    // `SPT Threshold Configuration`: with zero rows the threshold is 0 and the interval 1 s, so
    // the counting path is taken and the switch happens at the first data-rate tick. OPNET's own
    // loop overwrites the same two scalars for every row, so only the last row takes effect and
    // the per-row ACL is never applied; we keep one threshold per router (spec 15.4).
    if (node_->setup.pim.spt_thresholds.empty()) {
        source_threshold_ = 0.0;
        interval_ = 1.0;
    } else {
        const SptThresholdRow& row = node_->setup.pim.spt_thresholds.back();
        source_threshold_ = row.source_threshold_kbps;
        interval_ = row.interval_s;
        if (source_threshold_ != kSwitchAfterFirstPacket) source_threshold_ *= 1000.0;  // kbps -> bps
        // The interval reaches `op_intrpt_schedule_self` directly, so it is validated the way
        // `read_timer_attrs` validates the RPF period (deviation 26.4j): `Infinity` means "never
        // run the data-rate timer", and a non-positive or non-finite one would make it a
        // zero-delay self interrupt that spins for ever at one simulated instant
        // (correction 29.15).
        if (interval_ != kSwitchAfterFirstPacket && !(interval_ > 0.0 && std::isfinite(interval_))) {
            data_rate_disabled_ = true;
            node_->log.accumulate(LogKind::PimConfigWarning,
                                  "the `PIM-SM Interval` of the last `SPT Threshold Configuration` row is not a "
                                  "positive finite number of seconds: no data-rate timer runs on this router");
        }
    }

    read_timer_attrs();
    intf_init();
    dr_array_init();

    rp_.set_switches(node_->setup.rp_switches);
    rp_.set_hash_mask_length(node_->setup.pim.bootstrap.hash_mask_length);

    // The eight scalar statistics, registered both local and global (spec 20.4).
    ctrl_sent_bits_ = reg_local(stat_name::pim_ctrl_sent_bits);
    ctrl_sent_pkts_ = reg_local(stat_name::pim_ctrl_sent_pkts);
    ctrl_rcvd_bits_ = reg_local(stat_name::pim_ctrl_rcvd_bits);
    ctrl_rcvd_pkts_ = reg_local(stat_name::pim_ctrl_rcvd_pkts);
    reg_sent_bits_ = reg_local(stat_name::pim_reg_sent_bits);
    reg_sent_pkts_ = reg_local(stat_name::pim_reg_sent_pkts);
    reg_rcvd_bits_ = reg_local(stat_name::pim_reg_rcvd_bits);
    reg_rcvd_pkts_ = reg_local(stat_name::pim_reg_rcvd_pkts);
    g_ctrl_sent_bits_ = reg_global(stat_name::pim_ctrl_sent_bits);
    g_ctrl_sent_pkts_ = reg_global(stat_name::pim_ctrl_sent_pkts);
    g_ctrl_rcvd_bits_ = reg_global(stat_name::pim_ctrl_rcvd_bits);
    g_ctrl_rcvd_pkts_ = reg_global(stat_name::pim_ctrl_rcvd_pkts);
    g_reg_sent_bits_ = reg_global(stat_name::pim_reg_sent_bits);
    g_reg_sent_pkts_ = reg_global(stat_name::pim_reg_sent_pkts);
    g_reg_rcvd_bits_ = reg_global(stat_name::pim_reg_rcvd_bits);
    g_reg_rcvd_pkts_ = reg_global(stat_name::pim_reg_rcvd_pkts);

    // The static RP configuration is read here; the auto-RP and bootstrap lists are merged at
    // start time, because every router must have published its candidacies first (spec 15.3).
    const RpReadResult statics = read_static_rp(node_->setup.pim.static_rp);
    for (const RpConfigError e : statics.errors)
        node_->log.accumulate(LogKind::PimConfigWarning, std::string(to_string(e)));
    rp_.add_all(statics.entries);
}

void PimSm::read_timer_attrs() {
    const PimTimerAttrs& t = node_->setup.pim.timers;
    timer_info_.join_prune_period = static_cast<double>(t.join_prune_interval_ms) / 1000.0;
    timer_info_.data_timeout = t.data_timeout_ms == kAttrInfinite ? kInfiniteHoldtime
                                                                 : static_cast<double>(t.data_timeout_ms) / 1000.0;
    if (t.join_prune_holdtime_ms == kAttrInfinite) {
        timer_info_.join_prune_holdtime = kInfiniteHoldtime;
    } else if (t.join_prune_holdtime_ms == kAttrDefaultHoldtime) {
        timer_info_.join_prune_holdtime = 3.5 * timer_info_.join_prune_period;
    } else {
        timer_info_.join_prune_holdtime = static_cast<double>(t.join_prune_holdtime_ms) / 1000.0;
    }
    // `RPF Interval Configuration`: zero rows disable the periodic RPF update. The reference
    // holds this one attribute in an `int` and divides it by 1000 WITHOUT a cast -- unlike the
    // three conversions above, which all cast first -- so the period is truncated to whole
    // seconds: 10500 ms is a 10 s period, not 10.5 s. We truncate the same way, and then refuse
    // a non-positive result rather than rescheduling at a zero delay for ever, which is what the
    // reference does with any interval below 1000 ms (deviation 26.4j).
    if (node_->setup.rpf_interval_ms.empty()) {
        timer_info_.rpf_update_period = kInfiniteHoldtime;
    } else {
        const double seconds = static_cast<double>(node_->setup.rpf_interval_ms.front() / 1000);
        timer_info_.rpf_update_period = seconds > 0.0 ? seconds : kInfiniteHoldtime;
    }
}

void PimSm::determine_efficiency_status() {
    efficiency_ = node_->setup.pim_sim_efficiency;
    if (!efficiency_) return;
    // Rather than branching at every site, the model rewrites the configuration (spec 15.5).
    for (PimIntf& i : intf_) i.hello_holdtime = kInfiniteHoldtime;
    timer_info_.join_prune_holdtime = kInfiniteHoldtime;
    timer_info_.rpf_update_period = kInfiniteHoldtime;
    timer_info_.data_timeout = kInfiniteHoldtime;
    node_->log.write(LogKind::PimConfigWarning, now_time(),
                     "PIM-SM Sim Efficiency is enabled: the full protocol dynamics are not exercised");
}

void PimSm::intf_init() {
    intf_.assign(node_->iface_count(), PimIntf{});
    if (node_->iface_count() == 0) return;
    const bool pim_router_status = node_->setup.pim.status;
    const bool mcast_router_status = node_->setup.multicast_routing;
    for (std::size_t i = 0; i < node_->iface_count(); ++i) {
        const auto idx = static_cast<std::int32_t>(i);
        const ip::Iface& f = node_->setup.ifaces.at(idx);
        bool status = false;
        // Deviation 26.4o: a non-gateway node with `Multicast Routing` enabled is treated as
        // "PIM-SM is not configured here" rather than as an enabled interface whose hello period
        // was never written.
        if (mcast_router_status && pim_router_status && node_->is_gateway()) {
            if (!node_->iface_mcast_enabled(idx)) {
                status = false;
            } else {
                const PimIfaceRow* row = nullptr;
                for (const PimIfaceRow& r : node_->setup.pim.ifaces)
                    if (r.name == f.name) row = &r;
                if (row == nullptr) {
                    status = false;
                } else {
                    // `Sparse-Dense` is treated exactly like `Sparse`; `Dense` is disabled.
                    status = runs_pim_sm(row->mode);
                    const double period = static_cast<double>(row->hello_interval_ms) / 1000.0;
                    intf_[i].hello_period = period > 0.0 ? period : 30.0;
                    if (row->hello_holdtime_ms == kAttrInfinite) {
                        intf_[i].hello_holdtime = kInfiniteHoldtime;
                    } else if (row->hello_holdtime_ms == kAttrDefaultHoldtime) {
                        intf_[i].hello_holdtime = 3.5 * intf_[i].hello_period;
                    } else {
                        intf_[i].hello_holdtime = static_cast<double>(row->hello_holdtime_ms) / 1000.0;
                    }
                }
            }
        }
        intf_[i].pim_sm_status = status;
        // PIM-SM writes the IP interface's multicast-enabled bit, overwriting what the IP root
        // put there (spec 16.0 fact 1).
        node_->set_iface_mcast_enabled(idx, status);
        // The four per-interface statistics are registered for EVERY interface. OPNET registers
        // them by base name and renames them with " on <interface>" appended; we register the
        // final name directly, because the KP layer has no dimensioned-statistic rename.
        const std::string suffix = " on " + f.name;
        intf_[i].rcvd_pkts = reg_local(std::string(stat_name::intf_mcast_rcvd_pkts) + suffix);
        intf_[i].rcvd_bits = reg_local(std::string(stat_name::intf_mcast_rcvd_bits) + suffix);
        intf_[i].sent_pkts = reg_local(std::string(stat_name::intf_mcast_sent_pkts) + suffix);
        intf_[i].sent_bits = reg_local(std::string(stat_name::intf_mcast_sent_bits) + suffix);
    }
}

void PimSm::dr_array_init() {
    drs_.resize(node_->iface_count());
    for (std::size_t i = 0; i < intf_.size(); ++i) {
        if (!intf_[i].pim_sm_status) continue;
        const auto idx = static_cast<std::int32_t>(i);
        (void)drs_.create(idx, node_->iface_addr(idx).value_or(netaddr::Ipv4Address{}));
    }
}

void PimSm::merge_rp_lists() {
    const SharedRpConfig shared = shared_rp_config();  // a copy: see the declaration
    const AutoRpConfig& ar = node_->setup.pim.auto_rp;
    // A Cisco router always listens for auto-RP entries; otherwise `Discover` decides.
    const bool auto_rp_support = node_->setup.pim.vendor == "Cisco Systems" ? true : ar.discover;
    if (auto_rp_support && shared.auto_rp_agent_found) {
        rp_.add_all(shared.auto_rp);
    } else if (!shared.auto_rp_agent_found && !shared.auto_rp.empty()) {
        node_->log.write(LogKind::PimConfigWarning, now_time(),
                         "auto-RP candidate RPs are configured but no router is a mapping agent");
    }
    if (shared.bootstrap_support && !shared.bootstrap.empty()) {
        rp_.add_all(shared.bootstrap);
    } else if (!shared.bootstrap_support && !shared.bootstrap.empty()) {
        node_->log.write(LogKind::PimConfigWarning, now_time(),
                         "bootstrap candidate RPs are configured but no router is a candidate BSR");
    }
}

// =================================================================================================
// START (spec 15.3)
// =================================================================================================
void PimSm::start_exit() {
    if (woken_by_kernel(*this)) {
        if (intrpt().type == IntrptType::Self && op_intrpt_code().value_or(-1) == kCodeStart) {
            start_fired_ = true;
            started_ = true;
            merge_rp_lists();
            send_hello_msg(kAllInterfaces);
            return;
        }
        return;  // any other kernel interrupt before the start time is ignored
    }
    // Invoked by another process. With an argument memory it is an IGMP notification, which is
    // silently discarded before the start time; without one IP handed over a datagram.
    if (argmem() != nullptr) return;
    if (node_->ptc.child_pkptr.has_value()) {
        packet::Packet dgram = std::move(*node_->ptc.child_pkptr);
        node_->ptc.child_pkptr.reset();
        (void)op_pk_destroy(dgram);
    }
    if (!pkt_destroyed_in_start_logged_) {
        pkt_destroyed_in_start_logged_ = true;
        node_->log.write(LogKind::PimPacketDrop, now_time(),
                         "a datagram arrived before the PIM-SM start time " + std::to_string(start_time_) +
                             " s and was dropped");
    }
}

// =================================================================================================
// event decoding (spec 15.7)
// =================================================================================================
void PimSm::idle_exit() { transition_code_get(); }

void PimSm::transition_code_get() {
    code_ = Code::Invalid;  // deviation 26.4l: never left uninitialised
    dgram_.reset();
    pim_pk_.reset();
    dgram_fields_.reset();
    pkt_recvd_intf_ = kIfaceUndef;

    if (woken_by_kernel(*this)) {
        if (intrpt().type == IntrptType::EndSim) {
            code_ = Code::EndSim;
            return;
        }
        if (intrpt().type != IntrptType::Self) return;
        const int c = op_intrpt_code().value_or(-1);
        if (c == kCodeDataRateTimer) {
            code_ = Code::DataRateTimerExpd;
        } else if (c == kCodeRpfUpdate) {
            code_ = Code::RpfUpdate;
        } else if (c == kCodeSendJoinPrune) {
            code_ = Code::SendJoinPruneMsg;
        } else if (c >= kCodeSendHelloBase) {
            code_ = Code::SendHelloMsg;
            pkt_recvd_intf_ = static_cast<std::int32_t>(c - kCodeSendHelloBase);
        } else if (c >= kCodeDrTimeoutBase) {
            code_ = Code::DrTimeout;
            pkt_recvd_intf_ = static_cast<std::int32_t>(c - kCodeDrTimeoutBase);
        }
        return;
    }

    if (void* am = argmem(); am != nullptr) {
        const auto* arg = static_cast<const PimArg*>(am);
        if (arg->kind == PimArg::Kind::Observer) {
            code_ = Code::FailureRecovery;
            observer_ = arg->observer;
            return;
        }
        if (arg->kind == PimArg::Kind::Notify) {
            notify_ = arg->notify;
            code_ = notify_.type == MemberChange::Plus ? Code::RtePlus : Code::RteMinus;
            return;
        }
        return;
    }

    // IP called us.
    if (!node_->ptc.child_pkptr.has_value()) return;
    dgram_ = std::move(*node_->ptc.child_pkptr);
    node_->ptc.child_pkptr.reset();
    pkt_recvd_intf_ = node_->ptc.major_port;
    dgram_fields_ = ip::dgram_get(*dgram_);
    if (!dgram_fields_) return;
    const std::uint64_t bulk = dgram_->own_size_bits();
    if (dgram_fields_->protocol == ip::proto::pim) {
        pim_pk_ = dgram_->decapsulate();
        if (!pim_pk_.has_value()) return;
        const auto h = pim_header_get(*pim_pk_);
        if (!h) return;
        if (h->type != PimType::Register) {
            write_rate(ctrl_rcvd_bits_, static_cast<double>(bulk));
            write_rate(ctrl_rcvd_pkts_, 1);
            write_rate(g_ctrl_rcvd_bits_, static_cast<double>(bulk));
            write_rate(g_ctrl_rcvd_pkts_, 1);
        } else {
            write_rate(reg_rcvd_bits_, static_cast<double>(bulk));
            write_rate(reg_rcvd_pkts_, 1);
            write_rate(g_reg_rcvd_bits_, static_cast<double>(bulk));
            write_rate(g_reg_rcvd_pkts_, 1);
        }
        switch (h->type) {
            case PimType::Hello: code_ = Code::HelloMsg; break;
            case PimType::JoinPrune: code_ = Code::JoinPruneMsg; break;
            case PimType::Register: code_ = Code::RegisterMsg; break;
            case PimType::RegisterStop: code_ = Code::RegisterStopMsg; break;
            default: code_ = Code::Invalid; break;
        }
        return;
    }
    code_ = Code::DataPkt;
    if (pkt_recvd_intf_ == ip::kIfaceInvalid || pkt_recvd_intf_ == kIfaceUndef) return;  // no statistic
    if (pim_enabled(pkt_recvd_intf_)) {
        write_rate(intf_[static_cast<std::size_t>(pkt_recvd_intf_)].rcvd_pkts, 1);
        write_rate(intf_[static_cast<std::size_t>(pkt_recvd_intf_)].rcvd_bits,
                   static_cast<double>(dgram_->size_bits()));
    }
}

// =================================================================================================
// helpers
// =================================================================================================
bool PimSm::pim_enabled(std::int32_t iface) const {
    if (iface < 0 || static_cast<std::size_t>(iface) >= intf_.size()) return false;
    return intf_[static_cast<std::size_t>(iface)].pim_sm_status;
}

bool PimSm::i_am_rp(netaddr::Ipv4Address rp) const { return !rp.is_unspecified() && node_->is_local_address(rp); }

netaddr::Ipv4Address PimSm::rp_for(netaddr::Ipv4Address grp) {
    const bool first = !rp_.memoised(grp);
    const netaddr::Ipv4Address rp = rp_.rp_for(grp);
    if (first && rp.is_unspecified()) log_rp_unknown(grp);
    return rp;
}

void PimSm::log_rp_unknown(netaddr::Ipv4Address grp) {
    node_->log.accumulate(LogKind::PimProtocolWarning, "no rendezvous point is known for group " + grp.to_string());
}

void PimSm::discard(packet::Packet& pk, DiscardReason reason) {
    node_->count_discard(reason);
    // Dropped multicast datagrams are counted through IP's own handles, and only when the
    // packet's format is `ip_dgram_v4` (spec 20.4).
    if (ip::is_dgram(pk)) {
        write_rate(node_->stats.dropped_pkts, 1);
        write_rate(node_->stats.dropped_bits, static_cast<double>(pk.size_bits()));
    }
    node_->log.write(LogKind::PimPacketDrop, now_time(),
                     "Incomplete (" + std::string(to_string(reason)) + ") at " + node_->setup.node_name);
    (void)op_pk_destroy(pk);
}

void PimSm::trigger_convergence(netaddr::Ipv4Address grp) {
    ++convergence_events_;
    auto it = convg_.find(grp.value());
    if (it == convg_.end()) {
        Convergence c;
        c.index = static_cast<std::int32_t>(convg_.size());
        c.first = now_time();
        c.activity = op_stat_reg(stat_name::pim_router_convg_activity, c.index, OPC_STAT_LOCAL).value_or(Stathandle{});
        c.duration = op_stat_reg(stat_name::pim_router_convg_duration, c.index, OPC_STAT_LOCAL).value_or(Stathandle{});
        it = convg_.emplace(grp.value(), c).first;
    }
    it->second.last = now_time();
    ++it->second.events;
    write_rate(it->second.activity, 1);
}

void PimSm::flush_convergence() {
    for (auto& [group, c] : convg_) {
        (void)group;
        if (c.events == 0) continue;
        (void)op_stat_write(c.duration, (c.last - c.first).seconds());
    }
    if (node_ != nullptr) node_->log.flush(now_time());
}

void PimSm::send_pkt(packet::Packet pim_pk, std::uint64_t bits, std::int32_t ttl, netaddr::Ipv4Address dest,
                     std::int32_t out_intf, std::uint32_t tos, bool register_message) {
    auto dgram = build_pim_dgram(std::move(pim_pk), bits, dest, ttl, tos);
    if (!dgram.has_value()) return;
    if (register_message) {
        write_rate(reg_sent_bits_, static_cast<double>(bits));
        write_rate(reg_sent_pkts_, 1);
        write_rate(g_reg_sent_bits_, static_cast<double>(bits));
        write_rate(g_reg_sent_pkts_, 1);
    } else {
        write_rate(ctrl_sent_bits_, static_cast<double>(bits));
        write_rate(ctrl_sent_pkts_, 1);
        write_rate(g_ctrl_sent_bits_, static_cast<double>(bits));
        write_rate(g_ctrl_sent_pkts_, 1);
    }
    write_intf_sent(out_intf, dgram->size_bits());
    child_send_dgram(*node_, op_pro_id(self()).value_or(kInvalidProId), std::move(*dgram), out_intf);
}

// The reference writes the per-interface sent pair in `ip_pim_sm_ip_process_invoke`
// (`ip/ip_pim_sm.pr.c:3226-3248`), the single funnel that BOTH the control path (`:3176`) and the
// data-forwarding path (`:4444`) schedule. Its only test is `if (interface_to_send != -1)`, with
// the comment "Note that register messages are sent with intf -1" -- there is no `pim_sm_status`
// test, unlike the RECEIVED side (`:3959`), which does have one and which we match. So a
// forwarded data copy is counted on its outgoing interface, and ours counted only control
// messages. Finding G1.
//
// The negative test covers every sentinel at once: kUnicastSend (-1), kLocalGroupIface (-5, which
// the forward loop already skips, matching `:4432`) and kIfaceUndef (-50).
void PimSm::write_intf_sent(std::int32_t out_intf, std::uint64_t bits) {
    if (out_intf < 0 || static_cast<std::size_t>(out_intf) >= intf_.size()) return;
    write_rate(intf_[static_cast<std::size_t>(out_intf)].sent_pkts, 1);
    write_rate(intf_[static_cast<std::size_t>(out_intf)].sent_bits, static_cast<double>(bits));
}

// =================================================================================================
// hello, neighbours, DR (spec 16)
// =================================================================================================
void PimSm::send_hello_msg(std::int32_t arg) {
    if (failed_) return;
    std::int32_t first = 0;
    std::int32_t last = static_cast<std::int32_t>(intf_.size()) - 1;
    if (arg == kComputeInterface) {
        const int c = op_intrpt_code().value_or(kCodeSendHelloBase);
        first = static_cast<std::int32_t>(c - kCodeSendHelloBase);
        last = first;
    } else if (arg != kAllInterfaces) {
        first = arg;
        last = arg;
    }
    for (std::int32_t i = first; i <= last; ++i) {
        if (!pim_enabled(i)) continue;
        const ip::Iface* f = node_->iface(i);
        if (f == nullptr || f->is_loopback()) continue;  // loopbacks are skipped (spec 16.1)
        auto pk = op_pk_create_fmt(fmt_name::pim_sm);
        if (!pk) continue;
        PimHeader h;
        h.type = PimType::Hello;
        (void)pim_header_set(*pk, h);
        HelloBody body;
        body.option_type = 1;
        body.option_len = 2;
        body.option_value = intf_[static_cast<std::size_t>(i)].hello_holdtime;
        (void)pim_body_set(*pk, node_->module, body);
        ++hellos_sent_;
        send_pkt(std::move(*pk), kPimHeaderBits + kHelloBodyBits, kPimControlTtl, kAllPimRouters, i, kPimTos, false);
        if (!is_infinite(intf_[static_cast<std::size_t>(i)].hello_holdtime)) {
            const auto ev =
                op_intrpt_schedule_self(now_sec() + intf_[static_cast<std::size_t>(i)].hello_period, send_hello_code(i));
            if (ev) intf_[static_cast<std::size_t>(i)].hello_ev = *ev;
        }
    }
}

void PimSm::hello_msg() {
    if (!pim_pk_.has_value() || !dgram_fields_.has_value()) return;
    if (!pim_enabled(pkt_recvd_intf_)) {
        node_->log.write(LogKind::PimProtocolWarning, now_time(),
                         "a hello arrived on interface " + std::to_string(pkt_recvd_intf_) +
                             " where PIM-SM is not enabled");
        (void)op_pk_destroy(*pim_pk_);
        pim_pk_.reset();
        if (dgram_.has_value()) (void)op_pk_destroy(*dgram_);
        dgram_.reset();
        return;
    }
    const netaddr::Ipv4Address nbr = dgram_fields_->src;
    DrEntry* dr = drs_.at(pkt_recvd_intf_);
    if (dr == nullptr) {
        node_->log.write(LogKind::PimInternalError, now_time(),
                         "no DR information found for interface " + std::to_string(pkt_recvd_intf_));
        (void)op_sim_end("ip_pim_sm: no DR information found", node_->setup.node_name);
        return;
    }
    // The reference model reads the holdtime option straight out of the body with no fallback,
    // so a Hello without one is an internal error, not a message with a default holdtime
    // (correction 29.12). Guessing a holdtime here is what hid the shared-body defect.
    const auto body = pim_body_get(*pim_pk_);
    const auto* hello = body != nullptr ? std::get_if<HelloBody>(body.get()) : nullptr;
    if (hello == nullptr) {
        node_->log.write(LogKind::PimInternalError, now_time(),
                         "a PIM Hello arrived on interface " + std::to_string(pkt_recvd_intf_) +
                             " with no holdtime option: the message body is missing");
        (void)op_pk_destroy(*pim_pk_);
        pim_pk_.reset();
        if (dgram_.has_value()) (void)op_pk_destroy(*dgram_);
        dgram_.reset();
        return;
    }
    // The option value is a double carrying seconds; the receiver reads it into an int.
    double holdtime = static_cast<double>(static_cast<std::int32_t>(hello->option_value));
    if (is_infinite(hello->option_value)) holdtime = kInfiniteHoldtime;
    if (NbrEntry* e = nbrs_.find(nbr); e != nullptr) {
        e->last_update_time = now_time();
        e->hold_time = holdtime;
        if (e->dr_flag) {
            if (dr->timeout.valid()) (void)op_ev_cancel_if_pending(dr->timeout);
            if (!is_infinite(holdtime)) {
                const auto ev = op_intrpt_schedule_self(e->expire_time(), dr_timeout_code(pkt_recvd_intf_));
                if (ev) dr->timeout = *ev;
            }
        }
        // A refresh never re-runs the election (spec 16.2).
    } else {
        (void)nbrs_.add(nbr, pkt_recvd_intf_, holdtime);
        (void)perform_dr_election(nbrs_, drs_, pkt_recvd_intf_,
                                  node_->iface_addr(pkt_recvd_intf_).value_or(netaddr::Ipv4Address{}), false);
    }
    (void)op_pk_destroy(*pim_pk_);
    pim_pk_.reset();
    if (dgram_.has_value()) (void)op_pk_destroy(*dgram_);
    dgram_.reset();
}

void PimSm::dr_timeout() {
    (void)perform_dr_election(nbrs_, drs_, pkt_recvd_intf_,
                              node_->iface_addr(pkt_recvd_intf_).value_or(netaddr::Ipv4Address{}), true);
}

// =================================================================================================
// membership notifications (spec 18.1, 18.2)
// =================================================================================================
void PimSm::rte_plus() {
    const netaddr::Ipv4Address grp = notify_.grp_addr;
    const std::int32_t iface = notify_.intf_num;
    if (iface != kLocalGroupIface && !pim_enabled(iface)) {
        node_->log.write(LogKind::PimProtocolWarning, now_time(),
                         "an IGMP join for group " + grp.to_string() + " on interface " + std::to_string(iface) +
                             " was refused: PIM-SM is not enabled there");
        return;
    }
    if (iface != kLocalGroupIface) {
        const DrEntry* dr = drs_.at(iface);
        if (dr == nullptr) {
            node_->log.write(LogKind::PimInternalError, now_time(),
                             "no DR information found for interface " + std::to_string(iface));
            (void)op_sim_end("ip_pim_sm: no DR information found", node_->setup.node_name);
            return;
        }
        if (!dr->i_am_dr_flag) return;  // the notification is ignored entirely
    }
    const netaddr::Ipv4Address rp = rp_for(grp);
    if (rp.is_unspecified()) return;
    RteEntry* st = routes_.exact(grp, rp, true);
    bool send_jp = false;
    if (st == nullptr) {
        RteEntry fresh;
        fresh.src_addr = rp;
        fresh.grp_addr = grp;
        fresh.wc_flag = true;
        fresh.rpt_flag = true;
        st = &routes_.add(std::move(fresh), true);
        send_jp = true;
    }
    // Deviation 26.4a: the interface's own primary address, which is clearly what was intended.
    const netaddr::Ipv4Address intf_addr =
        iface == kLocalGroupIface ? netaddr::Ipv4Address{} : node_->iface_addr(iface).value_or(netaddr::Ipv4Address{});
    // The guard's intent is "do not add the incoming interface to the oif list"; it only has a
    // meaning for a real interface, so a statically configured membership always adds its
    // local-delivery oif (part of deviation 26.4a).
    if (iface == kLocalGroupIface || st->in_intf_addr != intf_addr)
        (void)oif_add(routes_, *st, iface, intf_addr, kInfiniteHoldtime, true);
    all_spt_entries_oif_add(*st, iface, intf_addr, kInfiniteHoldtime, true, nullptr);
    if (send_jp) send_join_prune_msg(*st, true);
}

void PimSm::rte_minus() {
    const netaddr::Ipv4Address grp = notify_.grp_addr;
    const std::int32_t iface = notify_.intf_num;
    // Deviation 26.4i: OPNET would index the DR array with -5 here.
    if (iface == kLocalGroupIface) return;
    if (!pim_enabled(iface)) return;  // no second log entry
    const DrEntry* dr = drs_.at(iface);
    if (dr == nullptr) {
        node_->log.write(LogKind::PimInternalError, now_time(),
                         "no DR information found for interface " + std::to_string(iface));
        (void)op_sim_end("ip_pim_sm: no DR information found", node_->setup.node_name);
        return;
    }
    if (!dr->i_am_dr_flag) return;
    const netaddr::Ipv4Address rp = rp_for(grp);
    if (rp.is_unspecified()) return;
    RteEntry* st = routes_.exact(grp, rp, true);
    if (st == nullptr) return;
    (void)oif_remove(routes_, *st, iface, true);
    all_spt_entries_oif_remove(grp, iface, true);
    if (st->oifs.empty()) {
        send_join_prune_msg(*st, false);  // a (*,G) Prune towards the RP
        (void)routes_.remove(grp, rp, true);
        return;
    }
    // The per-source SPT bookkeeping is re-evaluated from scratch; the counters stay.
    if (st->pkt_counts_created) {
        for (PktCount& c : st->pkt_counts) c.spt_entry_exists = false;
    }
}

// =================================================================================================
// oif propagation across the (S,G) entries of a group (spec 18.3)
// =================================================================================================
bool PimSm::compare_with_wc_entry_and_remove_similar_rpt(RteEntry*& e) {
    const netaddr::Ipv4Address rp = rp_for(e->grp_addr);
    if (rp.is_unspecified()) return false;
    RteEntry* st = routes_.exact(e->grp_addr, rp, true);
    if (st == nullptr) return false;
    if (!oif_sets_equal(*e, *st)) return false;
    (void)routes_.remove_id(e->id);
    e = st;
    return true;
}

void PimSm::all_spt_entries_oif_add(RteEntry& st, std::int32_t iface, netaddr::Ipv4Address addr, double hold_time,
                                    bool local, const std::vector<JoinPruneSource>* prune_srcs) {
    for (std::ptrdiff_t i = 0; i < static_cast<std::ptrdiff_t>(routes_.size()); ++i) {
        RteEntry* e = &routes_.at(static_cast<std::size_t>(i));
        if (e->wc_flag) break;  // the (S,G) block ends here
        if (e->grp_addr != st.grp_addr) continue;
        // The three conditions: honour the prune list of the same message, do not add the
        // interface the source is on, and do not add the iif.
        if (source_in_prune_list(e->src_addr, prune_srcs)) continue;
        if (const auto attached = node_->directly_attached(e->src_addr); attached && *attached == iface) continue;
        if (e->in_intf_addr == addr) continue;
        const bool send_jp = e->oifs.empty();
        (void)oif_add(routes_, *e, iface, addr, hold_time, local);
        if (e->rpt_flag) {
            RteEntry* p = e;
            if (compare_with_wc_entry_and_remove_similar_rpt(p)) {
                e = p;
                --i;
            }
        }
        if (!send_jp) continue;
        if (e->rpt_flag) {
            send_join_prune_msg(st, false);
        } else {
            send_join_prune_msg(*e, false);
        }
    }
}

void PimSm::all_spt_entries_oif_remove(netaddr::Ipv4Address grp, std::int32_t iface, bool local) {
    for (std::ptrdiff_t i = 0; i < static_cast<std::ptrdiff_t>(routes_.size()); ++i) {
        RteEntry* e = &routes_.at(static_cast<std::size_t>(i));
        if (e->wc_flag) break;
        if (e->grp_addr != grp) continue;
        (void)oif_remove(routes_, *e, iface, local);
        if (e->rpt_flag) {
            RteEntry* p = e;
            if (compare_with_wc_entry_and_remove_similar_rpt(p)) {
                --i;
                continue;
            }
        }
        if (!e->oifs.empty()) continue;
        send_join_prune_msg(*e, false);  // a Prune
        // An SG-RPT entry is NEVER deleted here: it carries the (S,G)RPT prune state.
        if (e->rpt_flag) continue;
        (void)routes_.remove_at(static_cast<std::size_t>(i));  // the index is in hand
        if (routes_.size() == 0) break;
        --i;
    }
}

// =================================================================================================
// receiving a Join/Prune (spec 18.4)
// =================================================================================================
void PimSm::join_prune_msg() {
    const auto cleanup = [this] {
        if (pim_pk_.has_value()) {
            (void)op_pk_destroy(*pim_pk_);
            pim_pk_.reset();
        }
        if (dgram_.has_value()) {
            (void)op_pk_destroy(*dgram_);
            dgram_.reset();
        }
    };
    if (!pim_pk_.has_value() || !dgram_fields_.has_value()) {
        cleanup();
        return;
    }
    if (!pim_enabled(pkt_recvd_intf_)) {
        cleanup();  // silently, no log entry
        return;
    }
    const auto body = pim_body_get(*pim_pk_);
    const auto* m = body != nullptr ? std::get_if<JoinPruneBody>(body.get()) : nullptr;
    if (m == nullptr) {
        // Not a silent drop: a Join/Prune always carries a body, so a missing one is an internal
        // error. Swallowing it is what hid the shared-body defect (correction 29.12).
        node_->log.write(LogKind::PimInternalError, now_time(),
                         "a PIM Join/Prune arrived on interface " + std::to_string(pkt_recvd_intf_) +
                             " with no message body");
        cleanup();
        return;
    }
    // Processed only if the upstream neighbour address is one of this router's own.
    if (!node_->is_local_address(m->upstream_neighbor_addr)) {
        cleanup();
        return;
    }
    const netaddr::Ipv4Address upstream = dgram_fields_->src;  // the downstream router
    const JoinPruneBody msg = *m;                              // a copy: the packet is freed below

    for (const JoinPruneGroup& g : msg.groups) {
        // ---- the JOIN list ------------------------------------------------------------------
        for (const JoinPruneSource& s : g.join) {
            RteEntry* e = routes_.exact(g.grp_addr, s.src_addr, s.wc_bit);
            bool send_jp = false;
            if (s.wc_bit && s.rpt_bit) {
                if (e == nullptr) {
                    RteEntry fresh;
                    fresh.src_addr = s.src_addr;
                    fresh.grp_addr = g.grp_addr;
                    fresh.wc_flag = true;
                    fresh.rpt_flag = true;
                    e = &routes_.add(std::move(fresh), true);
                    send_jp = true;
                }
                if (e->in_intf_addr != upstream)
                    (void)oif_add(routes_, *e, pkt_recvd_intf_, upstream, msg.hold_time, false);
                all_spt_entries_oif_add(*e, pkt_recvd_intf_, upstream, msg.hold_time, false, &g.prune);
            } else if (!s.wc_bit && !s.rpt_bit) {
                if (e == nullptr) {
                    const netaddr::Ipv4Address rp = rp_for(g.grp_addr);
                    RteEntry* st = rp.is_unspecified() ? nullptr : routes_.exact(g.grp_addr, rp, true);
                    RteEntry fresh;
                    fresh.src_addr = s.src_addr;
                    fresh.grp_addr = g.grp_addr;
                    e = &routes_.add(std::move(fresh), false);
                    // After the add: the inherited records get their own expiry events, which
                    // are keyed by the entry's id (deviation 26.4b, correction 29.14).
                    if (st != nullptr) oif_list_copy(routes_, *st, *e);
                    send_jp = true;
                } else if (e->rpt_flag) {
                    e->rpt_flag = false;
                    send_jp = true;
                }
                if (upstream != e->in_intf_addr)
                    (void)oif_add(routes_, *e, pkt_recvd_intf_, upstream, msg.hold_time, false);
            } else {
                continue;  // the two half-set bit combinations are ignored entirely
            }
            if (send_jp && e != nullptr) send_join_prune_msg(*e, true);
        }
        // ---- the PRUNE list -----------------------------------------------------------------
        for (const JoinPruneSource& s : g.prune) {
            RteEntry* e = routes_.exact(g.grp_addr, s.src_addr, s.wc_bit);
            if (!s.wc_bit && s.rpt_bit && e == nullptr) {
                // An (S,G)RPT Prune with no state creates the carrier entry.
                const netaddr::Ipv4Address rp = rp_for(g.grp_addr);
                RteEntry* st = rp.is_unspecified() ? nullptr : routes_.exact(g.grp_addr, rp, true);
                if (st != nullptr) {
                    RteEntry fresh;
                    fresh.src_addr = s.src_addr;
                    fresh.grp_addr = g.grp_addr;
                    fresh.rpt_flag = true;
                    fresh.in_intf = st->in_intf;
                    fresh.in_intf_addr = st->in_intf_addr;
                    e = &routes_.add(std::move(fresh), false);
                    oif_list_copy(routes_, *st, *e);
                }
            }
            if (e == nullptr) continue;
            if (e->oifs.empty()) {
                // Only possible for an SG-RPT entry: no Prune is propagated.
                if (!s.wc_bit && s.rpt_bit) reset_data_timer(*e);
                continue;
            }
            (void)oif_remove(routes_, *e, pkt_recvd_intf_, false);
            if (s.wc_bit && s.rpt_bit) all_spt_entries_oif_remove(g.grp_addr, pkt_recvd_intf_, false);
            if (e->oifs.empty()) {
                send_join_prune_msg(*e, false);  // a Prune upstream
                if (!s.wc_bit && s.rpt_bit && !e->wc_flag && !e->rpt_flag) {
                    e->rpt_flag = true;  // the entry becomes SG-RPT
                    e->spt_flag = false;
                }
                const bool now_sg_rpt = !e->wc_flag && e->rpt_flag;
                if (!now_sg_rpt) {
                    (void)routes_.remove_id(e->id);
                    continue;
                }
            }
            if (!s.wc_bit && s.rpt_bit) reset_data_timer(*e);
        }
    }
    cleanup();
}

// =================================================================================================
// deciding and sending a Join/Prune (spec 18.5, 18.6)
// =================================================================================================
void PimSm::rpf_intf_calc(RteEntry& e, bool set_iif_info, netaddr::Ipv4Address dest, netaddr::Ipv4Address& next_hop,
                          std::int32_t& next_hop_intf) {
    if (e.src_addr != dest || set_iif_info) {
        const auto nh = node_->unicast_next_hop(dest);
        if (!nh) {
            node_->log.accumulate(LogKind::PimProtocolWarning, "no unicast route to " + dest.to_string());
            next_hop = netaddr::Ipv4Address{};
            next_hop_intf = kIfaceUndef;
        } else {
            next_hop = nh->addr;
            next_hop_intf = nh->iface;
            if (!pim_enabled(next_hop_intf)) {
                next_hop = netaddr::Ipv4Address{};
                next_hop_intf = kIfaceUndef;
            }
        }
        if (set_iif_info) {
            e.in_intf_addr = next_hop;
            e.in_intf = next_hop_intf;
        }
        return;
    }
    next_hop = e.in_intf_addr;
    next_hop_intf = e.in_intf;
}

JoinPruneDecision PimSm::determine_join_prune_parameters(RteEntry& e, bool set_iif_info) {
    JoinPruneDecision out;
    const EntryType type = classify(e);
    const std::size_t oif_size = e.oifs.size();
    const netaddr::Ipv4Address rp = rp_for(e.grp_addr);
    if (rp.is_unspecified()) return out;  // send? = false
    const bool mine = i_am_rp(rp);
    switch (type) {
        case EntryType::SharedTree: {
            if (mine) return out;
            out.wc = true;
            out.rpt = true;
            out.join = oif_size > 0;
            rpf_intf_calc(e, set_iif_info, e.src_addr, out.next_hop, out.next_hop_intf);
            out.send = true;
            return out;
        }
        case EntryType::SgRpt: {
            if (mine) return out;
            out.wc = false;
            out.rpt = true;
            if (oif_size > 0) return out;  // nothing to say
            out.join = false;              // it is an (S,G)RPT Prune
            rpf_intf_calc(e, set_iif_info, rp, out.next_hop, out.next_hop_intf);
            out.send = true;
            return out;
        }
        case EntryType::SgSpt: {
            if (const auto attached = node_->directly_attached(e.src_addr); attached) {
                RteEntry* st = routes_.exact(e.grp_addr, rp, true);
                if (st == nullptr || mine) {
                    if (set_iif_info) {
                        e.in_intf = *attached;
                        e.in_intf_addr = e.src_addr;
                    }
                    return out;
                }
                // A (*,G) exists and I am not the RP: send an (S,G)RPT Prune towards the RP.
                out.wc = false;
                out.rpt = true;
                out.join = false;
                rpf_intf_calc(e, set_iif_info, rp, out.next_hop, out.next_hop_intf);
                out.send = true;
                return out;
            }
            out.wc = false;
            out.rpt = false;
            out.join = oif_size > 0;
            rpf_intf_calc(e, set_iif_info, e.src_addr, out.next_hop, out.next_hop_intf);
            if (out.join && !mine) {
                netaddr::Ipv4Address rp_hop{};
                std::int32_t rp_intf = kIfaceUndef;
                rpf_intf_calc(e, set_iif_info, rp, rp_hop, rp_intf);
                if (rp_hop != out.next_hop) out.also_rpt_prune = true;
            }
            out.send = true;
            return out;
        }
        case EntryType::Sg: {
            if (const auto attached = node_->directly_attached(e.src_addr); attached) {
                if (set_iif_info) {
                    e.in_intf = *attached;
                    e.in_intf_addr = e.src_addr;
                }
                return out;
            }
            out.wc = false;
            out.rpt = false;
            out.join = oif_size > 0;
            rpf_intf_calc(e, set_iif_info, e.src_addr, out.next_hop, out.next_hop_intf);
            out.send = true;
            return out;
        }
        case EntryType::Invalid: break;
    }
    node_->log.write(LogKind::PimInternalError, now_time(), "a route entry's flag combination does not classify");
    (void)op_sim_end("ip_pim_sm: a route entry's flag combination does not classify", node_->setup.node_name);
    return out;
}

void PimSm::send_join_prune_msg(RteEntry& e, bool set_iif_info) {
    if (failed_) return;
    const JoinPruneDecision dec = determine_join_prune_parameters(e, set_iif_info);
    if (!dec.send) return;
    if (dec.next_hop.is_unspecified()) return;
    JoinPruneBody m;
    m.upstream_neighbor_addr = dec.next_hop;
    m.upstream_neighbor_intf = dec.next_hop_intf;
    m.hold_time = timer_info_.join_prune_holdtime;
    JoinPruneGroup g;
    g.grp_addr = e.grp_addr;
    const JoinPruneSource s{e.src_addr, dec.wc, dec.rpt};
    if (dec.join) {
        g.join.push_back(s);
    } else {
        g.prune.push_back(s);
    }
    m.groups.push_back(std::move(g));
    create_and_send_join_prune_msg(std::move(m), dec.next_hop_intf);
}

void PimSm::send_periodic_join_prune_msg() {
    if (failed_) return;
    struct Pending {
        JoinPruneBody body;
        std::int32_t iface = kIfaceUndef;
    };
    std::vector<Pending> pending;
    // The route table's order -- (S,G) first, then (*,G) -- is visible on the wire (spec 18.6).
    for (std::size_t i = 0; i < routes_.size(); ++i) {
        RteEntry& e = routes_.at(i);
        JoinPruneDecision dec = determine_join_prune_parameters(e, false);
        if (!dec.send) continue;
        const int iterations = dec.also_rpt_prune ? 2 : 1;
        for (int k = 0; k < iterations; ++k) {
            if (k == 1) {
                dec.wc = false;
                dec.rpt = true;
                dec.join = false;
                const netaddr::Ipv4Address rp = rp_for(e.grp_addr);
                if (rp.is_unspecified()) break;
                rpf_intf_calc(e, false, rp, dec.next_hop, dec.next_hop_intf);
            }
            if (dec.next_hop.is_unspecified()) continue;
            Pending* slot = nullptr;
            for (Pending& p : pending)
                if (p.body.upstream_neighbor_addr == dec.next_hop) slot = &p;
            if (slot == nullptr) {
                Pending fresh;
                fresh.body.upstream_neighbor_addr = dec.next_hop;
                fresh.body.upstream_neighbor_intf = dec.next_hop_intf;
                fresh.body.hold_time = timer_info_.join_prune_holdtime;
                fresh.iface = dec.next_hop_intf;
                pending.push_back(std::move(fresh));
                slot = &pending.back();
            }
            JoinPruneGroup* grp = nullptr;
            for (JoinPruneGroup& cand : slot->body.groups)
                if (cand.grp_addr == e.grp_addr) grp = &cand;
            if (grp == nullptr) {
                JoinPruneGroup fresh;
                fresh.grp_addr = e.grp_addr;
                slot->body.groups.push_back(std::move(fresh));
                grp = &slot->body.groups.back();
            }
            const JoinPruneSource s{e.src_addr, dec.wc, dec.rpt};
            if (dec.join) {
                grp->join.push_back(s);
            } else {
                grp->prune.push_back(s);
            }
        }
    }
    for (Pending& p : pending) create_and_send_join_prune_msg(std::move(p.body), p.iface);
    (void)op_intrpt_schedule_self(now_sec() + timer_info_.join_prune_period, kCodeSendJoinPrune);
}

void PimSm::create_and_send_join_prune_msg(JoinPruneBody body, std::int32_t iface) {
    auto pk = op_pk_create_fmt(fmt_name::pim_sm);
    if (!pk) return;
    PimHeader h;
    h.type = PimType::JoinPrune;
    (void)pim_header_set(*pk, h);
    const std::uint64_t bits = join_prune_bits(body);
    // The trace deep-copies the group list, so it is built only when it was asked for
    // (`McastSetup::trace_sends`); `join_prunes_sent_` counts unconditionally.
    if (node_->setup.trace_sends) {
        SentJoinPrune rec;
        rec.time = now_time();
        rec.iface = iface;
        rec.upstream = body.upstream_neighbor_addr;
        rec.hold_time = body.hold_time;
        rec.bits = bits;
        rec.groups = body.groups;
        sent_jp_.push_back(std::move(rec));
    }
    (void)pim_body_set(*pk, node_->module, std::move(body));
    ++join_prunes_sent_;
    send_pkt(std::move(*pk), bits, kPimControlTtl, kAllPimRouters, iface, kPimTos, false);
}

// =================================================================================================
// oif expiry and the (S,G) data timeout (spec 18.7)
// =================================================================================================
void PimSm::schedule_oif_timeout(RteEntry& e, OifEntry& o) {
    cancel_oif_timeout(o);
    const RteId id = e.id;
    const std::int32_t iface = o.out_intf;
    const auto ev = op_intrpt_schedule_call(o.expire_time(), iface,
                                            [this, id, iface](void*) { oif_entry_expire(id, iface); }, nullptr);
    if (ev) o.timeout = *ev;
}

void PimSm::cancel_oif_timeout(OifEntry& o) {
    if (!o.timeout.valid()) return;
    (void)op_ev_cancel_if_pending(o.timeout);
    o.timeout = Evhandle{};
}

void PimSm::oif_entry_expire(RteId entry, std::int32_t iface) {
    RteEntry* e = routes_.by_id(entry);
    if (e == nullptr) return;
    (void)oif_remove(routes_, *e, iface, false);
    trigger_convergence(e->grp_addr);
    // No Prune is sent here, unlike every other path that empties an oif list (spec 18.7).
    if (e->oifs.empty()) (void)routes_.remove_id(entry);
}

void PimSm::reset_data_timer(RteEntry& e) {
    if (is_infinite(timer_info_.data_timeout)) return;
    if (e.data_timeout.valid()) (void)op_ev_cancel_if_pending(e.data_timeout);
    const RteId id = e.id;
    const auto ev = op_intrpt_schedule_call(now_sec() + timer_info_.data_timeout, kProcedureCode,
                                            [this, id](void*) { data_timeout(id); }, nullptr);
    if (ev) e.data_timeout = *ev;
}

void PimSm::data_timeout(RteId entry) {
    RteEntry* e = routes_.by_id(entry);
    if (e == nullptr) return;
    const netaddr::Ipv4Address grp = e->grp_addr;
    const netaddr::Ipv4Address src = e->src_addr;
    const bool wc = e->wc_flag;
    const netaddr::Ipv4Address rp = rp_.rp_for(grp);
    if (!rp.is_unspecified()) {
        if (RteEntry* st = routes_.exact(grp, rp, true); st != nullptr) (void)st->remove_count(src);
    }
    (void)routes_.remove(grp, src, wc);  // no Prune is sent
}

// =================================================================================================
// data forwarding (spec 19.1 - 19.4)
// =================================================================================================
void PimSm::data_pkt() {
    if (!dgram_.has_value() || !dgram_fields_.has_value()) {
        if (dgram_.has_value()) {
            (void)op_pk_destroy(*dgram_);
            dgram_.reset();
        }
        return;
    }
    packet::Packet pk = std::move(*dgram_);
    dgram_.reset();
    const netaddr::Ipv4Address src = dgram_fields_->src;
    const netaddr::Ipv4Address grp = dgram_fields_->dest;
    const std::int32_t iif = pkt_recvd_intf_;
    const bool local_source = iif == ip::kIfaceInvalid || iif == kIfaceUndef;

    if (!local_source && !pim_enabled(iif)) {
        node_->log.write(LogKind::PimProtocolWarning, now_time(),
                         "cannot forward a multicast packet arriving on interface " + std::to_string(iif));
        discard(pk, DiscardReason::IncomingInterfaceNoPimSm);
        return;
    }

    const auto attached = node_->directly_attached(src);
    const bool first_hop = local_source || (attached && *attached == iif);
    if (!first_hop) {
        // ---- the transit-router half (spec 19.3) --------------------------------------------
        RteEntry* e = routes_.forward(grp, src, iif);
        if (e == nullptr) {
            discard(pk, DiscardReason::NoMulticastRoute);
            return;
        }
        const bool plain_sg = !e->wc_flag && !e->spt_flag && !e->rpt_flag;
        netaddr::Ipv4Address rp{};
        if (plain_sg) {
            rp = rp_for(grp);
            if (rp.is_unspecified()) {
                // Deviation 26.4h: return BEFORE forwarding, instead of discarding a datagram
                // that has already been forwarded and freed.
                discard(pk, DiscardReason::NoRendezvousPoint);
                return;
            }
        }
        const RteId id = e->id;
        mcast_pkt_forward(*e, std::move(pk), src);
        if (!plain_sg) return;
        RteEntry* again = routes_.by_id(id);
        if (again == nullptr) return;
        RteEntry* st = routes_.exact(grp, rp, true);
        if (st == nullptr || st->in_intf_addr == again->in_intf_addr) return;
        again->spt_flag = true;
        trigger_convergence(grp);
        RteEntry temp;
        temp.src_addr = src;
        temp.grp_addr = grp;
        temp.rpt_flag = true;
        temp.in_intf = st->in_intf;
        temp.in_intf_addr = st->in_intf_addr;
        send_join_prune_msg(temp, false);  // an (S,G)RPT Prune; the entry is never added
        return;
    }

    // ---- the first-hop-router half (spec 19.2) ---------------------------------------------
    const netaddr::Ipv4Address rp = rp_for(grp);
    if (rp.is_unspecified()) {
        discard(pk, DiscardReason::NoRendezvousPoint);
        return;
    }
    if (local_source) {
        if (RteEntry* st = routes_.exact(grp, rp, true); st != nullptr && st->find_oif(kLocalGroupIface) != nullptr) {
            node_->log.write(LogKind::PimProtocolWarning, now_time(),
                             "a multicast source may not listen to its own group " + grp.to_string());
            discard(pk, DiscardReason::SelfTerminatingDemand);
            return;
        }
    } else {
        const DrEntry* dr = drs_.at(*attached);
        if (dr == nullptr) {
            node_->log.write(LogKind::PimInternalError, now_time(),
                             "no DR information found for interface " + std::to_string(*attached));
            (void)op_sim_end("ip_pim_sm: no DR information found", node_->setup.node_name);
            (void)op_pk_destroy(pk);
            return;
        }
        if (!dr->i_am_dr_flag) {
            discard(pk, DiscardReason::NotTheDr);
            return;
        }
    }
    const bool mine = i_am_rp(rp);

    RteEntry* e = routes_.exact(grp, src, false);
    if (e != nullptr && !e->wc_flag) {
        if (!e->rpt_flag && e->in_intf == iif) {
            // An SG or SG-SPT entry whose RPF check passes.
            const RteId id = e->id;
            const bool was_spt = e->spt_flag;
            std::optional<packet::Packet> copy;
            if (!mine) copy = op_pk_copy(pk).value_or(packet::Packet{});
            if (mine) {
                mcast_pkt_forward(*e, std::move(pk), src);
                pk = packet::Packet{};
            } else if (copy.has_value() && copy->valid()) {
                mcast_pkt_forward(*e, std::move(*copy), src);
            }
            RteEntry* again = routes_.by_id(id);
            if (!was_spt && again != nullptr) {
                RteEntry* st = routes_.exact(grp, rp, true);
                if (st != nullptr && st->in_intf_addr != again->in_intf_addr) {
                    again->spt_flag = true;
                    trigger_convergence(grp);
                    RteEntry temp;
                    temp.src_addr = src;
                    temp.grp_addr = grp;
                    temp.rpt_flag = true;
                    temp.in_intf = st->in_intf;
                    temp.in_intf_addr = st->in_intf_addr;
                    send_join_prune_msg(temp, false);
                }
            }
            RteEntry* final_e = routes_.by_id(id);
            if (final_e != nullptr && final_e->send_register_msgs) {
                if (!mine && pk.valid()) {
                    send_register_msg(rp, pk);
                    pk = packet::Packet{};
                }
            } else if (!mine && pk.valid()) {
                // The first-hop router drops data it cannot register.
                (void)op_pk_destroy(pk);
                pk = packet::Packet{};
            }
            if (pk.valid()) (void)op_pk_destroy(pk);
            return;
        }
        if (e->rpt_flag) {
            // An SG-RPT entry: forwarded only at the RP.
            if (mine) {
                mcast_pkt_forward(*e, std::move(pk), src);
                return;
            }
            if (e->send_register_msgs) {
                send_register_msg(rp, pk);
                return;
            }
            (void)op_pk_destroy(pk);
            return;
        }
        (void)op_pk_destroy(pk);
        return;
    }

    // No (S,G) entry: create one.
    RteEntry* st = routes_.exact(grp, rp, true);
    RteEntry fresh;
    fresh.src_addr = src;
    fresh.grp_addr = grp;
    fresh.in_intf_addr = src;  // the SOURCE address, not a next hop
    fresh.in_intf = local_source ? kIfaceUndef : iif;
    if (st == nullptr) fresh.spt_flag = true;
    RteEntry& added = routes_.add(std::move(fresh), false);
    if (st != nullptr) {
        oif_list_copy(routes_, *st, added);  // deep copy (deviation 26.4b, correction 29.14)
        (void)oif_remove(routes_, added, iif, true);
    }
    if (mine) {
        if (st != nullptr) {
            if (!node_->is_local_address(src)) {
                mcast_pkt_forward(*st, std::move(pk), src);
                return;
            }
            (void)op_pk_destroy(pk);
            return;
        }
        node_->log.write(LogKind::PimPacketDrop, now_time(),
                         "no multicast route for group " + grp.to_string() + " at the RP");
        discard(pk, DiscardReason::NoHostJoinedGroup);
        return;
    }
    if (added.send_register_msgs) {
        send_register_msg(rp, pk);
        return;
    }
    (void)op_pk_destroy(pk);
}

void PimSm::mcast_pkt_forward(RteEntry& e, packet::Packet pk, netaddr::Ipv4Address src) {
    const netaddr::Ipv4Address rp = rp_for(e.grp_addr);
    if (rp.is_unspecified()) {
        discard(pk, DiscardReason::NoRendezvousPoint);
        return;
    }
    RteEntry* st = routes_.exact(e.grp_addr, rp, true);
    enum class Count : std::uint8_t { Required, NotRequired, Done };
    Count status = Count::Required;
    if (st == nullptr) status = Count::NotRequired;
    if (!e.rpt_flag && !e.wc_flag) status = Count::NotRequired;  // a pure (S,G) never counts
    // With no data-rate timer nothing would ever read the counters (correction 29.15).
    if (data_rate_disabled_) status = Count::NotRequired;
    if (!e.wc_flag) reset_data_timer(e);
    const bool mine = i_am_rp(rp);
    const std::uint64_t bits = pk.size_bits();
    ++data_forwarded_;
    const RteId id = e.id;
    const ProId me = op_pro_id(self()).value_or(kInvalidProId);
    // A snapshot of the oif list: `spt_setup` may insert entries, and the copies must go out in
    // oif-list order (spec 19.4 fact 4).
    std::vector<std::pair<std::int32_t, bool>> oifs;
    oifs.reserve(e.oifs.size());
    for (const OifEntry& o : e.oifs) oifs.emplace_back(o.out_intf, o.local_entry);
    for (const auto& [out_intf, local_entry] : oifs) {
        if (status == Count::Required && (local_entry || mine)) {
            if (source_threshold_ == kSwitchAfterFirstPacket || interval_ == kSwitchAfterFirstPacket) {
                RteEntry* target = routes_.by_id(id);
                if (target != nullptr) spt_setup(*target, src);
                status = Count::Done;
            } else {
                RteEntry* counter_entry = st;
                if (counter_entry != nullptr) {
                    PktCount& c = counter_entry->count_for(src);
                    c.byte_count += bits;
                    status = Count::Done;
                    if (!data_rate_timer_flag_ && !data_rate_disabled_) {
                        data_rate_timer_flag_ = true;
                        (void)op_intrpt_schedule_self(now_sec() + interval_, kCodeDataRateTimer);
                    }
                }
            }
        }
        if (out_intf == kLocalGroupIface) continue;  // a statically configured local membership
        auto copy = op_pk_copy(pk);
        if (!copy) continue;
        ++data_copies_;
        // Read the size BEFORE the move. G1: the reference counts the forwarded copy too.
        write_intf_sent(out_intf, copy->size_bits());
        child_send_dgram(*node_, me, std::move(*copy), out_intf);
    }
    (void)op_pk_destroy(pk);
}

// =================================================================================================
// register / register-stop (spec 19.5)
// =================================================================================================
void PimSm::send_register_msg(netaddr::Ipv4Address rp, const packet::Packet& data) {
    packet::Packet payload = data;
    const auto nh = node_->unicast_next_hop(rp);
    if (!nh) {
        node_->log.accumulate(LogKind::PimProtocolWarning, "no unicast route to the RP " + rp.to_string());
        (void)op_pk_destroy(payload);
        return;
    }
    if (!pim_enabled(nh->iface)) {
        (void)op_pk_destroy(payload);
        return;  // silently
    }
    auto pk = op_pk_create_fmt(fmt_name::pim_sm);
    if (!pk) {
        (void)op_pk_destroy(payload);
        return;
    }
    PimHeader h;
    h.type = PimType::Register;
    (void)pim_header_set(*pk, h);
    RegisterBody body;  // the create() defaults: no border bit, no null bit
    (void)pim_body_set(*pk, node_->module, body);
    const auto d = ip::dgram_get(payload);
    const std::uint32_t tos = d ? d->tos : 0;
    const std::uint64_t bits = kPimHeaderBits + kRegisterBodyBits + payload.size_bits();
    (void)pim_data_pkt_set(*pk, payload);
    (void)op_pk_destroy(payload);
    ++registers_sent_;
    send_pkt(std::move(*pk), bits, kRegisterTtl, rp, kUnicastSend, tos, true);
}

void PimSm::register_msg() {
    const auto cleanup = [this] {
        if (pim_pk_.has_value()) {
            (void)op_pk_destroy(*pim_pk_);
            pim_pk_.reset();
        }
        if (dgram_.has_value()) {
            (void)op_pk_destroy(*dgram_);
            dgram_.reset();
        }
    };
    if (!pim_pk_.has_value() || !dgram_fields_.has_value()) {
        cleanup();
        return;
    }
    if (!pim_enabled(pkt_recvd_intf_)) {
        cleanup();
        return;
    }
    auto inner = pim_data_pkt_get(*pim_pk_);
    if (!inner.has_value()) {
        cleanup();
        return;
    }
    const auto d = ip::dgram_get(*inner);
    if (!d) {
        (void)op_pk_destroy(*inner);
        cleanup();
        return;
    }
    const netaddr::Ipv4Address src = d->src;
    const netaddr::Ipv4Address grp = d->dest;
    const netaddr::Ipv4Address dr_addr = dgram_fields_->src;
    RteEntry* e = routes_.forward(grp, src, pkt_recvd_intf_);
    if (e == nullptr) {
        node_->log.write(LogKind::PimPacketDrop, now_time(),
                         "no multicast route for a registered datagram of group " + grp.to_string());
        // NOT rate limited: there is no entry to carry the suppression timer.
        send_register_stop_msg(src, grp, dr_addr);
        discard(*inner, DiscardReason::NoHostJoinedGroup);
        cleanup();
        return;
    }
    const bool is_sg_spt = classify(*e) == EntryType::SgSpt;
    if (is_sg_spt) {
        if (e->send_reg_stop_msgs) {
            send_register_stop_msg(src, grp, dr_addr);
            e->send_reg_stop_msgs = false;
            if (!is_infinite(node_->setup.pim.register_stop_suppression_timeout)) {
                const RteId id = e->id;
                const auto ev = op_intrpt_schedule_call(
                    now_sec() + node_->setup.pim.register_stop_suppression_timeout, kProcedureCode,
                    [this, id](void*) {
                        if (RteEntry* x = routes_.by_id(id); x != nullptr) x->send_reg_stop_msgs = true;
                    },
                    nullptr);
                if (ev) e->send_reg_stop = *ev;
            }
        }
        // A duplicate: the datagram also arrives natively.
        (void)op_pk_destroy(*inner);
        cleanup();
        return;
    }
    if (e->send_reg_stop_msgs && e->oifs.empty()) {
        send_register_stop_msg(src, grp, dr_addr);
        e->send_reg_stop_msgs = false;
        if (!is_infinite(node_->setup.pim.register_stop_suppression_timeout)) {
            const RteId id = e->id;
            const auto ev = op_intrpt_schedule_call(
                now_sec() + node_->setup.pim.register_stop_suppression_timeout, kProcedureCode,
                [this, id](void*) {
                    if (RteEntry* x = routes_.by_id(id); x != nullptr) x->send_reg_stop_msgs = true;
                },
                nullptr);
            if (ev) e->send_reg_stop = *ev;
        }
        (void)op_pk_destroy(*inner);
        cleanup();
        return;
    }
    mcast_pkt_forward(*e, std::move(*inner), src);
    cleanup();
}

void PimSm::send_register_stop_msg(netaddr::Ipv4Address src, netaddr::Ipv4Address grp, netaddr::Ipv4Address dest) {
    auto pk = op_pk_create_fmt(fmt_name::pim_sm);
    if (!pk) return;
    PimHeader h;
    h.type = PimType::RegisterStop;
    (void)pim_header_set(*pk, h);
    RegisterStopBody body;
    body.grp_addr = grp;
    body.src_addr = src;
    (void)pim_body_set(*pk, node_->module, body);
    ++register_stops_sent_;
    send_pkt(std::move(*pk), kPimHeaderBits + kRegisterStopBodyBits, kRegisterTtl, dest, kUnicastSend, kPimTos, false);
}

void PimSm::register_stop_msg() {
    const auto cleanup = [this] {
        if (pim_pk_.has_value()) {
            (void)op_pk_destroy(*pim_pk_);
            pim_pk_.reset();
        }
        if (dgram_.has_value()) {
            (void)op_pk_destroy(*dgram_);
            dgram_.reset();
        }
    };
    if (!pim_pk_.has_value()) {
        cleanup();
        return;
    }
    if (!pim_enabled(pkt_recvd_intf_)) {
        cleanup();
        return;
    }
    const auto body = pim_body_get(*pim_pk_);
    const auto* m = body != nullptr ? std::get_if<RegisterStopBody>(body.get()) : nullptr;
    if (m == nullptr) {
        cleanup();
        return;
    }
    const netaddr::Ipv4Address src = m->src_addr;
    const netaddr::Ipv4Address grp = m->grp_addr;
    const auto attached = node_->directly_attached(src);
    if (!attached) {
        cleanup();  // trace only, no log
        return;
    }
    RteEntry* e = routes_.exact(grp, src, false);
    if (e != nullptr && !e->wc_flag) {
        if (e->in_intf != kIfaceUndef) {
            const DrEntry* dr = drs_.at(*attached);
            if (dr == nullptr) {
                node_->log.write(LogKind::PimInternalError, now_time(),
                                 "no DR information found for interface " + std::to_string(*attached));
                (void)op_sim_end("ip_pim_sm: no DR information found", node_->setup.node_name);
                cleanup();
                return;
            }
            if (!dr->i_am_dr_flag) {
                cleanup();
                return;
            }
        }
        e->send_register_msgs = false;
        if (!is_infinite(node_->setup.pim.register_suppression_timeout)) {
            const double t = register_suppression_draw(grp, src) * node_->setup.pim.register_suppression_timeout;
            const RteId id = e->id;
            const auto ev = op_intrpt_schedule_call(
                now_sec() + t, kProcedureCode,
                [this, id](void*) {
                    if (RteEntry* x = routes_.by_id(id); x != nullptr) x->send_register_msgs = true;
                },
                nullptr);
            if (ev) e->send_reg = *ev;
        }
    }
    cleanup();
}

double PimSm::register_suppression_draw(netaddr::Ipv4Address grp, netaddr::Ipv4Address src) {
    // OPNET draws from ONE image-wide uniform(0.5, 1.5) stream, which is not reproducible across
    // thread counts. We use a named stream per (node, G, S) whose substream advances with the
    // draw count (deviation 26.7).
    const std::uint64_t seed = op_kp_network() != nullptr ? op_kp_network()->config().seed : 0;
    auto& count = reg_draws_[{grp.value(), src.value()}];
    const std::uint64_t stream =
        rng::mix64((static_cast<std::uint64_t>(node_->module) << 32) ^ static_cast<std::uint64_t>(node_->node));
    const std::uint64_t substream =
        rng::mix64((static_cast<std::uint64_t>(grp.value()) << 32) ^ static_cast<std::uint64_t>(src.value())) + count;
    ++count;
    rng::Rng r(seed, stream, substream);
    return 0.5 + r.uniform01();
}

// =================================================================================================
// SPT switchover (spec 19.7, 19.8)
// =================================================================================================
void PimSm::spt_setup(RteEntry& st, netaddr::Ipv4Address src) {
    RteEntry* e = routes_.exact(st.grp_addr, src, false);
    bool send_join = false;
    if (e != nullptr) {
        if (e->rpt_flag && !e->oifs.empty()) {
            e->rpt_flag = false;
            netaddr::Ipv4Address hop{};
            std::int32_t intf = kIfaceUndef;
            rpf_intf_calc(*e, true, e->src_addr, hop, intf);
            send_join = true;
        }
    } else {
        RteEntry fresh;
        fresh.src_addr = src;
        fresh.grp_addr = st.grp_addr;
        e = &routes_.add(std::move(fresh), false);
        oif_list_copy(routes_, st, *e);  // deep copy (deviation 26.4b, correction 29.14)
        if (!node_->is_local_address(src)) send_join = true;
    }
    if (!send_join || e == nullptr) return;
    ++spt_switchovers_;
    send_join_prune_msg(*e, true);
    node_->log.accumulate(LogKind::PimResults,
                          "a shortest-path tree was set up for (" + src.to_string() + ", " + st.grp_addr.to_string() +
                              ")");
}

void PimSm::data_rate_timer_expired() {
    ++data_rate_ticks_;
    // From the TAIL, i.e. the (*,G) entries; the first non-WC entry ends the sweep.
    for (std::ptrdiff_t i = static_cast<std::ptrdiff_t>(routes_.size()) - 1; i >= 0; --i) {
        RteEntry* e = &routes_.at(static_cast<std::size_t>(i));
        if (!e->wc_flag) break;
        if (!e->pkt_counts_created) continue;
        const std::size_t before = routes_.size();
        // A copy of the source list: spt_setup may insert at the head.
        std::vector<netaddr::Ipv4Address> srcs;
        srcs.reserve(e->pkt_counts.size());
        for (const PktCount& c : e->pkt_counts) srcs.push_back(c.src_addr);
        const RteId id = e->id;
        for (const netaddr::Ipv4Address src : srcs) {
            RteEntry* entry = routes_.by_id(id);
            if (entry == nullptr) break;
            PktCount* c = entry->find_count(src);
            if (c == nullptr) continue;
            const double rate = static_cast<double>(c->byte_count) / interval_;
            if (rate > source_threshold_ && !c->spt_entry_exists) {
                spt_setup(*entry, src);
                if (PktCount* again = entry->find_count(src); again != nullptr) again->spt_entry_exists = true;
            }
            if (PktCount* again = entry->find_count(src); again != nullptr) again->byte_count = 0;
        }
        if (routes_.size() > before) i += static_cast<std::ptrdiff_t>(routes_.size() - before);
    }
    if (data_rate_disabled_) return;  // correction 29.15
    (void)op_intrpt_schedule_self(now_sec() + interval_, kCodeDataRateTimer);
}

// =================================================================================================
// failure / recovery and the periodic RPF update (spec 20.1, 20.2)
// =================================================================================================
void PimSm::fail_recover() {
    switch (observer_.kind) {
        case FailRecKind::NodeFail: node_fail(); break;
        case FailRecKind::NodeRecover: node_recover(); break;
        case FailRecKind::LinkFail: link_fail(observer_.iface); break;
        case FailRecKind::LinkRecover: link_recover(observer_.iface); break;
    }
    observer_ = FailRecEvent{};
}

void PimSm::node_fail() {
    failed_ = true;
    routes_.clear();  // every entry, with a convergence event each
    nbrs_.clear();
    for (std::size_t i = 0; i < intf_.size(); ++i) {
        if (!intf_[i].pim_sm_status) continue;
        const auto idx = static_cast<std::int32_t>(i);
        DrEntry* dr = drs_.at(idx);
        if (dr != nullptr) {
            dr->dr_ip_addr = node_->iface_addr(idx).value_or(netaddr::Ipv4Address{});
            dr->i_am_dr_flag = true;
            dr->nbr_id = kNoNbr;
            if (dr->timeout.valid()) (void)op_ev_cancel_if_pending(dr->timeout);
            dr->timeout = Evhandle{};
        }
        if (intf_[i].hello_ev.valid()) (void)op_ev_cancel_if_pending(intf_[i].hello_ev);
        intf_[i].hello_ev = Evhandle{};
    }
    if (timer_info_.join_prune_ev.valid()) (void)op_ev_cancel_if_pending(timer_info_.join_prune_ev);
    if (timer_info_.rpf_update_ev.valid()) (void)op_ev_cancel_if_pending(timer_info_.rpf_update_ev);
    if (timer_info_.data_rate_ev.valid()) (void)op_ev_cancel_if_pending(timer_info_.data_rate_ev);
    // The three node-wide timers are self interrupts; cancel every pending one of this process.
    (void)op_intrpt_clear_self();
    data_rate_timer_flag_ = false;
}

void PimSm::node_recover() {
    failed_ = false;
    send_hello_msg(kAllInterfaces);
    if (!is_infinite(timer_info_.join_prune_holdtime)) {
        const auto ev = op_intrpt_schedule_self(now_sec() + timer_info_.join_prune_period, kCodeSendJoinPrune);
        if (ev) timer_info_.join_prune_ev = *ev;
    }
    if (!is_infinite(timer_info_.rpf_update_period)) {
        // The CONSTANT 50 s again, not one period.
        const auto ev = op_intrpt_schedule_self(now_sec() + kRpfTimerOffset, kCodeRpfUpdate);
        if (ev) timer_info_.rpf_update_ev = *ev;
    }
}

bool PimSm::entry_should_be_removed_due_to_failure(const RteEntry& e) const {
    switch (classify(e)) {
        case EntryType::SharedTree: return e.oifs.empty();
        case EntryType::SgRpt: return false;  // never
        case EntryType::SgSpt:
        case EntryType::Sg: return !node_->directly_attached(e.src_addr).has_value() && e.oifs.empty();
        case EntryType::Invalid: break;
    }
    return false;
}

void PimSm::link_fail(std::int32_t iface) {
    if (iface < 0) return;
    const std::int32_t last = iface;  // our interface table has no subinterface rows
    for (std::ptrdiff_t i = 0; i < static_cast<std::ptrdiff_t>(routes_.size()); ++i) {
        RteEntry* e = &routes_.at(static_cast<std::size_t>(i));
        for (std::int32_t j = iface; j <= last; ++j) {
            if (e->in_intf == j) {
                e->in_intf = kIfaceUndef;
                e->in_intf_addr = netaddr::Ipv4Address{};
                trigger_convergence(e->grp_addr);
            }
            // Removed for BOTH reasons, which is what guarantees the oif disappears.
            (void)oif_remove(routes_, *e, j, true);
            (void)oif_remove(routes_, *e, j, false);
        }
        if (!entry_should_be_removed_due_to_failure(*e)) continue;
        (void)routes_.remove_at(static_cast<std::size_t>(i));  // the index is in hand
        --i;
    }
    (void)nbrs_.remove_on_ifaces(iface, last);
    for (std::int32_t j = iface; j <= last; ++j) {
        if (!pim_enabled(j)) continue;
        DrEntry* dr = drs_.at(j);
        if (dr != nullptr) {
            dr->dr_ip_addr = node_->iface_addr(j).value_or(netaddr::Ipv4Address{});
            dr->i_am_dr_flag = true;
            dr->nbr_id = kNoNbr;
            if (dr->timeout.valid()) (void)op_ev_cancel_if_pending(dr->timeout);
            dr->timeout = Evhandle{};
        }
        auto& rec = intf_[static_cast<std::size_t>(j)];
        if (rec.hello_ev.valid()) (void)op_ev_cancel_if_pending(rec.hello_ev);
        rec.hello_ev = Evhandle{};
    }
}

void PimSm::link_recover(std::int32_t iface) { send_hello_msg(iface); }

void PimSm::rpf_update() {
    ++rpf_updates_;
    for (std::size_t i = 0; i < routes_.size(); ++i) {
        RteEntry& e = routes_.at(i);
        const netaddr::Ipv4Address rp = rp_for(e.grp_addr);
        if (rp.is_unspecified()) continue;
        const bool sg_rpt = e.rpt_flag && !e.wc_flag;
        const netaddr::Ipv4Address target = sg_rpt ? rp : e.src_addr;
        // "I am the target" keeps the iif at UNDEF, the marker lookup (b) reads as
        // "accept from any interface".
        if (node_->is_local_address(target)) continue;
        const netaddr::Ipv4Address old = e.in_intf_addr;
        netaddr::Ipv4Address hop{};
        std::int32_t intf = kIfaceUndef;
        rpf_intf_calc(e, true, target, hop, intf);
        if (old != e.in_intf_addr) {
            send_join_prune_msg(e, false);  // a Join to the NEW upstream; no Prune to the old one
            trigger_convergence(e.grp_addr);
        }
        // The new iif is unconditionally removed from the oif list (downstream flag only).
        (void)oif_remove(routes_, e, e.in_intf, false);
    }
    const auto ev = op_intrpt_schedule_self(now_sec() + timer_info_.rpf_update_period, kCodeRpfUpdate);
    if (ev) timer_info_.rpf_update_ev = *ev;
}

// =================================================================================================
// export tables (spec 20.6)
// =================================================================================================
std::vector<PimSm::RpMappingRow> PimSm::rp_mapping_table() const {
    std::vector<RpMappingRow> rows;
    rows.reserve(rp_.all().size());
    for (const RpInfo& e : rp_.all()) {
        RpMappingRow r;
        r.group = e.has_prefix ? (e.group.network().to_string() + "/" + std::to_string(e.group.length()))
                               : std::string(kNotConfigured);
        r.acl = e.has_prefix ? std::string(kNotConfigured) : e.acl_name;
        r.rp = e.rp_addr;
        r.overwrite = e.overwrite;
        r.source = e.source;
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<PimSm::MrouteRow> PimSm::mroute_table() const {
    std::vector<MrouteRow> rows;
    rows.reserve(routes_.size());
    for (std::size_t i = 0; i < routes_.size(); ++i) {
        const RteEntry& e = routes_.at(i);
        MrouteRow r;
        r.group = e.grp_addr;
        r.rp = rp_.rp_for(e.grp_addr);
        r.source = e.src_addr;
        r.type = classify(e);
        r.in_intf = e.in_intf;
        for (const OifEntry& o : e.oifs) r.out_intfs.push_back(o.out_intf);
        rows.push_back(std::move(r));
    }
    return rows;
}

}  // namespace netlab::multicast
