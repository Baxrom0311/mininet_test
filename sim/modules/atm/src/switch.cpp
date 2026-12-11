#include "netlab/atm/switch.hpp"

#include "netlab/atm/formats.hpp"

namespace netlab::atm {

PortId AtmSwitch::add_port(SwitchPortConfig cfg) {
    const PortId id = static_cast<PortId>(ports_.size());
    Port p;
    p.cfg = std::move(cfg);
    p.q = PortQueues(p.cfg.queues);
    ports_.push_back(std::move(p));
    return id;
}

bool AtmSwitch::add_connection(ConnEntry e, SimTime start, std::uint32_t weight, bool allow_reserved_vci) {
    if (e.in_port < 0 || static_cast<std::size_t>(e.in_port) >= ports_.size()) return false;
    if (!e.terminates() && static_cast<std::size_t>(e.out_port) >= ports_.size()) return false;
    const std::int32_t ref = e.conn_ref;
    const ServiceCategory cat = e.category;
    const PortId out = e.out_port;
    const TrafficDescriptor td = e.contract;
    const UpcPolicy policy = e.policy;
    if (!table_.add(std::move(e), allow_reserved_vci)) return false;

    policers_.insert_or_assign(ref, Policer(td, policy, start));
    if (out != kNoPort) ports_[static_cast<std::size_t>(out)].q.add_vc(ref, cat, weight);
    if (!conn_index_.contains(ref)) {
        conn_index_.emplace(ref, conns_.size());
        ConnCounters c;
        c.conn_ref = ref;
        conns_.push_back(c);
    }
    return true;
}

AtmSwitch::ConnCounters* AtmSwitch::conn_counter(std::int32_t conn_ref) {
    auto it = conn_index_.find(conn_ref);
    return it == conn_index_.end() ? nullptr : &conns_[it->second];
}

SimTime AtmSwitch::lookup_delay(PortId in_port, std::uint32_t vpi, std::uint32_t vci) const {
    const ConnEntry* e = table_.find(in_port, vpi, vci);
    if (e != nullptr && e->vp_switched) return delays_.vp_lookup;
    return delays_.vc_lookup;
}

SimTime AtmSwitch::cell_transmit_time(PortId p) const {
    const double rate = ports_[static_cast<std::size_t>(p)].cfg.rate_bps;
    if (rate <= 0) return {};
    return SimTime::from_seconds(static_cast<double>(kCellBits) / rate);
}

ArrivalResult AtmSwitch::arrive(PortId in_port, packet::Packet cell, SimTime now) {
    ArrivalResult r;
    if (in_port < 0 || static_cast<std::size_t>(in_port) >= ports_.size()) {
        r.action = CellAction::DroppedUnknownVc;
        return r;
    }
    Port& ip = ports_[static_cast<std::size_t>(in_port)];
    auto h = read_cell(cell);
    if (!h) {
        r.action = CellAction::DroppedUnknownVc;
        ++ip.c.cells_dropped;
        ip.c.bits_dropped += kCellBits;
        return r;
    }

    // The line carried 53 octets, header included: that is what "received" counts.
    ++ip.c.cells_rcvd;
    ip.c.bits_rcvd += kCellBits;

    auto found = table_.resolve(in_port, h->vpi, h->vci);
    if (!found) {
        // A cell on a VC the switch knows nothing about is destroyed and - deliberately - is
        // NOT counted as a cell loss of any service class, because there is no class to charge
        // it to. The reference makes the same choice for the same reason (atm.md fact F3).
        r.action = found.error() == LookupError::NoConnection ? CellAction::DroppedUnknownVc
                                                             : CellAction::DroppedReleased;
        if (found.error() == LookupError::NoConnection) {
            ++ip.c.unknown_vc;
        } else {
            ++ip.c.released_vc;
        }
        ++ip.c.cells_dropped;
        ip.c.bits_dropped += kCellBits;
        return r;
    }
    const ConnEntry& e = **found;
    r.conn_ref = e.conn_ref;
    if (ConnCounters* cc = conn_counter(e.conn_ref)) ++cc->cells_in;
    // Offered on a known connection: the denominator of that class's cell loss ratio.
    clr_.offered(e.category);

    // Policing comes before switching: a cell the contract does not allow never reaches a queue.
    // Signalling, OAM and RM cells are exempt, the way the reference exempts them.
    if (pt_is_user(h->pt)) {
        auto pit = policers_.find(e.conn_ref);
        if (pit != policers_.end() && pit->second.enabled()) {
            switch (pit->second.assess(now, h->clp)) {
                case UpcStatus::Accepted: break;
                case UpcStatus::Tagged:
                    h->clp = Clp::Low;
                    r.tagged = true;
                    ++ip.c.upc_tags;
                    if (ConnCounters* cc = conn_counter(e.conn_ref)) ++cc->cells_tagged;
                    break;
                case UpcStatus::Discarded:
                    r.action = CellAction::DroppedUpc;
                    ++ip.c.upc_discards;
                    ++ip.c.cells_dropped;
                    ip.c.bits_dropped += kCellBits;
                    if (ConnCounters* cc = conn_counter(e.conn_ref)) ++cc->cells_dropped;
                    clr_.discarded(e.category);
                    return r;
            }
        }
    }

    CellHeader out_h = *h;
    const bool forwards = ConnTable::translate(e, out_h);
    (void)write_cell(cell, out_h);

    if (!forwards) {
        r.action = CellAction::DeliveredUp;
        r.cell = std::move(cell);
        if (ConnCounters* cc = conn_counter(e.conn_ref)) ++cc->cells_out;
        return r;
    }

    const PortId out = out_h.port;
    if (out < 0 || static_cast<std::size_t>(out) >= ports_.size()) {
        r.action = CellAction::DroppedNoOutPort;
        ++ip.c.cells_dropped;
        ip.c.bits_dropped += kCellBits;
        clr_.discarded(e.category);
        if (ConnCounters* cc = conn_counter(e.conn_ref)) ++cc->cells_dropped;
        return r;
    }
    r.out_port = out;

    Port& op = ports_[static_cast<std::size_t>(out)];
    const EnqueueResult q = op.q.enqueue(e.conn_ref, std::move(cell), now);
    r.efci_marked = q.efci_marked;
    switch (q.outcome) {
        case EnqueueOutcome::Queued:
            r.action = CellAction::Queued;
            return r;
        case EnqueueOutcome::DroppedFull: r.action = CellAction::DroppedBuffer; break;
        case EnqueueOutcome::DroppedEpd: r.action = CellAction::DroppedEpd; break;
        case EnqueueOutcome::DroppedPpd: r.action = CellAction::DroppedPpd; break;
        case EnqueueOutcome::NoSuchVc: r.action = CellAction::DroppedNoOutPort; break;
    }
    ++op.c.cells_dropped;
    op.c.bits_dropped += kCellBits;
    clr_.discarded(e.category);
    if (ConnCounters* cc = conn_counter(e.conn_ref)) ++cc->cells_dropped;
    return r;
}

std::optional<packet::Packet> AtmSwitch::dequeue(PortId p, SimTime now) {
    if (p < 0 || static_cast<std::size_t>(p) >= ports_.size()) return std::nullopt;
    Port& port = ports_[static_cast<std::size_t>(p)];
    auto pk = port.q.dequeue(now);
    if (!pk) return std::nullopt;
    ++port.c.cells_sent;
    port.c.bits_sent += kCellBits;
    if (auto h = read_cell(*pk)) {
        // The cell leaves on the connection it was translated onto; count it there.
        const ConnEntry* e = h->input_port >= 0
                                 ? table_.find(h->input_port, static_cast<std::uint32_t>(h->input_vpi),
                                               static_cast<std::uint32_t>(h->input_vci))
                                 : nullptr;
        if (e != nullptr) {
            if (ConnCounters* cc = conn_counter(e->conn_ref)) ++cc->cells_out;
        }
    }
    return pk;
}

}  // namespace netlab::atm
