#pragma once
// The forwarding support of spec 8, 9 and 10: the arrival pipeline, destination resolution, the
// send decision, broadcast, fragmentation and reassembly. These are free functions over
// ModuleData, exactly as OPNET keeps them in its support file rather than in a process; every
// one of them must run inside a process invocation because they use the KP layer.
#include <cstdint>
#include <optional>

#include "netlab/packet/packet.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/ip/formats.hpp"
#include "netlab/ip/module_data.hpp"

namespace netlab::ip::fwd {

inline constexpr std::string_view kSegmentFormat = "ip_frag_segment";
// Registers `ip_frag_segment`, the carrier of a fragment's payload bits (see formats.hpp for why
// the payload itself rides along in a field).
void register_segment_format(packet::FormatRegistry& reg);

// ---- routing record plumbing -----------------------------------------------------------------
// Creates a record, installs an `ip_rte_ind_v4` ICI on `pk` and returns the record handle.
std::int64_t attach_record(ModuleData& md, packet::Packet& pk);
std::int64_t record_handle(const packet::Packet& pk);
RteInfo* record_of(ModuleData& md, const packet::Packet& pk);
// Removes the ICI from `pk`; destroys the record too unless `keep_record` is set.
void detach_record(ModuleData& md, packet::Packet& pk, bool keep_record = false);
// Copies the record of `from` into a new record attached to `to`.
std::int64_t copy_record(ModuleData& md, const packet::Packet& from, packet::Packet& to);

// ---- statistics ------------------------------------------------------------------------------
// A rate statistic is a sample followed by a zero at the same time (spec 17).
void write_rate(const process::Stathandle& h, double v);
// Writes the local and global `IP.Traffic Dropped` samples and destroys packet and record.
void discard(ModuleData& md, packet::Packet& pk, DropReason reason);

// ---- pipeline --------------------------------------------------------------------------------
enum class ArrivalResult : std::uint8_t { Accepted, Dropped };
// Spec 8: decides everything and records the decision in the routing record.
ArrivalResult packet_arrival(ModuleData& md, packet::Packet& pk, std::int32_t instrm);
// Spec 8.2, run after the processing delay.
void packet_send(ModuleData& md, packet::Packet pk);
// Spec 10.1/10.2.
void fragment_and_send(ModuleData& md, packet::Packet pk);
// Spec 9: fills next hop, output port, broadcast/higher-layer/destroy flags and drop reason.
void datagram_dest_get(ModuleData& md, const Dgram& d, RteInfo& rec);
// Spec 9.5.
netaddr::Ipv4Address src_address_determine(const ModuleData& md, const RteInfo& rec);

// Spec 11: hop statistics, reassembly, the ICMP demux, the end-to-end delay statistics and the
// send up to `ip_encap`.
//
// OPNET's routing child invokes the root process with the packet and the root does this work. Our
// process engine refuses a nested invocation of a process that is already running, and the root
// *is* running: the stream interrupt that brought the packet in was delivered to it. The work is
// therefore a free function the routing child calls directly, which is observably the same (it
// runs in the same event, in the same module, with the same statistics) and keeps the event count
// unchanged. Recorded as deviation 20.28.
void deliver_to_higher_layer(ModuleData& md, packet::Packet pk);

// ---- reassembly (spec 10.5) -------------------------------------------------------------------
// Returns the complete datagram when `pk` finished a payload, nullopt when more fragments are
// needed (in which case `pk` was consumed), or `pk` itself when it was never a fragment.
std::optional<packet::Packet> reassemble(ModuleData& md, packet::Packet pk);
// Discards every partial reassembly whose first insertion is 120 s or more in the past and
// re-arms the timer. Returns how many were flushed.
std::size_t reassembly_flush(ModuleData& md);
void reassembly_timer_arm(ModuleData& md);

// ---- ICMP error generation (our RFC mode, off by default; spec 15.6 / 20.1) -------------------
// Builds and injects an ICMP error for `offending` if `md.compat.rfc_icmp_errors` is set.
// Returns true when a message was generated.
bool icmp_error_send(ModuleData& md, const packet::Packet& offending, std::int32_t message_type,
                     std::int32_t code);

// ---- helpers the processes and the tests share -------------------------------------------------
// The PacketInfo the classifier and the policers see (spec 14.2); ports are read from the
// transport header when the payload carries one, else 0.
PacketInfo packet_info(const packet::Packet& pk, const Dgram& d, std::int32_t incoming_iface);
// Service time of the forwarding CPU for `pk` (spec 12.1).
SimTime cpu_service_time(const ModuleData& md, const packet::Packet& pk, bool labeled = false);
// False when `iface` is a real interface whose link has failed. The real model has a link object
// whose transmission pipeline destroys whatever is handed to a failed link; our streams have no
// link object, so the transmission points test this instead (deviation 20.25). The packet has
// already been counted by `IP.Traffic Sent`, exactly as in OPNET, and no drop is recorded.
bool link_transmits(const ModuleData& md, std::int32_t iface);

}  // namespace netlab::ip::fwd
