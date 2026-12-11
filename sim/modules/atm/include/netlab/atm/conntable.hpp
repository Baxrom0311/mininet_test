#pragma once
// The connection table of an ATM switch: static PVCs and PVPs, VPI/VCI translation per port
// (sim/docs/atm.md section 5). No signalling - a connection exists because the model said so.
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/atm/gcra.hpp"
#include "netlab/atm/types.hpp"
#include "netlab/core/time.hpp"

namespace netlab::atm {

using PortId = std::int32_t;
inline constexpr PortId kNoPort = -1;

// Where a connection is in its life. A static PVC is InUse from the start; Released exists so
// that a scenario can take a connection down and see what the switch does with its cells, which
// the reference distinguishes from "never existed" (atm.md fact F3).
enum class ConnStatus : std::uint8_t { Unused = 0, InUse = 1, Released = 2 };

// One cross-connect entry: cells arriving on (in_port, vpi, vci) leave on (out_port, ...).
//
// VP-level switching rewrites only the VPI and passes every VCI inside that VP through, which is
// how a PVP works; VC-level switching rewrites both. The reference draws exactly this
// distinction (atm.md fact F11) and the `vp_switched` flag below is the same switch.
struct ConnEntry {
    PortId in_port = kNoPort;
    std::uint32_t in_vpi = 0;
    std::uint32_t in_vci = 0;  // ignored when vp_switched
    PortId out_port = kNoPort;
    std::uint32_t out_vpi = 0;
    std::uint32_t out_vci = 0;  // ignored when vp_switched
    bool vp_switched = false;
    ServiceCategory category = ServiceCategory::Ubr;
    TrafficDescriptor contract{};
    UpcPolicy policy{};
    ConnStatus status = ConnStatus::InUse;
    // Identifier the statistics are dimensioned by; the reference calls it the call reference.
    std::int32_t conn_ref = -1;
    std::string name;  // for diagnostics and the per-VC statistic annotation

    // A terminating connection: cells go up to the AAL rather than out of a port.
    bool terminates() const { return out_port == kNoPort; }
};

// Why a lookup failed, which is what decides what happens to the cell.
enum class LookupError : std::uint8_t { NoConnection, Released };

class ConnTable {
public:
    // Adds a cross-connect. Refuses a duplicate ingress key, a VPI/VCI out of range, and a VC
    // entry whose VCI is below 32 (reserved by the standard) unless `allow_reserved_vci`.
    bool add(ConnEntry e, bool allow_reserved_vci = false);

    // Longest-match-free lookup: a VC entry for (port, vpi, vci) wins over the VP entry for
    // (port, vpi). That order is what makes a switch able to terminate VCI 5 on a port whose VP
    // is otherwise cross-connected.
    const ConnEntry* find(PortId port, std::uint32_t vpi, std::uint32_t vci) const;
    ConnEntry* find_mut(PortId port, std::uint32_t vpi, std::uint32_t vci);

    // What a switch needs per arrival: the entry when it exists and is in use, else the reason.
    std::expected<const ConnEntry*, LookupError> resolve(PortId port, std::uint32_t vpi, std::uint32_t vci) const;

    // Applies the entry's translation to `h`, filling in the input_* fields first. Returns false
    // for an entry that terminates (no translation to do).
    static bool translate(const ConnEntry& e, CellHeader& h);

    std::size_t size() const { return entries_.size(); }
    const std::vector<ConnEntry>& entries() const { return entries_; }
    // Deterministic: the vector is in insertion order and the index maps are ordered.
    void set_status(std::int32_t conn_ref, ConnStatus s);

private:
    struct VcKey {
        PortId port;
        std::uint32_t vpi, vci;
        auto operator<=>(const VcKey&) const = default;
    };
    struct VpKey {
        PortId port;
        std::uint32_t vpi;
        auto operator<=>(const VpKey&) const = default;
    };

    std::vector<ConnEntry> entries_;
    std::map<VcKey, std::size_t> vc_;
    std::map<VpKey, std::size_t> vp_;
};

}  // namespace netlab::atm
