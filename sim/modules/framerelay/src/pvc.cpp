#include "netlab/framerelay/pvc.hpp"

#include <algorithm>

namespace netlab::framerelay {

bool dlci_is_user(std::int32_t dlci) { return dlci >= kDlciUserMin && dlci <= kDlciUserMax; }

std::optional<TableErrc> SwitchTable::add(std::int32_t in_port, std::int32_t in_dlci, std::int32_t out_port,
                                          std::int32_t out_dlci) {
    if (in_port < 0 || out_port < 0) return TableErrc::PortOutOfRange;
    if (!dlci_is_user(in_dlci) || !dlci_is_user(out_dlci)) return TableErrc::DlciOutOfRange;
    const auto key = std::pair<std::int32_t, std::int32_t>{in_port, in_dlci};
    if (m_.find(key) != m_.end()) return TableErrc::Duplicate;
    m_.emplace(key, SwitchEntry{out_port, out_dlci});
    return std::nullopt;
}

std::optional<TableErrc> SwitchTable::add_bidirectional(std::int32_t a_port, std::int32_t a_dlci,
                                                        std::int32_t b_port, std::int32_t b_dlci) {
    if (auto e = add(a_port, a_dlci, b_port, b_dlci)) return e;
    if (auto e = add(b_port, b_dlci, a_port, a_dlci)) {
        // Leave the table as it was rather than half-built.
        m_.erase(std::pair<std::int32_t, std::int32_t>{a_port, a_dlci});
        return e;
    }
    return std::nullopt;
}

std::optional<SwitchEntry> SwitchTable::lookup(std::int32_t in_port, std::int32_t in_dlci) const {
    const auto it = m_.find(std::pair<std::int32_t, std::int32_t>{in_port, in_dlci});
    if (it == m_.end()) return std::nullopt;
    return it->second;
}

std::int64_t auto_byte_increment(const PvcRate& r) {
    const std::int64_t bc_bytes = static_cast<std::int64_t>(r.bc_bits / 8.0);
    return bc_bytes < 125 ? 125 : bc_bytes;
}

std::int64_t auto_traffic_limit(const PvcRate& r, std::int64_t byte_increment) {
    return byte_increment + static_cast<std::int64_t>(r.be_bits / 8.0);
}

}  // namespace netlab::framerelay
