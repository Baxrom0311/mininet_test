#pragma once
// PVCs and the per-hop DLCI translation table.
//
// A DLCI is link-local: it names a PVC on one link only, and every switch along the PVC rewrites
// it. A switch therefore holds a map (incoming port, incoming DLCI) -> (outgoing port, outgoing
// DLCI), which is what `SwitchTable` is. A frame whose (port, DLCI) is not in the table is
// *discarded*: the reference writes a log entry, counts the frame in its residual-error-rate
// data and destroys it - it does not flood it, does not answer the sender and does not create
// the mapping (fact F5).
//
// The table is ordered (std::map), so every iteration over it - a diagnostic dump, a statistic
// registration loop - is in the same order in every partition and on every thread.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "netlab/framerelay/constants.hpp"
#include "netlab/framerelay/policer.hpp"

namespace netlab::framerelay {

// One hop of a PVC as seen by one switch.
struct SwitchEntry {
    std::int32_t out_port = -1;
    std::int32_t out_dlci = kDlciAutoAssign;
};

enum class TableErrc : std::uint8_t {
    DlciOutOfRange,  // not in [16, 1007]
    PortOutOfRange,  // negative
    Duplicate,       // (in_port, in_dlci) already mapped
};

class SwitchTable {
public:
    // Adds one direction of one hop. Refuses a duplicate key and an out-of-range DLCI or port.
    std::optional<TableErrc> add(std::int32_t in_port, std::int32_t in_dlci, std::int32_t out_port,
                                 std::int32_t out_dlci);
    // Both directions at once: (a_port, a_dlci) <-> (b_port, b_dlci).
    std::optional<TableErrc> add_bidirectional(std::int32_t a_port, std::int32_t a_dlci, std::int32_t b_port,
                                               std::int32_t b_dlci);

    // The outgoing (port, DLCI) for a frame that arrived on `in_port` with `in_dlci`, or
    // `nullopt` when there is no such PVC at this switch.
    std::optional<SwitchEntry> lookup(std::int32_t in_port, std::int32_t in_dlci) const;

    std::size_t size() const { return m_.size(); }
    bool empty() const { return m_.empty(); }
    // Ordered by (in_port, in_dlci).
    const std::map<std::pair<std::int32_t, std::int32_t>, SwitchEntry>& entries() const { return m_; }

private:
    std::map<std::pair<std::int32_t, std::int32_t>, SwitchEntry> m_;
};

// Whether a DLCI may be configured on a user PVC.
bool dlci_is_user(std::int32_t dlci);

// ---- the access (FRAD) side --------------------------------------------------------------------

// One PVC as the attached router sees it: the local DLCI it sends on, the port it leaves by, and
// the subscription-time parameters of the outgoing direction. The incoming direction's
// parameters are not policed locally - the far end polices its own traffic - so only the
// outgoing set is kept here.
struct AccessPvc {
    std::int32_t dlci = kDlciAutoAssign;
    std::int32_t port = 0;         // which of this node's FR ports the PVC leaves by
    PvcRate rate{};                // CIR, Bc, Be of the outgoing direction
    std::string name;              // for diagnostics and for the statistic display name
    bool traffic_shaping = false;  // shape (hold frames back) instead of policing (drop them)
    std::uint32_t shaping_queue_frames = 0;  // 0 = unbounded; the reference's VC Queue Size
    // Byte increment and traffic limit of the shaping mode, in bytes; -1 = auto-compute, which
    // is the reference's own rule: increment = max(Bc/8, 125), limit = increment + Be/8.
    std::int64_t byte_increment = -1;
    std::int64_t traffic_limit = -1;
};

// The byte increment the reference computes when the attribute is left on auto.
std::int64_t auto_byte_increment(const PvcRate& r);
// The traffic limit the reference computes when the attribute is left on auto.
std::int64_t auto_traffic_limit(const PvcRate& r, std::int64_t byte_increment);

}  // namespace netlab::framerelay
