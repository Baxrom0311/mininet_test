#include "netlab/ethernet/formats.hpp"

#include "netlab/ethernet/constants.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::ethernet {

namespace {
using packet::FieldDef;
using packet::FormatDef;

FormatDef ethernet_v2_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kEthernetV2);
    d.fields = {
        FieldDef::uint_(std::string(eth_fd::kPreamble), 64),
        FieldDef::int_(std::string(eth_fd::kDstAddr), 64),
        FieldDef::int_(std::string(eth_fd::kSrcAddr), 64),
        FieldDef::int_(std::string(eth_fd::kType), 32),
        FieldDef::uint_(std::string(eth_fd::kFcs), 32),
        FieldDef::int_(std::string(eth_fd::kLastSentMacId), 64),
        FieldDef::real(std::string(eth_fd::kSubmitTime)),
        FieldDef::uint_(std::string(eth_fd::kFieldsSet), 1),
        FieldDef::uint_(std::string(eth_fd::kTagged), 1),
        FieldDef::uint_(std::string(eth_fd::kTagPriority), 3),
        FieldDef::uint_(std::string(eth_fd::kTagCfi), 1),
        FieldDef::uint_(std::string(eth_fd::kTagVid), 12),
        FieldDef::packet(std::string(eth_fd::kData)),
    };
    return d;
}

FormatDef bpdu_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kBpdu);
    d.fields = {
        FieldDef::uint_("protocol_id", 16),
        FieldDef::uint_("protocol_version_id", 8),
        FieldDef::uint_("type", 8),
        FieldDef::uint_("flags", 8),
        FieldDef::int_("root_id", 64),
        FieldDef::real("root_path_cost"),
        FieldDef::int_("bridge_id", 64),
        FieldDef::uint_("port_id", 16),
        FieldDef::real("message_age"),
        FieldDef::real("max_age"),
        FieldDef::real("hello_time"),
        FieldDef::real("forward_delay"),
        FieldDef::uint_("version1_length_set", 1),
    };
    return d;
}

FormatDef tcn_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kTcnBpdu);
    d.fields = {
        FieldDef::uint_("protocol_id", 16),
        FieldDef::uint_("protocol_version_id", 8),
        FieldDef::uint_("type", 8),
    };
    return d;
}

// mac_request (higher layer -> MAC). Defaults are the ICI template's values.
FormatDef mac_request_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kMacRequest);
    d.fields = {
        FieldDef::int_("dest_addr", 64),   FieldDef::int_("protocol_type", 32), FieldDef::int_("src_addr", 64),
        FieldDef::int_("pri", 32),         FieldDef::int_("svc_class", 32),     FieldDef::int_("tk_class", 32),
        FieldDef::int_("vlan_tag", 32),    FieldDef::int_("src_mac_addr", 64),  FieldDef::real("total_packet_size"),
        FieldDef::int_("vlan_id", 32),
        FieldDef::real("arrival_time"),    FieldDef::uint_("vlan_tag_set", 1),   FieldDef::uint_("vlan_tag_pri", 8),
    };
    return d;
}

// Five attributes, as in ip/ip_mac_req.ic.m. `hsrp_info` is the file's one structure attribute,
// carried as an opaque handle rather than a pointer value (sim/CONTRACT.md). This module left it
// out until 2026-12-17; `arp` writes it (arp/src/ip_arp_v4.cpp), and this module is the lower layer
// and so registers first in an ordinary node, which made that write refused and the error
// discarded. The declaration must stay identical to `arp`'s; `netlab_format_agreement_tests` is
// the gate. The plain integers carry no declared width, for the reason section 24 of
// sim/docs/validation.md measured.
FormatDef ip_mac_req_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kIpMacReq);
    d.fields = {
        FieldDef::int_("dest_addr", 0),
        FieldDef::int_("protocol_type", 0),
        FieldDef::int_("vlan_id", 0),
        FieldDef::int_("src_mac_addr", 0),
        FieldDef::uint_("hsrp_info", 64),
    };
    return d;
}

FormatDef eth_mac_ind_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kEthMacInd);
    d.fields = {
        FieldDef::int_("dest_addr", 64),
        FieldDef::int_("src_addr", 64),
        FieldDef::int_("protocol_type", 32),
        FieldDef::int_("vlan_id", 32),
    };
    return d;
}

