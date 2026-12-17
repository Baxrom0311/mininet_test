#include <algorithm>
#include <cmath>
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
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"ModuleData* md_",
                        "std::int32_t iface_",
                        "QueueManager qm_",
                        "bool busy_",
                        "std::vector<double> delay_mean_",
                        "std::vector<std::uint64_t> delay_count_"};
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
    // Processing rate: `Maximum Reserved Bandwidth` is a PERCENTAGE of the link rate when
    // `Reserved Bandwidth Type` is Relative and an absolute bits/s value otherwise; "N/A"
    // (a value of 0 or less) means the whole link bandwidth. An interface with no rate at all
    // falls back to 1 Mbps with a log (spec 14.1, 16.5).
    double rate = 0;
    if (f.qos.max_reserved_bandwidth <= 0) {
        rate = f.link_bandwidth;
    } else if (f.qos.reserved_bandwidth_type == BandwidthType::Absolute) {
        rate = f.qos.max_reserved_bandwidth;
    } else {
        rate = f.link_bandwidth * f.qos.max_reserved_bandwidth / 100.0;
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
    qm_.configure(profile, rate, f.qos.buffer_size, f.mtu, &md_->buffers);

    // The per-queue statistics are registered up front here (OPNET registers them lazily on
    // first use; the set and the labels are the same, spec 14.5). All eleven of them: six used
    // to be missing although the queue manager already kept the data.
    const std::string scheme = std::string(to_string(f.qos.scheme));
    const std::string group(stat_name::queue_group);
    delay_mean_.assign(qm_.queue_count(), 0.0);
    delay_count_.assign(qm_.queue_count(), 0);
    for (std::size_t k = 0; k < qm_.queue_count(); ++k) {
        const auto index = static_cast<int>(k);
        const QueueConfig& qc = qm_.profile().queues[k];
        // The label carries the queue's role, the way the real model's renamed label does.
        const bool is_default = qm_.profile().default_queue == index;
        const char* role = is_default ? (qc.low_latency ? " (Default and Low Latency Queue)" : " (Default Queue)")
                                      : (qc.low_latency ? " (Low Latency Queue)" : "");
        const std::string suffix = std::format(" {} Q{}{}", f.name, index, role);
        auto reg = [&](std::vector<Stathandle>& into, const char* name) {
            into.push_back(op_stat_reg(group + name, index, OPC_STAT_LOCAL).value_or(Stathandle{}));
            (void)op_stat_annotate(into.back(), scheme + " " + name + suffix);
        };
        reg(delay_stats_, "Queuing Delay");
        reg(delay_dev_stats_, "Queuing Delay Deviation (sec)");
        reg(sent_pkts_, "Traffic Sent (packets/sec)");
        reg(sent_bits_, "Traffic Sent (bits/sec)");
        reg(rcvd_pkts_, "Traffic Received (packets/sec)");
        reg(rcvd_bits_, "Traffic Received (bits/sec)");
        reg(dropped_pkts_, "Traffic Dropped (packets/sec)");
        reg(dropped_bits_, "Traffic Dropped (bits/sec)");
        reg(usage_pkts_, "Buffer Usage (packets)");
        reg(usage_bytes_, "Buffer Usage (bytes)");
        // RED's average queue size exists only where RED does.
        if (qc.red != RedMode::None) {
            reg(red_avg_, "RED Average Queue Size");
        } else {
            red_avg_.push_back(Stathandle{});
        }
    }
}

void IpOutputIface::idle_exit() {
    if (md_ == nullptr) return;
    const IntrptType t = op_intrpt_type().value_or(IntrptType::Invalid);
    if (t == IntrptType::Process && op_intrpt_code().value_or(0) == kCodeQueueServiceDone) {
        // The packet handed out last has finished its service: that is where WFQ raises the
        // virtual clock and where an emptied queue leaves the active weight (spec 14.4).
        qm_.service_complete();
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
    const auto bits = static_cast<double>(pk.size_bits());
    const auto verdict =
        qm_.enqueue(std::move(pk), info, now, busy_, [] { return op_dist_uniform(1.0).value_or(0.0); });
    const auto q = static_cast<std::size_t>(queue);
    const bool known_queue = queue >= 0 && q < usage_pkts_.size();
    // Everything offered to a queue is "received" by it, accepted or not.
    if (known_queue) {
        fwd::write_rate(rcvd_pkts_[q], 1.0);
        fwd::write_rate(rcvd_bits_[q], bits);
    }
    if (verdict == EnqueueVerdict::Drop) {
        if (known_queue) {
            fwd::write_rate(dropped_pkts_[q], 1.0);
            fwd::write_rate(dropped_bits_[q], bits);
        }
        ++md_->dropped_packets;
        ++md_->drops_by_reason[DropReason::QueueOverflow];
        fwd::write_rate(md_->stats.traffic_dropped, 1.0);
        fwd::write_rate(md_->stats.traffic_dropped_global, 1.0);
        return;  // the manager already released the packet
    }
    if (known_queue) write_occupancy(queue);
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

void IpOutputIface::write_occupancy(std::int32_t queue) {
    const auto q = static_cast<std::size_t>(queue);
    if (queue < 0 || q >= usage_pkts_.size()) return;
    (void)op_stat_write(usage_pkts_[q], static_cast<double>(qm_.packets_in(queue)));
    (void)op_stat_write(usage_bytes_[q], static_cast<double>(qm_.bytes_in(queue)));
    if (op_stat_valid(red_avg_[q])) (void)op_stat_write(red_avg_[q], qm_.red_average(queue));
}

void IpOutputIface::send_now(QueuedPacket qp) {
    const auto q = static_cast<std::size_t>(qp.queue);
    const SimTime now = op_sim_time().value_or(SimTime{});
    if (q < delay_stats_.size()) {
        const double delay = (now - qp.arrival).seconds();
        (void)op_stat_write(delay_stats_[q], delay);
        // The deviation is the distance from the running mean of this queue's delays.
        const double deviation = delay_count_[q] == 0 ? 0.0 : std::abs(delay - delay_mean_[q]);
        (void)op_stat_write(delay_dev_stats_[q], deviation);
        ++delay_count_[q];
        delay_mean_[q] += (delay - delay_mean_[q]) / static_cast<double>(delay_count_[q]);
        fwd::write_rate(sent_pkts_[q], 1.0);
        fwd::write_rate(sent_bits_[q], static_cast<double>(qp.pk.size_bits()));
        write_occupancy(qp.queue);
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
            // This module is IPv4-only, so the family is always v4 and `next_addr v6` stays unset.
            (void)op_ici_attr_set_int32(*ici, arp_attr::next_addr_family, arp_attr::addr_family_v4);
            (void)op_ici_attr_set(*ici, arp_attr::next_addr_v4,
                                  packet::Value{static_cast<std::uint64_t>(next_hop.value())});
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
