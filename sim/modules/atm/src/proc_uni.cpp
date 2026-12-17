// `atm_uni`: the AAL5 service and the single ATM port of an attached host
// (sim/docs/atm.md section 8.2).
//
// The host does not police its own output - usage parameter control belongs to the network side
// of the UNI, and that is where this module puts it (the switch process). What the host does do
// is serialise: its port is a server clocking one cell at a time, so a burst of cells from one
// SDU leaves at the line rate rather than all at once, which is what makes the network's GCRA
// see a realistic arrival pattern.
#include <format>

#include "netlab/atm/attributes.hpp"
#include "netlab/atm/processes.hpp"

namespace netlab::atm {

using namespace netlab::process::kp;
using process::IntrptType;
using process::Stathandle;

const process::FsmDef& AtmUniProcess::fsm() const {
    static const process::FsmDef def = [] {
        process::FsmDef d;
        d.model = std::string(model::atm_uni);
        // atm.md section 15: the port queue block, the mapping switch, the
        // reassembly timeout and the two AAL5 trailer octets.
        d.attributes = attr::uni_attribute_defs();
        d.initial = "init";
        d.states = {
            {"init", true, "init", "", "the port, the connections and the reassembly contexts"},
            {"idle", false, "", "idle_exit", "the absorbing state: every invocation lands here"},
            {"segment", true, "from_higher", "", "an SDU from above: build the CPCS-PDU and segment it"},
            {"reassemble", true, "from_line", "", "a cell from the line: reassemble, deliver on the AUU cell"},
            {"transmit", true, "transmit", "", "the port finished a cell: clock out the next one"},
        };
        d.transitions = {
            {"init", "idle", "default", "", "tr_0"},
            {"idle", "transmit", "TX_DONE", "", "tr_1"},
            {"idle", "segment", "FROM_HIGHER", "", "tr_2"},
            {"idle", "reassemble", "FROM_LINE", "", "tr_3"},
            {"idle", "idle", "default", "", "tr_4"},
            {"segment", "idle", "default", "", "tr_5"},
            {"reassemble", "idle", "default", "", "tr_6"},
            {"transmit", "idle", "default", "", "tr_7"},
        };
        d.intrpts.begsim = true;
        // Our own state, in our own names and types -- the convention is in
        // sim/docs/model-authoring.md: this field describes what the class actually holds,
        // never a transliteration of the reference's declarations.
        d.state_vars = {"std::shared_ptr<const HostSetup> setup_",
                        "PortQueues q_",
                        "std::map<std::int32_t, Policer> policers_",
                        "std::map<std::pair<std::uint32_t, std::uint32_t>, Aal5Reassembler> rsm_",
                        "std::shared_ptr<const packet::Format> cell_fmt_, pdu_fmt_",
                        "std::optional<packet::Packet> in_flight_",
                        "bool busy_",
                        "std::uint64_t sdus_sent_, reassembly_errors_",
                        "DelayAccumulator cell_delay_, aal5_delay_",
                        "std::array<DelayAccumulator, kServiceCategoryCount> class_delay_",
                        "process::Stathandle st_cell_delay_, gst_cell_delay_",
                        "std::array<process::Stathandle, kServiceCategoryCount> st_class_delay_, gst_class_delay_",
                        "std::map<std::pair<std::uint32_t, std::uint32_t>, ServiceCategory> in_class_"};
        d.temp_vars = {"int intrpt_strm_, intrpt_code_",
                       "bool is_transmit_"};
        d.doc = "AAL5 segmentation and reassembly over one ATM port.";
        return d;
    }();
    return def;
}

void AtmUniProcess::bind(process::Binder& b) {
    b.exec("init", &AtmUniProcess::init_enter);
    b.exec("idle_exit", &AtmUniProcess::idle_exit);
    b.exec("from_higher", &AtmUniProcess::from_higher_enter);
    b.exec("from_line", &AtmUniProcess::from_line_enter);
    b.exec("transmit", &AtmUniProcess::transmit_enter);
    b.cond("TX_DONE", &AtmUniProcess::cond_transmit);
    b.cond("FROM_HIGHER", &AtmUniProcess::cond_from_higher);
    b.cond("FROM_LINE", &AtmUniProcess::cond_from_line);
}

bool AtmUniProcess::cond_transmit() { return is_transmit_; }
bool AtmUniProcess::cond_from_higher() {
    return setup_ != nullptr && intrpt().type == IntrptType::Stream && intrpt_strm_ == setup_->higher_in_strm;
}
bool AtmUniProcess::cond_from_line() {
    return setup_ != nullptr && intrpt().type == IntrptType::Stream && intrpt_strm_ == setup_->line_in_strm;
}

void AtmUniProcess::init_enter() {
    setup_ = host_setup_of(module().network(), module().objid());
    if (setup_ == nullptr) return;
    // As in `atm_switch`: the published interface is read over the setup before it is used.
    if (HostSetup adjusted = *setup_; true) {
        attr::apply_uni_overrides(module().objid(), adjusted);
        setup_ = std::make_shared<const HostSetup>(std::move(adjusted));
    }
    // The formats are registered before the run, by `register_models` (which `AtmBuilder` and the
    // scenario loader both call). This executive used to call `register_formats` again, and that
    // is a latent data race: `init_enter` runs as a begin-simulation EVENT, so two hosts in
    // different partitions reach it concurrently at t = 0, and `packet::FormatRegistry` is a plain
    // vector plus map with no locking. It never fired only because the formats were always there
    // already and the call stopped at `find`. Reading is safe; writing from inside the run is not,
    // so the write is gone and a missing format is reported instead of repaired.
    cell_fmt_ = module().network().formats().find(fmt_name::cell);
    pdu_fmt_ = module().network().formats().find(fmt_name::aal5_cpcs_pdu);
    if (cell_fmt_ == nullptr || pdu_fmt_ == nullptr) {
        module().network().log_at(module(),
                                  "ATM: the cell or AAL5 format is not registered; call "
                                  "netlab::atm::register_models before the run");
    }

    q_ = PortQueues(setup_->port.queues);
    for (const HostConnection& c : setup_->connections) {
        q_.add_vc(c.conn_ref, c.category, c.weight);
    }
    for (const HostTermination& t : setup_->terminating) {
        const auto key = std::make_pair(t.vpi, t.vci);
        rsm_.emplace(key, Aal5Reassembler(setup_->reassembly_timeout));
        in_class_.emplace(key, t.category);
    }

    auto reg = [](std::string_view name, process::StatScope scope) {
        auto h = op_stat_reg(name, OPC_STAT_INDEX_NONE, scope);
        return h ? *h : Stathandle{};
    };
    st_cell_delay_ = reg(stat::cell_delay, OPC_STAT_LOCAL);
    st_cdv_ = reg(stat::cell_delay_variation, OPC_STAT_LOCAL);
    st_aal5_delay_ = reg(stat::aal5_delay, OPC_STAT_LOCAL);
    st_aal5_dv_ = reg(stat::aal5_delay_variation, OPC_STAT_LOCAL);
    gst_cell_delay_ = reg(stat::cell_delay, OPC_STAT_GLOBAL);
    gst_cdv_ = reg(stat::cell_delay_variation, OPC_STAT_GLOBAL);
    gst_aal5_delay_ = reg(stat::aal5_delay, OPC_STAT_GLOBAL);
    gst_aal5_dv_ = reg(stat::aal5_delay_variation, OPC_STAT_GLOBAL);
    for (std::size_t c = 0; c < kServiceCategoryCount; ++c) {
        st_class_delay_[c] = reg(stat::class_cell_delay[c], OPC_STAT_LOCAL);
        st_class_cdv_[c] = reg(stat::class_cell_delay_variation[c], OPC_STAT_LOCAL);
        gst_class_delay_[c] = reg(stat::class_cell_delay[c], OPC_STAT_GLOBAL);
        gst_class_cdv_[c] = reg(stat::class_cell_delay_variation[c], OPC_STAT_GLOBAL);
    }
}

void AtmUniProcess::idle_exit() {
    const process::Interrupt& in = intrpt();
    intrpt_strm_ = in.strm;
    intrpt_code_ = in.code;
    is_transmit_ = in.type == IntrptType::Self && in.code == intrpt_code::kPortTransmitDone;
}

const HostConnection* AtmUniProcess::connection_for(const packet::Packet& sdu) const {
    if (setup_ == nullptr || setup_->connections.empty()) return nullptr;
    // The destination the higher layer asked for, when it said so. IP writes the chosen next hop
    // into the datagram, so the mapping is next hop -> VC, which is what classical IP over ATM
    // resolves with ARP and what the reference's example resolves from a static table.
    //
    // Three things this has to get right, and the first version got none of them:
    //  * the datagram field is unsigned, but the same attribute on an ICI is written as a signed
    //    64-bit value, so both kinds are read. Asking a signed attribute for an unsigned value
    //    fails in this packet module, which made the whole ICI branch unreachable.
    //  * the ICI is consulted whether or not the SDU has a format of its own. The old condition
    //    only looked at it for a formatless SDU, which is not where a next hop ever arrives.
    //  * the unspecified address is "no next hop", not a hop of 0.0.0.0. Otherwise a datagram
    //    with no chosen next hop matches any connection whose next hop was never configured,
    //    ahead of the host's declared default - a silent send on a VC nobody chose.
    std::optional<netaddr::Ipv4Address> next;
    auto take = [&next](std::uint64_t v) {
        const std::uint32_t a = static_cast<std::uint32_t>(v);
        if (a != 0) next = netaddr::Ipv4Address(a);
    };
    if (auto v = sdu.get_uint("next_addr"); v) take(*v);
    if (!next) {
        if (auto v = sdu.get_int("next_addr"); v) take(static_cast<std::uint64_t>(*v));
    }
    if (!next) {
        if (const packet::Ici* ici = sdu.ici(); ici != nullptr) {
            if (auto v = ici->get_int("next_addr"); v) take(static_cast<std::uint64_t>(*v));
            if (!next) {
                if (auto v = ici->get_uint("next_addr"); v) take(*v);
            }
        }
    }
    if (next) {
        for (const HostConnection& c : setup_->connections) {
            if (c.next_hop == *next) return &c;
        }
    }
    for (const HostConnection& c : setup_->connections) {
        if (c.is_default) return &c;
    }
    if (setup_->strict_mapping) return nullptr;
    return &setup_->connections.front();
}

void AtmUniProcess::start_if_idle() {
    if (busy_ || setup_ == nullptr) return;
    const SimTime now = op_sim_time().value_or(SimTime{});
    auto pk = q_.dequeue(now);
    if (!pk) return;
    // The line is a serialiser: hold the cell for one cell time, then hand it over. The cell
    // reaches the far end one cell time plus one propagation delay after this instant.
    in_flight_ = std::move(*pk);
    busy_ = true;
    const double rate = setup_->port.rate_bps;
    const SimTime tx = rate > 0 ? SimTime::from_seconds(static_cast<double>(kCellBits) / rate) : SimTime{};
    (void)op_intrpt_schedule_self(now + tx, intrpt_code::kPortTransmitDone);
}

void AtmUniProcess::transmit_enter() {
    busy_ = false;
    if (in_flight_.has_value() && setup_ != nullptr) {
        ++cells_sent_;
        (void)op_pk_send(std::move(*in_flight_), setup_->line_out_strm);
        in_flight_.reset();
    }
    start_if_idle();
}

void AtmUniProcess::from_higher_enter() {
    if (setup_ == nullptr) return;
    auto got = op_pk_get(setup_->higher_in_strm);
    if (!got) return;
    packet::Packet sdu = std::move(*got);
    const SimTime now = op_sim_time().value_or(SimTime{});

    const HostConnection* c = connection_for(sdu);
    if (c == nullptr || cell_fmt_ == nullptr || pdu_fmt_ == nullptr) {
        if (c == nullptr) ++sdus_unroutable_;
        (void)op_pk_destroy(sdu);
        return;
    }
    packet::PacketIdGenerator& ids = module().network().packet_ids(module().partition());
    packet::Packet pdu = aal5_build_pdu(ids, now, pdu_fmt_, std::move(sdu), setup_->aal5);
    if (!pdu.valid()) {
        // An SDU the CPCS-PDU cannot carry - over 65535 octets, because the Length field is 16
        // bits wide. It is dropped, and it is counted: dropping a jumbo datagram with no trace
        // at all is how a scenario comes to show throughput that quietly went missing.
        ++sdus_oversized_;
        return;
    }
    auto cells = aal5_segment(ids, now, cell_fmt_, pdu, c->vpi, c->vci);
    ++sdus_sent_;
    for (packet::Packet& cell : cells) {
        const EnqueueResult r = q_.enqueue(c->conn_ref, std::move(cell), now);
        (void)r;
    }
    start_if_idle();
}

void AtmUniProcess::from_line_enter() {
    if (setup_ == nullptr) return;
    auto got = op_pk_get(setup_->line_in_strm);
    if (!got) return;
    packet::Packet cell = std::move(*got);
    const SimTime now = op_sim_time().value_or(SimTime{});
    ++cells_received_;

    auto h = read_cell(cell);
    if (!h) {
        (void)op_pk_destroy(cell);
        return;
    }

    // Cell transfer delay, measured from the moment the sending AAL created the cell. This is
    // the quantity the reference calls `ATM.Cell Delay (sec)`; the running *variance* of it is
    // what the reference calls `ATM.Cell Delay Variation` (see DelayAccumulator::variation).
    const double ctd = (now - cell.creation_time()).seconds();
    cell_delay_.add(ctd);
    const double cdv = cell_delay_.variation();
    if (op_stat_valid(st_cell_delay_)) (void)op_stat_write(st_cell_delay_, ctd);
    if (op_stat_valid(gst_cell_delay_)) (void)op_stat_write(gst_cell_delay_, ctd);
    if (op_stat_valid(st_cdv_)) (void)op_stat_write(st_cdv_, cdv);
    if (op_stat_valid(gst_cdv_)) (void)op_stat_write(gst_cdv_, cdv);

    const auto key = std::make_pair(h->vpi, h->vci);
    ServiceCategory cat = ServiceCategory::Ubr;
    if (auto it = in_class_.find(key); it != in_class_.end()) cat = it->second;
    const std::size_t ci = static_cast<std::size_t>(cat);
    class_delay_[ci].add(ctd);
    const double class_cdv = class_delay_[ci].variation();
    if (op_stat_valid(st_class_delay_[ci])) (void)op_stat_write(st_class_delay_[ci], ctd);
    if (op_stat_valid(gst_class_delay_[ci])) (void)op_stat_write(gst_class_delay_[ci], ctd);
    if (op_stat_valid(st_class_cdv_[ci])) (void)op_stat_write(st_class_cdv_[ci], class_cdv);
    if (op_stat_valid(gst_class_cdv_[ci])) (void)op_stat_write(gst_class_cdv_[ci], class_cdv);

    auto rit = rsm_.find(key);
    if (rit == rsm_.end()) {
        // A cell on a VC this host does not terminate. It is destroyed; nothing is reassembled
        // and - like the reference - no cell-loss statistic of any class is touched, because
        // there is no connection to charge it to.
        (void)op_pk_destroy(cell);
        return;
    }
    ReassemblyResult r = rit->second.accept(cell, now);
    (void)op_pk_destroy(cell);
    switch (r.outcome) {
        case ReassemblyOutcome::Delivered: {
            packet::Packet sdu = std::move(*r.sdu);
            const double ete = (now - sdu.creation_time()).seconds();
            aal5_delay_.add(ete);
            const double ete_var = aal5_delay_.variation();
            if (op_stat_valid(st_aal5_delay_)) (void)op_stat_write(st_aal5_delay_, ete);
            if (op_stat_valid(gst_aal5_delay_)) (void)op_stat_write(gst_aal5_delay_, ete);
            if (op_stat_valid(st_aal5_dv_)) (void)op_stat_write(st_aal5_dv_, ete_var);
            if (op_stat_valid(gst_aal5_dv_)) (void)op_stat_write(gst_aal5_dv_, ete_var);
            ++sdus_delivered_;
            (void)op_pk_send(std::move(sdu), setup_->higher_out_strm);
            break;
        }
        case ReassemblyOutcome::LengthError:
        case ReassemblyOutcome::CrcError:
        case ReassemblyOutcome::OversizedDrop:
            ++reassembly_errors_;
            module().network().log_at(module(), std::format("ATM: AAL5 PDU discarded on VPI {} VCI {} after {} cells",
                                                            h->vpi, h->vci, r.cells));
            break;
        case ReassemblyOutcome::Pending:
        case ReassemblyOutcome::NotUserCell: break;
    }
}

void register_models(process::Network& net) {
    register_formats(net.formats());
    if (net.models().find(model::atm_switch) == nullptr) {
        (void)net.models().add<AtmSwitchProcess>(std::string(model::atm_switch));
    }
    if (net.models().find(model::atm_uni) == nullptr) {
        (void)net.models().add<AtmUniProcess>(std::string(model::atm_uni));
    }
}

}  // namespace netlab::atm
