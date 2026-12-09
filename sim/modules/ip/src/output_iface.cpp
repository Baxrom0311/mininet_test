#include <algorithm>
#include <format>

#include "netlab/ip/processes.hpp"
#include "netlab/ip/stats.hpp"

namespace netlab::ip {

using namespace netlab::process;
using namespace netlab::process::kp;

const FsmDef& IpOutputIface::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = std::string(kModelOutputIface);
        d.initial = "init";
        d.states = {
            {"init", true, "do_init", "", "reads the shared memory and the interface index"},
            // OPNET's init2 blocks until the routing child hands over the memory pool; our
            // interface configuration is complete at initialisation, so it is forced here
            // (deviation 20.32).
            {"init2", true, "allocate_buffers", "", "creates the queues and the queue-management object"},
            {"idle", false, "", "idle", "enqueues arriving packets and paces departures"},
        };
        d.transitions = {
            {"init", "init2", "default", "", "tr_init"},
            {"init2", "idle", "default", "", "tr_init2"},
            {"idle", "idle", "", "", "tr_idle"},
        };
        d.state_vars = {"OmsT_Qm_Info qm_info", "Boolean processor_busy"};
        d.doc = "Output interface queuing: classification, enqueue tests, scheduling, departures.";
        return d;
    }();
    return def;
}

void IpOutputIface::bind(Binder& b) {
    b.exec("do_init", &IpOutputIface::do_init);
    b.exec("allocate_buffers", &IpOutputIface::allocate_buffers);
    b.exec("idle", &IpOutputIface::idle_exit);
}

void IpOutputIface::do_init() {
    md_ = static_cast<ModuleData*>(parmem());
    if (md_ == nullptr) return;
    iface_ = md_->pending_output_iface;
}

