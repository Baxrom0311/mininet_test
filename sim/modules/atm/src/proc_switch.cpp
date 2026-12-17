// `atm_switch`: the switch's forwarding plane as a process model (sim/docs/atm.md section 8.1).
//
// Four states. `init` reads the setup and registers the statistics, `idle` is the absorbing state
// every invocation lands in, and the two forced states do the work: `arrival` for a cell off a
// port and `transmit` for the self interrupt that says a port has finished clocking a cell out.
//
// A port is a server: at most one cell is on the wire at a time, and the next cell is dequeued
// when the previous one's transmission ends. That is what makes the per-VC scheduler visible at
// all - with no server there would be no queue to schedule.
#include <format>

#include "netlab/atm/attributes.hpp"
#include "netlab/atm/processes.hpp"

namespace netlab::atm {

using namespace netlab::process::kp;
using process::IntrptType;
using process::Stathandle;

const process::FsmDef& AtmSwitchProcess::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::atm_switch);
        // atm.md section 15: the two lookup delays and the port queue block.
        d.attributes = attr::switch_attribute_defs();
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "ports, connection table, policers and statistics"},
            {"idle", false, "", "idle_exit", "the absorbing state: every invocation lands here"},
            {"arrival", true, "arrival", "", "one cell off a port: count it and start the lookup"},
            {"lookup", true, "lookup_done", "", "the lookup finished: police, translate, queue"},
            {"transmit", true, "transmit", "", "a port finished a cell: clock out the next one"},
        };
        d.transitions = {
            {"init", "idle", "default", "", "tr_0"},
            // Evaluated in this order: a transmit-done self interrupt first, then a finished
            // lookup, then a cell off a port.
            {"idle", "transmit", "TX_DONE", "", "tr_1"},
            {"idle", "lookup", "LOOKUP_DONE", "", "tr_2"},
            {"idle", "arrival", "CELL_ARRVL", "", "tr_3"},
            {"idle", "idle", "default", "", "tr_4"},
            {"arrival", "idle", "default", "", "tr_5"},
            {"lookup", "idle", "default", "", "tr_6"},
            {"transmit", "idle", "default", "", "tr_7"},
        };
        d.intrpts.begsim = true;
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::shared_ptr<const SwitchSetup> setup_",
                        "AtmSwitch sw_",
                        "std::vector<bool> port_busy_",
                        "std::vector<std::optional<packet::Packet>> in_flight_",
                        "std::vector<process::Stathandle> st_sent_pkts_, st_sent_bits_, st_rcvd_pkts_, st_rcvd_bits_",
                        "std::vector<process::Stathandle> st_drop_pkts_, st_drop_bits_, st_buf_pkts_, st_buf_bytes_",
                        "std::vector<process::Stathandle> st_qdelay_, st_qdev_, st_latency_",
                        "std::array<process::Stathandle, kServiceCategoryCount> st_clr_",
                        "PortId transmit_port_",
                        "std::map<packet::PacketId, SimTime> arrival_time_",
                        "std::vector<PendingLookup> pending_"};
        d.temp_vars = {"int intrpt_strm_, intrpt_code_",
                       "bool is_transmit_, is_lookup_"};
        d.doc = "ATM switch: VPI/VCI translation, usage parameter control and per-VC queueing.";
        return d;
    }();
    return def;
}

void AtmSwitchProcess::bind(process::Binder& b) {
    b.exec("init", &AtmSwitchProcess::init_enter);
    b.exec("idle_exit", &AtmSwitchProcess::idle_exit);
    b.exec("arrival", &AtmSwitchProcess::arrival_enter);
    b.exec("lookup_done", &AtmSwitchProcess::lookup_done_enter);
    b.exec("transmit", &AtmSwitchProcess::transmit_enter);
    b.cond("TX_DONE", &AtmSwitchProcess::cond_transmit);
    b.cond("LOOKUP_DONE", &AtmSwitchProcess::cond_lookup_done);
    b.cond("CELL_ARRVL", &AtmSwitchProcess::cond_arrival);
}

bool AtmSwitchProcess::cond_transmit() { return is_transmit_; }
bool AtmSwitchProcess::cond_lookup_done() {
    return intrpt().type == IntrptType::Self && intrpt_code_ == intrpt_code::kLookupDone;
}
bool AtmSwitchProcess::cond_arrival() { return intrpt().type == IntrptType::Stream; }

