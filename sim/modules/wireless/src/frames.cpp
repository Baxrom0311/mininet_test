#include "netlab/wireless/frames.hpp"

#include <cmath>
#include <string>

namespace netlab::wireless {

using packet::FieldDef;
using packet::FormatDef;

std::string_view to_string(FrameType t) {
    switch (t) {
        case FrameType::Beacon: return "beacon";
        case FrameType::Action: return "action";
        case FrameType::Rts: return "rts";
        case FrameType::Cts: return "cts";
        case FrameType::Ack: return "ack";
        case FrameType::Data: return "data";
        case FrameType::None: return "none";
    }
    return "unknown";
}

bool is_control(FrameType t) {
    return t == FrameType::Rts || t == FrameType::Cts || t == FrameType::Ack;
}

bool is_management(FrameType t) { return t == FrameType::Beacon || t == FrameType::Action; }

FormatDef wlan_mac_format() {
    FormatDef d;
    d.name = std::string(fmt_name::kWlanMac);
    d.fields = {
        FieldDef::uint_(std::string(fd::kPlcp), 57),
        FieldDef::uint_(std::string(fd::kType), 6),
        // The 186-bit MAC header, field by field.
        FieldDef::uint_(std::string(fd::kProtocolVersion), 2),
        FieldDef::uint_(std::string(fd::kToDs), 1),
        FieldDef::uint_(std::string(fd::kFromDs), 1),
        FieldDef::uint_(std::string(fd::kMoreFrag), 1),
        FieldDef::uint_(std::string(fd::kRetry), 1),
        FieldDef::uint_(std::string(fd::kPwrMgt), 1),
        FieldDef::uint_(std::string(fd::kMoreData), 1),
        FieldDef::uint_(std::string(fd::kWep), 1),
        FieldDef::uint_(std::string(fd::kOrder), 1),
        FieldDef::uint_(std::string(fd::kDuration), 16),
        FieldDef::int_(std::string(fd::kAddress1), 48),
        FieldDef::int_(std::string(fd::kAddress2), 48),
        FieldDef::int_(std::string(fd::kAddress3), 48),
        FieldDef::uint_(std::string(fd::kSequenceControl), 16),
        FieldDef::uint_(std::string(fd::kFcs), 32),
        // Beacon body components (present only in a beacon; they cost nothing when unset
        // because the frame's charged size is set explicitly).
        FieldDef::real(std::string(fd::kBeaconTimestamp)),
        FieldDef::real(std::string(fd::kBeaconInterval)),
        // Simulation-only bookkeeping, width 0 = adds nothing to the size.
        FieldDef::int_(std::string(fd::kAccept), 0),
        FieldDef::uint_(std::string(fd::kDataPacketId), 0),
        FieldDef::int_(std::string(fd::kProtocolType), 0),
        FieldDef::int_(std::string(fd::kOriginAddr), 0),
        FieldDef::uint_(std::string(fd::kAssociation), 0),
        FieldDef::uint_(std::string(fd::kMsduId), 0),
        FieldDef::uint_(std::string(fd::kMsduBits), 0),
        FieldDef::real(std::string(fd::kArrivalTime)),
        FieldDef::uint_(std::string(fd::kAirBits), 0),
        FieldDef::packet(std::string(fd::kFrameBody)),
    };
    return d;
}

FormatDef wlan_control_format() {
    FormatDef d;
    d.name = std::string(fmt_name::kWlanControl);
    d.fields = {
        FieldDef::uint_(std::string(cfd::kPlcp), 57),
        FieldDef::uint_(std::string(cfd::kType), 6),
        FieldDef::uint_(std::string(cfd::kRetry), 1),
        FieldDef::uint_(std::string(cfd::kDuration), 16),
        FieldDef::int_(std::string(cfd::kRxAddr), 48),
        FieldDef::int_(std::string(cfd::kTxAddr), 48),
        FieldDef::uint_(std::string(cfd::kFcs), 32),
        FieldDef::uint_(std::string(cfd::kAirBits), 0),
        FieldDef::int_(std::string(cfd::kAccept), 0),
    };
    return d;
}

// MEASURED (fact 11): `wlan_mac_request` carries dest_addr, protocol_type and type_of_service;
// `wlan_mac_ind` carries dest_addr, src_addr and protocol_type.
FormatDef wlan_mac_request_format() {
    FormatDef d;
    d.name = std::string(ici_name::kWlanMacRequest);
    d.fields = {
        FieldDef::int_("dest_addr", 64),
        FieldDef::int_("protocol_type", 32),
        FieldDef::int_("type_of_service", 32),
    };
    return d;
}

FormatDef wlan_mac_ind_format() {
    FormatDef d;
    d.name = std::string(ici_name::kWlanMacInd);
    d.fields = {
        FieldDef::int_("dest_addr", 64),
        FieldDef::int_("src_addr", 64),
        FieldDef::int_("protocol_type", 32),
    };
    return d;
}

// The indication the existing ip / arp modules already understand.
FormatDef eth_mac_ind_format() {
    FormatDef d;
    d.name = std::string(ici_name::kEthMacInd);
    d.fields = {
        FieldDef::int_("dest_addr", 64),
        FieldDef::int_("src_addr", 64),
        FieldDef::int_("protocol_type", 32),
        FieldDef::int_("vlan_id", 32),
    };
    return d;
}

void register_formats(packet::FormatRegistry& reg) {
    if (!reg.find(fmt_name::kWlanMac)) (void)reg.add(wlan_mac_format());
    if (!reg.find(fmt_name::kWlanControl)) (void)reg.add(wlan_control_format());
    if (!reg.find(ici_name::kWlanMacRequest)) (void)reg.add(wlan_mac_request_format());
    if (!reg.find(ici_name::kWlanMacInd)) (void)reg.add(wlan_mac_ind_format());
    if (!reg.find(ici_name::kEthMacInd)) (void)reg.add(eth_mac_ind_format());
}

std::uint64_t bits_for_air_time(SimTime t, double channel_rate_bps) {
    if (t.ps() <= 0 || !(channel_rate_bps > 0.0)) return 0;
    // bits = t_seconds * rate = ps * 1e-12 * rate, rounded half up.
    const double bits = static_cast<double>(t.ps()) * 1e-12 * channel_rate_bps;
    if (bits <= 0.0) return 0;
    return static_cast<std::uint64_t>(std::floor(bits + 0.5));
}

SimTime air_time(const PhyParams& phy, std::uint64_t mac_bits, double frame_rate_bps, bool control) {
    return frame_tx_time(phy, mac_bits, frame_rate_bps, control);
}

void charge_air_time(packet::Packet& pk, const PhyParams& phy, std::uint64_t mac_bits,
                     double frame_rate_bps, double channel_rate_bps, bool control) {
    if (!pk.valid()) return;
    const SimTime t = air_time(phy, mac_bits, frame_rate_bps, control);
    const std::uint64_t total = bits_for_air_time(t, channel_rate_bps);
    // The abstract size replaces the whole record size, the nested `Frame Body` included, so the
    // charged total goes in unmodified.
    pk.set_abstract_size(total);
    const std::string_view air = pk.format() && pk.format()->name() == fmt_name::kWlanControl
                                     ? cfd::kAirBits
                                     : fd::kAirBits;
    (void)pk.set_uint(air, total);
}

}  // namespace netlab::wireless
