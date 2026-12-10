#include "netlab/atm/conntable.hpp"

namespace netlab::atm {

bool ConnTable::add(ConnEntry e, bool allow_reserved_vci) {
    if (e.in_port < 0) return false;
    if (e.in_vpi > kMaxVpi) return false;
    if (!e.terminates() && e.out_vpi > kMaxVpi) return false;
    if (!e.vp_switched) {
        if (e.in_vci > kMaxVci) return false;
        if (!allow_reserved_vci && e.in_vci < kFirstUserVci) return false;
        // The egress key only has to make sense when the entry forwards: a terminating entry's
        // out_vpi / out_vci are never used.
        if (!e.terminates()) {
            if (e.out_vci > kMaxVci) return false;
            if (!allow_reserved_vci && e.out_vci < kFirstUserVci) return false;
        }
        if (vc_.contains(VcKey{e.in_port, e.in_vpi, e.in_vci})) return false;
    } else {
        if (vp_.contains(VpKey{e.in_port, e.in_vpi})) return false;
    }
    const std::size_t idx = entries_.size();
    if (e.vp_switched) {
        vp_.emplace(VpKey{e.in_port, e.in_vpi}, idx);
    } else {
        vc_.emplace(VcKey{e.in_port, e.in_vpi, e.in_vci}, idx);
    }
    entries_.push_back(std::move(e));
    return true;
}

const ConnEntry* ConnTable::find(PortId port, std::uint32_t vpi, std::uint32_t vci) const {
    if (auto it = vc_.find(VcKey{port, vpi, vci}); it != vc_.end()) return &entries_[it->second];
    if (auto it = vp_.find(VpKey{port, vpi}); it != vp_.end()) return &entries_[it->second];
    return nullptr;
}

ConnEntry* ConnTable::find_mut(PortId port, std::uint32_t vpi, std::uint32_t vci) {
    return const_cast<ConnEntry*>(find(port, vpi, vci));
}

std::expected<const ConnEntry*, LookupError> ConnTable::resolve(PortId port, std::uint32_t vpi,
                                                                std::uint32_t vci) const {
    const ConnEntry* e = find(port, vpi, vci);
    if (e == nullptr) return std::unexpected(LookupError::NoConnection);
    if (e->status != ConnStatus::InUse) return std::unexpected(LookupError::Released);
    return e;
}

bool ConnTable::translate(const ConnEntry& e, CellHeader& h) {
    // Record where the cell came from before the header is overwritten: once VPI/VCI are
    // rewritten there is no other way back to the ingress key.
    h.input_port = e.in_port;
    h.input_vpi = static_cast<std::int32_t>(h.vpi);
    h.input_vci = static_cast<std::int32_t>(h.vci);
    if (e.terminates()) return false;
    h.vpi = e.out_vpi;
    if (!e.vp_switched) h.vci = e.out_vci;
    h.port = e.out_port;
    return true;
}

void ConnTable::set_status(std::int32_t conn_ref, ConnStatus s) {
    for (ConnEntry& e : entries_) {
        if (e.conn_ref == conn_ref) e.status = s;
    }
}

}  // namespace netlab::atm