void AtmSwitchProcess::register_statistics() {
    const std::size_t n = sw_.port_count();
    auto grow = [n](std::vector<Stathandle>& v) { v.assign(n, Stathandle{}); };
    grow(st_sent_pkts_);
    grow(st_sent_bits_);
    grow(st_rcvd_pkts_);
    grow(st_rcvd_bits_);
    grow(st_drop_pkts_);
    grow(st_drop_bits_);
    grow(st_buf_pkts_);
    grow(st_buf_bytes_);
    grow(st_qdelay_);
    grow(st_qdev_);
    grow(st_latency_);

    auto reg = [](std::string_view name, int index, process::StatScope scope) {
        auto h = op_stat_reg(name, index, scope);
        return h ? *h : Stathandle{};
    };
    for (std::size_t p = 0; p < n; ++p) {
        const int i = static_cast<int>(p);
        st_sent_pkts_[p] = reg(stat::sw_traffic_sent_pkts, i, OPC_STAT_LOCAL);
        st_sent_bits_[p] = reg(stat::sw_traffic_sent_bits, i, OPC_STAT_LOCAL);
        st_rcvd_pkts_[p] = reg(stat::sw_traffic_rcvd_pkts, i, OPC_STAT_LOCAL);
        st_rcvd_bits_[p] = reg(stat::sw_traffic_rcvd_bits, i, OPC_STAT_LOCAL);
        st_drop_pkts_[p] = reg(stat::sw_traffic_dropped_pkts, i, OPC_STAT_LOCAL);
        st_drop_bits_[p] = reg(stat::sw_traffic_dropped_bits, i, OPC_STAT_LOCAL);
        st_buf_pkts_[p] = reg(stat::sw_buffer_usage_pkts, i, OPC_STAT_LOCAL);
        st_buf_bytes_[p] = reg(stat::sw_buffer_usage_bytes, i, OPC_STAT_LOCAL);
        st_qdelay_[p] = reg(stat::sw_queuing_delay, i, OPC_STAT_LOCAL);
        st_qdev_[p] = reg(stat::sw_queue_delay_deviation, i, OPC_STAT_LOCAL);
        // Cell latency is one undimensioned statistic per switch, the way the reference
        // registers it.
        st_latency_[p] = p == 0 ? reg(stat::sw_cell_latency, OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL) : Stathandle{};
        const std::string ann = std::format("port {}", sw_.port_config(static_cast<PortId>(p)).name.empty()
                                                           ? std::to_string(p)
                                                           : sw_.port_config(static_cast<PortId>(p)).name);
        for (const Stathandle* h : {&st_sent_pkts_[p], &st_sent_bits_[p], &st_rcvd_pkts_[p], &st_rcvd_bits_[p],
                                    &st_drop_pkts_[p], &st_drop_bits_[p], &st_buf_pkts_[p], &st_buf_bytes_[p],
                                    &st_qdelay_[p], &st_qdev_[p]}) {
            if (op_stat_valid(*h)) (void)op_stat_annotate(*h, ann);
        }
    }
    for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
        st_clr_[c] = reg(stat::class_cell_loss_ratio[c], OPC_STAT_INDEX_NONE, OPC_STAT_GLOBAL);
    }
}

void AtmSwitchProcess::init_enter() {
    setup_ = switch_setup_of(module().network(), module().objid());
    if (setup_ == nullptr) return;
    // The published attribute interface is read over the setup here, before anything in it has
    // been used. An attribute still at its declared default changes nothing, so a scenario
    // configured in C++ behaves exactly as it did before the interface existed.
    if (SwitchSetup adjusted = *setup_; true) {
        attr::apply_switch_overrides(module().objid(), adjusted);
        setup_ = std::make_shared<const SwitchSetup>(std::move(adjusted));
    }
    const SimTime now = op_sim_time().value_or(SimTime{});
    for (const SwitchPortConfig& c : setup_->ports) (void)sw_.add_port(c);
    sw_.set_delays(setup_->delays);
    for (const ConnEntry& e : setup_->connections) {
        std::uint32_t w = 1;
        if (auto it = setup_->weights.find(e.conn_ref); it != setup_->weights.end()) w = it->second;
        // Reserved VCIs are allowed here: a scenario may cross-connect VCI 5 deliberately.
        if (!sw_.add_connection(e, now, w, true)) {
            module().network().log_at(module(),
                                     std::format("ATM: connection {} refused (port {} VPI {} VCI {})", e.conn_ref,
                                                 e.in_port, e.in_vpi, e.in_vci));
        }
    }
    if (sw_.port_count() > intrpt_code::kMaxSwitchPorts) {
        // Beyond this a port's transmit-done interrupt code would reach into the lookup-done
        // code and the switch would mistake one for the other. Say so rather than misbehave.
        module().network().log_at(module(),
                                 std::format("ATM: {} ports is more than the {} this switch's "
                                             "interrupt codes can distinguish",
                                             sw_.port_count(), intrpt_code::kMaxSwitchPorts));
    }
    port_busy_.assign(sw_.port_count(), false);
    in_flight_.assign(sw_.port_count(), std::nullopt);
    register_statistics();
    for (std::size_t p = 0; p < sw_.port_count(); ++p) write_port_statistics(static_cast<PortId>(p));
}