void IpOutputIface::allocate_buffers() {
    if (md_ == nullptr || !md_->ifaces.valid(iface_)) return;
    const Iface& f = md_->ifaces.at(iface_);
    // Processing rate = link rate x reserved fraction for "Relative" bandwidth, or the absolute
    // value; an unconnected interface falls back to 1 Mbps with a log (spec 14.1).
    double rate = 0;
    if (f.qos.bandwidth_type == BandwidthType::Absolute) {
        rate = f.qos.bandwidth_value;
    } else {
        rate = f.link_bandwidth * f.qos.bandwidth_value;
    }
    if (rate <= 0) {
        rate = 1e6;
        (void)op_sim_message(std::format("{}: interface {} has no data rate; the output queue uses 1 Mbps",
                                         md_->node_name, f.name));
    }
    QueueProfile profile;
    bool found = false;
    for (const QueueProfile& p : md_->qos_profiles) {
        if (p.name == f.qos.profile) {
            profile = p;
            profile.scheme = f.qos.scheme;
            found = true;
            break;
        }
    }
    if (!found) {
        if (auto builtin = builtin_profile(f.qos.profile, f.qos.scheme)) {
            profile = *builtin;
        } else {
            profile = default_profile_fifo();
            profile.scheme = f.qos.scheme;
            if (f.qos.scheme != QueueScheme::Fifo) {
                // Without a named profile the standard "ToS Based" profile is what the GUI
                // offers for PQ, CQ and WFQ (spec 14.8).
                profile = default_profile_tos_based(f.qos.scheme);
            }
        }
    }
    // `Hold Queue Capacity`.`Outbound` is a limit in PACKETS (spec correction 20.30). For FIFO
    // it sets both the aggregate limit and the single queue's limit, defaulting to 500 when it
    // is unset; for the class-based schemes it caps the profile's `Aggregate Queue Limit`.
    const std::int64_t hold = f.qos.hold_queue_capacity;
    if (f.qos.scheme == QueueScheme::Fifo) {
        const std::int64_t limit = hold > 0 ? hold : 500;
        profile.aggregate_limit = limit;
        for (QueueConfig& q : profile.queues) q.queue_limit = limit;
    } else if (hold >= 0) {
        profile.aggregate_limit = std::min(profile.aggregate_limit, hold);
    }
    qm_.configure(profile, rate, f.qos.buffer_size, f.mtu);

    // The per-queue statistics are registered up front here (OPNET registers them lazily on
    // first use; the set and the labels are the same, spec 14.5).
    const std::string scheme = std::string(to_string(f.qos.scheme));
    for (std::size_t k = 0; k < qm_.queue_count(); ++k) {
        const auto index = static_cast<int>(k);
        const std::string suffix = std::format(" {} Q{}", f.name, index);
        delay_stats_.push_back(
            op_stat_reg(std::string(stat_name::queue_group) + "Queuing Delay", index, OPC_STAT_LOCAL)
                .value_or(Stathandle{}));
        sent_pkts_.push_back(
            op_stat_reg(std::string(stat_name::queue_group) + "Traffic Sent (packets/sec)", index, OPC_STAT_LOCAL)
                .value_or(Stathandle{}));
        sent_bits_.push_back(
            op_stat_reg(std::string(stat_name::queue_group) + "Traffic Sent (bits/sec)", index, OPC_STAT_LOCAL)
                .value_or(Stathandle{}));
        dropped_pkts_.push_back(
            op_stat_reg(std::string(stat_name::queue_group) + "Traffic Dropped (packets/sec)", index, OPC_STAT_LOCAL)
                .value_or(Stathandle{}));
        usage_pkts_.push_back(
            op_stat_reg(std::string(stat_name::queue_group) + "Buffer Usage (packets)", index, OPC_STAT_LOCAL)
                .value_or(Stathandle{}));
        (void)op_stat_annotate(delay_stats_.back(), scheme + " Queuing Delay" + suffix);
        (void)op_stat_annotate(sent_pkts_.back(), scheme + " Traffic Sent (packets/sec)" + suffix);
        (void)op_stat_annotate(sent_bits_.back(), scheme + " Traffic Sent (bits/sec)" + suffix);
        (void)op_stat_annotate(dropped_pkts_.back(), scheme + " Traffic Dropped (packets/sec)" + suffix);
        (void)op_stat_annotate(usage_pkts_.back(), scheme + " Buffer Usage (packets)" + suffix);
    }
}

void IpOutputIface::idle_exit() {
    if (md_ == nullptr) return;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Process && op_intrpt_code().value_or(0) == kCodeQueueServiceDone) {
        extract_and_send();
        return;
    }
    auto* arg = static_cast<ChildArg*>(argmem());
    if (arg == nullptr || arg->pk == nullptr || !arg->pk->valid()) return;
    enqueue_packet(std::move(*arg->pk));
}

void IpOutputIface::enqueue_packet(packet::Packet pk) {
    auto d = dgram_get(pk);
    if (!d) {
        (void)op_pk_destroy(pk);
        return;
    }
    const SimTime now = op_sim_time().value_or(SimTime{});
    PacketInfo info = fwd::packet_info(pk, *d, iface_);
    const std::int32_t queue = qm_.classify(info);
    const auto verdict =
        qm_.enqueue(std::move(pk), info, now, busy_, [] { return op_dist_uniform(1.0).value_or(0.0); });
    if (verdict == EnqueueVerdict::Drop) {
        if (queue >= 0 && static_cast<std::size_t>(queue) < dropped_pkts_.size()) {
            fwd::write_rate(dropped_pkts_[static_cast<std::size_t>(queue)], 1.0);
        }
        ++md_->dropped_packets;
        ++md_->drops_by_reason[DropReason::QueueOverflow];
        fwd::write_rate(md_->stats.traffic_dropped, 1.0);
        fwd::write_rate(md_->stats.traffic_dropped_global, 1.0);
        return;  // the manager already released the packet
    }
    if (queue >= 0 && static_cast<std::size_t>(queue) < usage_pkts_.size()) {
        (void)op_stat_write(usage_pkts_[static_cast<std::size_t>(queue)],
                            static_cast<double>(qm_.packets_in(queue)));
    }
    if (!busy_) extract_and_send();
}

