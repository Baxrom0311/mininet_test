#pragma once
// AAL5 segmentation and reassembly (sim/docs/atm.md section 4).
//
// Everything here is a plain class with no kernel dependency, so the padding arithmetic and the
// reassembly rules are unit-testable against hand-computed numbers.
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "netlab/atm/formats.hpp"
#include "netlab/atm/types.hpp"
#include "netlab/core/time.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::atm {

// ---- the arithmetic --------------------------------------------------------------------------
// The CPCS-PDU is the SDU, 0..47 octets of PAD and the 8-octet trailer, padded so that the whole
// PDU is a multiple of 48 octets. Expressed the way the reference expresses it (atm.md fact F5):
//     data = sdu + 8;  total = (data % 48 == 0) ? data : (data / 48 + 1) * 48
struct Aal5Sizing {
    std::uint32_t sdu_octets = 0;
    std::uint32_t pdu_octets = 0;   // SDU + PAD + trailer, a multiple of 48
    std::uint32_t pad_octets = 0;   // 0..47
    std::uint32_t cells = 0;        // pdu_octets / 48
};
Aal5Sizing aal5_sizing(std::uint32_t sdu_octets);

// The inverse check a receiver can make: a run of `cells` cells can only have carried an SDU of
// `length` octets when  8 + length <= 48*cells < 8 + length + 48. This is the real AAL5 length
// check and it is what detects a lost cell, since losing k >= 1 cells shortens the run by 48k
// while the valid window is only 48 octets wide.
bool aal5_length_consistent(std::uint32_t length_octets, std::uint32_t cells);

// ---- segmentation ----------------------------------------------------------------------------
struct Aal5SendOptions {
    std::uint32_t cpcs_uu = 0;
    std::uint32_t cpi = 0;
};

// Builds the CPCS-PDU that carries `sdu`. The PDU's own size is the padded total, so its total
// size is exactly `cells * 424` bits once it is split into cells, and the `length` field holds
// the SDU's octet count. Returns an invalid packet when the SDU is larger than 65535 octets or
// its size is not a whole number of octets.
packet::Packet aal5_build_pdu(packet::PacketIdGenerator& ids, SimTime now,
                              const std::shared_ptr<const packet::Format>& pdu_fmt, packet::Packet sdu,
                              const Aal5SendOptions& opt, Aal5Sizing* sizing_out = nullptr);

// Splits `pdu` into cells on (vpi, vci). Every cell carries the PDU handle (copy-on-write, so
// nothing is duplicated) and the last cell has the AUU bit of its payload type set.
std::vector<packet::Packet> aal5_segment(packet::PacketIdGenerator& ids, SimTime now,
                                         const std::shared_ptr<const packet::Format>& cell_fmt,
                                         const packet::Packet& pdu, std::uint32_t vpi, std::uint32_t vci,
                                         Clp clp = Clp::High);

// ---- reassembly ------------------------------------------------------------------------------
enum class ReassemblyOutcome : std::uint8_t {
    Pending,        // the cell was taken in, the PDU is not finished
    Delivered,      // the PDU closed and passed its checks
    LengthError,    // the PDU closed but the cell count does not match the length field
    CrcError,       // the PDU closed, lengths agree, the CRC does not
    OversizedDrop,  // the run grew past the largest PDU AAL5 can carry; discarded
    NotUserCell,    // not an AAL5 user cell (OAM / RM): the reassembler ignored it
};

struct ReassemblyResult {
    ReassemblyOutcome outcome = ReassemblyOutcome::Pending;
    std::optional<packet::Packet> sdu;  // set only for Delivered
    std::uint32_t cells = 0;            // cells in the closed run (0 while Pending)
    std::uint32_t length = 0;           // the PDU's length field (closed runs only)
};

// One reassembly context per incoming VC. Holds no packets other than the in-flight PDU handle,
// so a dropped PDU costs nothing.
class Aal5Reassembler {
public:
    // The reference arms a 600-second timed flush on its reassembly buffer (atm.md fact F8); that
    // is the default here. SimTime::max() disables the timer.
    explicit Aal5Reassembler(SimTime timeout = SimTime::from_seconds(600.0)) : timeout_(timeout) {}

    // Takes one cell. `now` drives the idle timer: a partial run that has been idle for longer
    // than the timeout is discarded before this cell is taken in (counted in timeouts()).
    ReassemblyResult accept(const packet::Packet& cell, SimTime now);

    // Discards any partial run (what the reference's timed flush does when it fires).
    bool flush();

    bool in_progress() const { return cells_ != 0; }
    std::uint32_t partial_cells() const { return cells_; }
    SimTime last_cell_time() const { return last_; }

    std::uint64_t delivered() const { return delivered_; }
    std::uint64_t length_errors() const { return length_errors_; }
    std::uint64_t crc_errors() const { return crc_errors_; }
    std::uint64_t timeouts() const { return timeouts_; }
    std::uint64_t oversized() const { return oversized_; }
    // Cells that belonged to a PDU that was discarded for any reason.
    std::uint64_t cells_discarded() const { return cells_discarded_; }

    SimTime timeout() const { return timeout_; }
    void set_timeout(SimTime t) { timeout_ = t; }

private:
    void reset();

    SimTime timeout_;
    SimTime last_{};
    std::uint32_t cells_ = 0;
    std::optional<packet::Packet> pdu_;  // handle from the most recent cell of the run
    std::uint64_t delivered_ = 0, length_errors_ = 0, crc_errors_ = 0, timeouts_ = 0, oversized_ = 0;
    std::uint64_t cells_discarded_ = 0;
};

// Recomputes the CRC-32 a sender would have written over `sdu` and the first four trailer octets,
// and compares it with the PDU's `crc` field. Returns nullopt when the PDU carries no computed
// CRC (field 0 and no serialisable SDU), which is the normal case here and always the case in
// the reference.
std::optional<bool> aal5_crc_ok(const packet::Packet& pdu);

}  // namespace netlab::atm