void AtmSwitchProcess::idle_exit() {
    const process::Interrupt& in = intrpt();
    intrpt_strm_ = in.strm;
    intrpt_code_ = in.code;
    is_transmit_ = in.type == IntrptType::Self && in.code >= intrpt_code::kPortTransmitDone &&
                   in.code < intrpt_code::kPortTransmitDone + static_cast<int>(sw_.port_count());
    transmit_port_ = is_transmit_ ? static_cast<PortId>(in.code - intrpt_code::kPortTransmitDone) : kNoPort;
    is_lookup_ = in.type == IntrptType::Self && in.code == intrpt_code::kLookupDone;
}

void AtmSwitchProcess::write_port_statistics(PortId p) {
    const std::size_t i = static_cast<std::size_t>(p);
    const PortQueues& q = sw_.queues(p);
    if (op_stat_valid(st_buf_pkts_[i])) (void)op_stat_write(st_buf_pkts_[i], static_cast<double>(q.used_cells()));
    if (op_stat_valid(st_buf_bytes_[i])) {
        (void)op_stat_write(st_buf_bytes_[i], static_cast<double>(q.used_cells()) * kCellOctets);
    }
}

void AtmSwitchProcess::start_port_if_idle(PortId p) {
    const std::size_t i = static_cast<std::size_t>(p);
    if (port_busy_[i]) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    auto pk = sw_.dequeue(p, now);
    if (!pk) return;
    const PortQueues& q = sw_.queues(p);
    if (op_stat_valid(st_qdelay_[i])) (void)op_stat_write(st_qdelay_[i], q.delay_mean());
    if (op_stat_valid(st_qdev_[i])) (void)op_stat_write(st_qdev_[i], q.delay_deviation());
    write_port_statistics(p);

    // The port clocks the cell out over one cell time and hands it to the link when the last
    // bit has gone, so a hop costs one cell time plus the propagation delay.
    in_flight_[i] = std::move(*pk);
    port_busy_[i] = true;
    (void)op_intrpt_schedule_self(now + sw_.cell_transmit_time(p),
                                  intrpt_code::kPortTransmitDone + static_cast<int>(p));
}

void AtmSwitchProcess::transmit_enter() {
    if (transmit_port_ == kNoPort) return;
    const std::size_t i = static_cast<std::size_t>(transmit_port_);
    port_busy_[i] = false;
    if (in_flight_[i].has_value()) {
        const SimTime now = op_sim_time().value_or(SimTime{});
        packet::Packet pk = std::move(*in_flight_[i]);
        in_flight_[i].reset();

        // Latency inside the switch: arrival on an input port to the last bit leaving an
        // output port.
        if (auto it = arrival_time_.find(pk.id()); it != arrival_time_.end()) {
            if (op_stat_valid(st_latency_[0])) (void)op_stat_write(st_latency_[0], (now - it->second).seconds());
            arrival_time_.erase(it);
        }
        if (op_stat_valid(st_sent_pkts_[i])) {
            (void)op_stat_write(st_sent_pkts_[i], 1.0);
            (void)op_stat_write(st_sent_pkts_[i], 0.0);
        }
        if (op_stat_valid(st_sent_bits_[i])) {
            (void)op_stat_write(st_sent_bits_[i], static_cast<double>(kCellBits));
            (void)op_stat_write(st_sent_bits_[i], 0.0);
        }
        const int out =
            (setup_ != nullptr && i < setup_->out_strm.size()) ? setup_->out_strm[i] : static_cast<int>(i);
        (void)op_pk_send(std::move(pk), out);
    }
    start_port_if_idle(transmit_port_);
}

std::uint32_t AtmSwitchProcess::cells_in_flight() const {
    std::uint32_t n = 0;
    for (const auto& c : in_flight_) {
        if (c.has_value()) ++n;
    }
    return n;
}