void IpOutputIface::extract_and_send() {
    const SimTime now = op_sim_time().value_or(SimTime{});
    auto next = qm_.dequeue(now);
    if (!next) {
        busy_ = false;
        qm_.server_idle(now);
        return;
    }
    busy_ = true;
    const std::uint64_t bits = next->pk.size_bits();
    (void)op_intrpt_schedule_process(self(), now + qm_.service_time(bits), kCodeQueueServiceDone);
    send_now(std::move(*next));
}

void IpOutputIface::send_now(QueuedPacket qp) {
    const auto q = static_cast<std::size_t>(qp.queue);
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (q < delay_stats_.size()) {
        (void)op_stat_write(delay_stats_[q], (now - qp.arrival).seconds());
        fwd::write_rate(sent_pkts_[q], 1.0);
        fwd::write_rate(sent_bits_[q], static_cast<double>(qp.pk.size_bits()));
        (void)op_stat_write(usage_pkts_[q], static_cast<double>(qm_.packets_in(qp.queue)));
    }
    packet::Packet pk = std::move(qp.pk);
    // The QoS ICI carries the next hop, the destination type and the output stream (spec 14.1).
    std::int32_t outstrm = kPortNumInvalid;
    netaddr::Ipv4Address next_hop{};
    std::int32_t minor = 0;
    auto txtype = static_cast<std::int32_t>(PktDestType::Unicast);
    if (const packet::Ici* ici = pk.ici(); ici != nullptr) {
        if (auto v = ici->get_int("outstrm")) outstrm = static_cast<std::int32_t>(*v);
        if (auto v = ici->get_int("next_addr")) next_hop = netaddr::Ipv4Address{static_cast<std::uint32_t>(*v)};
        if (auto v = ici->get_int("minor_port")) minor = static_cast<std::int32_t>(*v);
        if (auto v = ici->get_int("pkt_txtype")) txtype = static_cast<std::int32_t>(*v);
    }
    pk.clear_ici();
    // A CE mark RED decided on at enqueue time is applied to the header here.
    if (qp.info.ce) {
        if (auto d = dgram_get(pk); d && !d->ce) {
            Dgram marked = *d;
            marked.ce = true;
            (void)dgram_set(pk, marked);
        }
    }
    if (txtype == static_cast<std::int32_t>(PktDestType::Broadcast)) {
        fwd::write_rate(md_->stats.bcast_sent, 1.0);
    } else if (txtype == static_cast<std::int32_t>(PktDestType::Multicast)) {
        fwd::write_rate(md_->stats.mcast_sent, 1.0);
    }
    if (outstrm == kPortNumInvalid) {
        (void)op_pk_destroy(pk);
        return;
    }
    if (!fwd::link_transmits(*md_, iface_)) {
        // The link failed while the datagram was queued: its transmitter destroys it, with no
        // drop statistic, exactly as the real link object does (deviation 20.25).
        ++md_->link_lost_packets;
        (void)op_pk_destroy(pk);
        return;
    }
    const Iface* f = md_->ifaces.valid(iface_) ? &md_->ifaces.at(iface_) : nullptr;
    if (f != nullptr && f->type == IfaceType::Smart) {
        if (auto ici = op_ici_create(fmt_name::arp_req_v4)) {
            (void)op_ici_attr_set_int64(*ici, "next_addr", static_cast<std::int64_t>(next_hop.value()));
            (void)op_ici_attr_set_int32(*ici, "minor_port", minor);
            (void)op_ici_install(std::move(*ici));
        }
        (void)op_pk_send_forced(std::move(pk), outstrm);
        (void)op_ici_install(std::nullopt);
        return;
    }
    if (f != nullptr && f->adds_ppp_header()) pk.set_abstract_size(pk.own_size_bits() + kPppHeaderBits);
    (void)op_pk_send(std::move(pk), outstrm);
}

}  // namespace netlab::ip