// bridge_indication carries the dispatch's serviced-packet record. The studied ICI holds one
// structure; we carry its members as attributes of the same names.
FormatDef bridge_indication_def() {
    FormatDef d;
    d.name = std::string(fmt_name::kBridgeIndication);
    d.fields = {
        FieldDef::int_("src_addr", 64),  FieldDef::int_("dest_addr", 64),  FieldDef::int_("protocol_type", 32),
        FieldDef::int_("port_no", 32),   FieldDef::int_("in_strm", 32),    FieldDef::real("time_stamp"),
        FieldDef::int_("pvid", 32),      FieldDef::int_("user_priority", 32), FieldDef::uint_("from_rsm", 1),
    };
    return d;
}

void add(packet::FormatRegistry& reg, FormatDef d) {
    if (reg.find(d.name)) return;
    (void)reg.add(std::move(d));
}
}  // namespace

void register_formats(packet::FormatRegistry& reg) {
    add(reg, ethernet_v2_def());
    add(reg, bpdu_def());
    add(reg, tcn_def());
    add(reg, mac_request_def());
    add(reg, ip_mac_req_def());
    add(reg, eth_mac_ind_def());
    add(reg, bridge_indication_def());
}

std::optional<packet::Ici> create_ici(std::string_view format) {
    auto created = process::kp::op_ici_create(format);
    if (!created) return std::nullopt;
    std::optional<packet::Ici> ici(std::move(*created));
    if (format == fmt_name::kMacRequest) {
        (void)ici->set_int("dest_addr", 0);
        (void)ici->set_int("protocol_type", -1);
        (void)ici->set_int("src_addr", 0);
        (void)ici->set_int("src_mac_addr", -1);
        (void)ici->set_double("arrival_time", -1.0);
    } else if (format == fmt_name::kIpMacReq) {
        (void)ici->set_int("dest_addr", -1);
        (void)ici->set_int("src_mac_addr", -1);
    } else if (format == fmt_name::kEthMacInd) {
        (void)ici->set_int("dest_addr", -1);
        (void)ici->set_int("src_addr", -1);
    }
    return ici;
}

std::uint64_t eth_header_bits(bool tagged) { return kMacHeaderSize + (tagged ? kTagSize : 0); }

void refresh_frame_size(packet::Packet& frame) {
    const bool tagged = has_vlan_tag(frame);
    frame.set_abstract_size(eth_header_bits(tagged));
}

void pad_to_minimum(packet::Packet& frame) {
    const std::uint64_t payload = frame.payload() ? frame.payload()->size_bits() : 0;
    if (frame.size_bits() < kMinFrameTotal) frame.set_abstract_size(kMinFrameTotal - payload);
}

void set_vlan_tag(packet::Packet& frame, const netaddr::VlanTag& tag) {
    (void)frame.set_uint(eth_fd::kTagged, 1);
    (void)frame.set_uint(eth_fd::kTagPriority, tag.pcp & 0x7u);
    (void)frame.set_uint(eth_fd::kTagCfi, tag.dei ? 1u : 0u);
    (void)frame.set_uint(eth_fd::kTagVid, tag.vid.value());
    refresh_frame_size(frame);
}

void clear_vlan_tag(packet::Packet& frame) {
    (void)frame.set_uint(eth_fd::kTagged, 0);
    (void)frame.set_uint(eth_fd::kTagPriority, 0);
    (void)frame.set_uint(eth_fd::kTagCfi, 0);
    (void)frame.set_uint(eth_fd::kTagVid, 0);
    refresh_frame_size(frame);
}

bool has_vlan_tag(const packet::Packet& frame) { return frame.get_uint(eth_fd::kTagged).value_or(0) != 0; }

netaddr::VlanTag get_vlan_tag(const packet::Packet& frame) {
    netaddr::VlanTag t;
    t.pcp = static_cast<std::uint8_t>(frame.get_uint(eth_fd::kTagPriority).value_or(0));
    t.dei = frame.get_uint(eth_fd::kTagCfi).value_or(0) != 0;
    t.vid = netaddr::VlanId{static_cast<std::uint16_t>(frame.get_uint(eth_fd::kTagVid).value_or(0))};
    return t;
}

}  // namespace netlab::ethernet
