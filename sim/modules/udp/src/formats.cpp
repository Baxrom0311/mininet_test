#include "netlab/udp/formats.hpp"

#include <utility>

#include "netlab/udp/constants.hpp"

namespace netlab::udp::formats {

using packet::FieldDef;
using packet::FormatDef;

namespace {
// A field the reference model fills with a pointer: we carry a dense id instead, 0 == NIL.
FieldDef handle(std::string n) { return FieldDef::int_(std::move(n), 64); }
// A field that carries an address of either family as canonical text; "" == invalid / NIL.
FieldDef inet_addr(std::string n) { return FieldDef::string(std::move(n)); }
// A plain model-data integer: no wire width, unrestricted range (pseudo field).
FieldDef num(std::string n) { return FieldDef::int_(std::move(n), 0); }
}  // namespace

FormatDef udp_dgram_v2() {
    // 64 bits for the structure `fields` (the 8-byte RFC 768 header) plus the inherited size of
    // the payload held in `data`. The five numbers of the structure are pseudo fields, so writing
    // them never changes the datagram's size; `src_minor_port` is not on the wire at all.
    return {std::string(udp_dgram_v2_name),
            {
                FieldDef::uint_("fields", 64),
                num(std::string(fd_src_port)),
                num(std::string(fd_src_minor_port)),
                num(std::string(fd_dest_port)),
                num(std::string(fd_length)),
                num(std::string(fd_checksum)),
                FieldDef::packet(std::string(fd_data)),
            }};
}

FormatDef udp_command_v3() {
    return {std::string(udp_command_v3_name),
            {
                num("strm_index"),
                FieldDef::int_("rem_addr", 32),
                num("rem_port"),
                num("local_port"),
                num("status"),
                num("connection_class"),
                num("Type of Service"),
                FieldDef::int_("interface received", 32),
                num("local_minor_port"),
                FieldDef::int_("src_addr", 32),
                num("inet_support"),
                FieldDef::int_("src_mac_addr", 64),
                num("incoming_intf_index"),
                num("routing instance"),
            }};
}

FormatDef udp_command_inet() {
    return {std::string(udp_command_inet_name),
            {
                num("strm_index"),
                inet_addr("rem_addr"),
                num("rem_port"),
                num("local_port"),
                num("status"),
                num("connection_class"),
                num("Type of Service"),
                inet_addr("interface received"),
                num("local_minor_port"),
                num("inet_support"),
                inet_addr("src_addr"),
                FieldDef::int_("src_mac_addr", 64),
                num("incoming_intf_index"),
                num("routing instance"),
            }};
}

FormatDef inet_encap_req() {
    return {std::string(inet_encap_req_name),
            {
                num("connection_class"),
                inet_addr("dest_addr"),
                num("multicast_major_port"),
                num("Type of Service"),
                inet_addr("src_addr"),
                handle("RSVP Packet Route Info"),
                num("multicast_minor_port"),
                num("TTL"),
                num("ECN"),
                num("out_intf_index"),
                num("version"),
                FieldDef::int_("src_mac_addr", 64),
                num("vrf_index"),
            }};
}

FormatDef inet_encap_ind() {
    return {std::string(inet_encap_ind_name),
            {
                inet_addr("src_addr"),
                inet_addr("interface_received"),
                num("iface_mtu"),
                FieldDef::real("iface_reliability"),
                FieldDef::real("iface_load"),
                FieldDef::real("iface_speed"),
                num("Type of Service"),
                num("major_port_received"),
                num("minor_port_received"),
                num("congestion_experienced"),
                inet_addr("dest_addr"),
                num("incoming_intf_index"),
                num("vrf_index"),
            }};
}

FormatDef ip_encap_req_v4() {
    return {std::string(ip_encap_req_v4_name),
            {
                num("connection_class"),
                FieldDef::int_("dest_addr", 32),
                num("multicast_major_port"),
                num("Type of Service"),
                FieldDef::int_("src_addr", 32),
                handle("RSVP Packet Route Info"),
                num("multicast_minor_port"),
                num("TTL"),
                num("ECN"),
                num("out_intf_index"),
                num("version"),
                FieldDef::int_("src_mac_addr", 64),
                num("vrf_index"),
            }};
}

FormatDef ip_encap_ind_v4() {
    return {std::string(ip_encap_ind_v4_name),
            {
                FieldDef::int_("src_addr", 32),
                FieldDef::int_("interface_received", 32),
                num("iface_mtu"),
                FieldDef::real("iface_reliability"),
                FieldDef::real("iface_load"),
                FieldDef::real("iface_speed"),
                num("Type of Service"),
                FieldDef::int_("dest_addr", 32),
                num("major_port_received"),
                num("minor_port_received"),
                num("congestion_experienced"),
                num("incoming_intf_index"),
                num("vrf_index"),
            }};
}

FormatDef tpal_req() {
    return {std::string(tpal_req_name),
            {
                handle("Transport ID"),
                handle("Session ID"),
                num("flags"),
                handle("Application ID"),
                FieldDef::string("Remote Address"),
                FieldDef::string("Service"),
                num("Remote Port"),
                num("Local Port"),
                FieldDef::string("Protocol"),
                num("Type of Service"),
                num("Sess Type"),
                num("AAL Type"),
                handle("RSVP Parameters"),
                num("Application Type"),
            }};
}

FormatDef tpal_ind() {
    return {std::string(tpal_ind_name),
            {
                handle("Session ID"),
                handle("Application ID"),
                num("flags"),
                FieldDef::string("Remote Address"),
                num("Remote Port"),
                num("Sess Type"),
                num("Application Type"),
                FieldDef::int_("interface received", 32),
            }};
}

FormatDef tpal_serv_reg() {
    return {std::string(tpal_serv_reg_name),
            {
                FieldDef::string("Protocol"),
                FieldDef::string("Service Name"),
                num("Port"),
                FieldDef::real("Popularity"),
                num("Server Type"),
            }};
}

FormatDef tpal_wrapper() {
    return {std::string(tpal_wrapper_name), {FieldDef::packet("payload")}};
}

std::vector<FormatDef> all() {
    return {udp_dgram_v2(),   udp_command_v3(),  udp_command_inet(), inet_encap_req(), inet_encap_ind(),
            ip_encap_req_v4(), ip_encap_ind_v4(), tpal_req(),         tpal_ind(),       tpal_serv_reg(),
            tpal_wrapper()};
}

packet::Status register_all(packet::FormatRegistry& reg) {
    for (auto& d : all()) {
        if (reg.find(d.name)) continue;  // another module registered the same format already
        if (auto r = reg.add(std::move(d)); !r) return std::unexpected(r.error());
    }
    return {};
}

}  // namespace netlab::udp::formats
