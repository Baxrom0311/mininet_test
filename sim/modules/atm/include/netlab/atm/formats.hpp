#pragma once
// Packet and ICI formats of the ATM module (sim/docs/atm.md section 2).
//
// Mapping note, the same deviation the ip module records for `ip_dgram_v4`: the reference keeps
// the whole 5-octet cell header in ONE 40-bit *structure* field and the 48-octet payload in a
// second, fixed-width *information* field, with the encapsulated segment hanging off a third
// field of size 0. Our packet module has no structure fields, so each header field is a named
// field of declared width (4 + 8 + 16 + 3 + 1 + 8 = 40 bits) and the segment lives in a
// Packet-kind field. The cell's own size is then set explicitly to 424 bits, which is the one
// number any link, queue or statistic observes - the same total the reference charges.
#include <cstdint>
#include <optional>
#include <string_view>

#include "netlab/atm/types.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"

namespace netlab::atm {

namespace fmt_name {
inline constexpr std::string_view cell = "atm_cell";
inline constexpr std::string_view aal5_cpcs_pdu = "atm_aal5_cpcs_pdu";
inline constexpr std::string_view rm_cell = "atm_rm_cell";
// ICI formats.
inline constexpr std::string_view conn_ici = "atm_conn_ici";
inline constexpr std::string_view aal_ici = "atm_aal_ici";
}  // namespace fmt_name

namespace cell_fd {
inline constexpr std::string_view gfc = "gfc";
inline constexpr std::string_view vpi = "vpi";
inline constexpr std::string_view vci = "vci";
inline constexpr std::string_view pt = "pt";
inline constexpr std::string_view clp = "clp";
inline constexpr std::string_view hec = "hec";
inline constexpr std::string_view port = "port";
inline constexpr std::string_view input_vpi = "input_vpi";
inline constexpr std::string_view input_vci = "input_vci";
inline constexpr std::string_view input_port = "input_port";
inline constexpr std::string_view payload = "payload";
}  // namespace cell_fd

namespace aal5_fd {
inline constexpr std::string_view payload = "payload";
inline constexpr std::string_view uu = "uu";      // CPCS-UU
inline constexpr std::string_view cpi = "cpi";    // common part indicator
inline constexpr std::string_view length = "length";
inline constexpr std::string_view crc = "crc";    // CRC-32
}  // namespace aal5_fd

namespace rm_fd {
inline constexpr std::string_view dir = "dir";        // 0 forward, 1 backward
inline constexpr std::string_view bn = "bn";          // backwards notification
inline constexpr std::string_view ci = "ci";          // congestion indication
inline constexpr std::string_view ni = "ni";          // no increase
inline constexpr std::string_view er = "er";          // explicit rate, cells/s
inline constexpr std::string_view ccr = "ccr";        // current cell rate, cells/s
inline constexpr std::string_view mcr = "mcr";        // minimum cell rate, cells/s
}  // namespace rm_fd

// Registers every format above in `reg`. Idempotent: a format already present is kept.
void register_formats(packet::FormatRegistry& reg);

// ---- typed cell construction / inspection ----------------------------------------------------
// Builds a 53-octet cell carrying `segment` (which may be an invalid Packet for an empty cell).
// The own size is set to kCellBits, so the cell's total size is 424 bits whatever the segment
// says it weighs: the cell is the charged unit, not its contents.
packet::Packet make_cell(packet::PacketIdGenerator& ids, SimTime now,
                         const std::shared_ptr<const packet::Format>& fmt, const CellHeader& h,
                         packet::Packet segment);

// Reads the header of a cell. Returns nullopt when `pk` is not a cell of `fmt_name::cell`.
std::optional<CellHeader> read_cell(const packet::Packet& pk);
// Writes `h` back into `pk`. False when `pk` is not a cell.
bool write_cell(packet::Packet& pk, const CellHeader& h);

// True when `pk`'s format is the ATM cell format.
bool is_cell(const packet::Packet& pk);

}  // namespace netlab::atm