void AtmSwitchProcess::arrival_enter() {
    const int strm = intrpt_strm_;
    auto got = op_pk_get(strm);
    if (!got) return;
    packet::Packet pk = std::move(*got);
    const SimTime now = op_sim_time().value_or(SimTime{});

    // The input port is the port whose input stream this is.
    PortId in_port = kNoPort;
    if (setup_ != nullptr) {
        for (std::size_t p = 0; p < setup_->in_strm.size(); ++p) {
            if (setup_->in_strm[p] == strm) {
                in_port = static_cast<PortId>(p);
                break;
            }
        }
    }
    if (in_port == kNoPort) in_port = static_cast<PortId>(strm);

    const std::size_t ii = static_cast<std::size_t>(in_port);
    if (ii < st_rcvd_pkts_.size()) {
        if (op_stat_valid(st_rcvd_pkts_[ii])) {
            (void)op_stat_write(st_rcvd_pkts_[ii], 1.0);
            (void)op_stat_write(st_rcvd_pkts_[ii], 0.0);
        }
        if (op_stat_valid(st_rcvd_bits_[ii])) {
            (void)op_stat_write(st_rcvd_bits_[ii], static_cast<double>(kCellBits));
            (void)op_stat_write(st_rcvd_bits_[ii], 0.0);
        }
    }

    // Looking the connection up costs the switch's configured lookup time, and a VP lookup is
    // cheaper than a VC lookup. Until that time has passed the cell cannot be on an output queue,
    // so it waits here. `lookup_delay` existed and was tested as a getter, but nothing ever
    // charged it to a cell: a switch configured with `vc_lookup=6us` behaved exactly like one
    // configured with zero. With both delays zero - still the default - the cell is processed at
    // this instant and the behaviour is what it was.
    SimTime wait{};
    // Only ask when a lookup can cost something. Working out WHICH delay applies means reading
    // the cell header and finding the connection, and `arrive` is about to do both: on the
    // default configuration, where neither delay is set, that work would be pure overhead on
    // every cell.
    const SwitchDelays& ld = sw_.delays();
    if (ld.vc_lookup > SimTime{} || ld.vp_lookup > SimTime{}) {
        if (auto h = read_cell(pk)) wait = sw_.lookup_delay(in_port, h->vpi, h->vci);
    }
    if (wait <= SimTime{}) {
        process_cell(std::move(pk), in_port, now, now);
        return;
    }
    pending_.push_back(PendingLookup{std::move(pk), in_port, now, now + wait});
    (void)op_intrpt_schedule_self(now + wait, intrpt_code::kLookupDone);
}

void AtmSwitchProcess::lookup_done_enter() {
    if (pending_.empty()) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    // Every cell whose lookup has finished, in arrival order. One interrupt is scheduled per
    // cell, but a cheap VP lookup started later can finish before an expensive VC lookup started
    // earlier, so the n-th interrupt need not belong to the n-th cell: take whatever is due.
    // Arrival order is a fixed order, so this is the same sequence for any partitioning.
    std::vector<PendingLookup> due, keep;
    for (PendingLookup& p : pending_) {
        if (p.due <= now) {
            due.push_back(std::move(p));
        } else {
            keep.push_back(std::move(p));
        }
    }
    pending_ = std::move(keep);
    for (PendingLookup& p : due) process_cell(std::move(p.cell), p.in_port, p.arrived, now);
}

void AtmSwitchProcess::process_cell(packet::Packet cell, PortId in_port, SimTime arrived, SimTime now) {
    const std::size_t ii = static_cast<std::size_t>(in_port);
    const packet::PacketId pkid = cell.id();
    ArrivalResult r = sw_.arrive(in_port, std::move(cell), now);
    switch (r.action) {
        case CellAction::Queued:
            // The cell latency is measured from the moment the cell arrived on the input port,
            // the lookup included, not from the moment it reached a queue.
            arrival_time_.insert_or_assign(pkid, arrived);
            start_port_if_idle(r.out_port);
            write_port_statistics(r.out_port);
            break;
        case CellAction::DeliveredUp:
            // No AAL above a bare switch in this module: a terminating connection on a switch
            // means "hand it to the local control plane", which does not exist here, so the cell
            // is destroyed and the fact is logged once per connection by the drop counters.
            if (r.cell) (void)op_pk_destroy(*r.cell);
            break;
        default: {
            const std::size_t dp = r.out_port != kNoPort ? static_cast<std::size_t>(r.out_port) : ii;
            if (dp < st_drop_pkts_.size()) {
                if (op_stat_valid(st_drop_pkts_[dp])) {
                    (void)op_stat_write(st_drop_pkts_[dp], 1.0);
                    (void)op_stat_write(st_drop_pkts_[dp], 0.0);
                }
                if (op_stat_valid(st_drop_bits_[dp])) {
                    (void)op_stat_write(st_drop_bits_[dp], static_cast<double>(kCellBits));
                    (void)op_stat_write(st_drop_bits_[dp], 0.0);
                }
            }
            break;
        }
    }
    for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
        if (op_stat_valid(st_clr_[c])) {
            (void)op_stat_write(st_clr_[c], sw_.clr().ratio(static_cast<ServiceCategory>(c)));
        }
    }
}

}  // namespace netlab::atm
