#include "netlab/udp/formats.hpp"

#include <string>
#include <utility>
#include <vector>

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
                // Our own field, not one of the reference's fourteen: it carries
                // OpenRequest::want_indication down to the transport interface, which the
                // reference passes as a C argument of its open_process function instead.
                // 1 (the default) = schedule TPALC_EV_CONF_OPEN when the session is open.
                num("Want Indication"),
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

// ---- declared field defaults -------------------------------------------------------------------
//
// One row per field that the reference ICI file gives a default; everything not listed keeps the
// record's own zero / empty value, which is what an undefaulted reference field reads as.
namespace {
struct IntDefault {
    std::string_view field;
    std::int64_t value;
};
struct StrDefault {
    std::string_view field;
    std::string_view value;
};
struct DefaultSet {
    std::string_view format;
    std::vector<IntDefault> ints;
    std::vector<StrDefault> strs;
};

const std::vector<DefaultSet>& default_table() {
    static const std::vector<DefaultSet> t = {
        {udp_command_v3_name,
         {{"strm_index", 0},
          {"rem_port", -1},
          {"local_port", -1},
          {"status", 0},
          {"connection_class", 0},
          {"Type of Service", 0},
          {"src_addr", kIpv4AddrInvalid},
          {"inet_support", 0},
          {"src_mac_addr", -1},
          {"routing instance", -1}},
         {}},
        {udp_command_inet_name,
         {{"strm_index", 0},
          {"rem_port", -1},
          {"local_port", -1},
          {"status", 0},
          {"connection_class", 0},
          {"Type of Service", 0},
          {"inet_support", 1},
          {"src_mac_addr", -1},
          {"incoming_intf_index", -50},
          {"routing instance", -1}},
         {{"src_addr", ""}, {"rem_addr", ""}, {"interface received", ""}}},
        {inet_encap_req_name,
         {{"connection_class", 0},
          {"Type of Service", 0},
          {"multicast_minor_port", 0},
          {"TTL", 32},
          {"ECN", 0},
          {"out_intf_index", -50},
          {"version", 6},
          {"src_mac_addr", -1},
          {"vrf_index", -1}},
         {{"src_addr", ""}, {"dest_addr", ""}}},
        {ip_encap_req_v4_name,
         {{"connection_class", 0},
          {"Type of Service", 0},
          {"src_addr", kIpv4AddrInvalid},
          {"multicast_minor_port", 0},
          {"TTL", 32},
          {"ECN", 0},
          {"out_intf_index", -50},
          {"version", 4},
          {"src_mac_addr", -1},
          {"vrf_index", -1}},
         {}},
        {inet_encap_ind_name,
         {{"Type of Service", 0}, {"congestion_experienced", 0}, {"incoming_intf_index", -50}, {"vrf_index", -1}},
         {}},
        {ip_encap_ind_v4_name,
         {{"Type of Service", 0}, {"congestion_experienced", 0}, {"incoming_intf_index", -50}, {"vrf_index", -1}},
         {}},
        {tpal_req_name,
         {{"Type of Service", 0},
          {"Sess Type", 0},
          {"AAL Type", 5},
          {"Application Type", -2},
          {"Want Indication", 1}},
         {}},
        // `interface received` has no declared default in the reference file; ours is the
        // invalid IPv4 address, so that an indication for a session that has not received a
        // datagram yet reads as "no interface" instead of as 0.0.0.0.
        {tpal_ind_name,
         {{"flags", 0}, {"Sess Type", 0}, {"Application Type", -1}, {"interface received", kIpv4AddrInvalid}},
         {}},
        {tpal_serv_reg_name, {{"Port", 0}, {"Server Type", 0}}, {}},
    };
    return t;
}
}  // namespace

process::KpResult<packet::Ici> create_ici(std::string_view name) {
    auto ici = process::kp::op_ici_create(name);
    if (!ici) return ici;
    for (const DefaultSet& d : default_table()) {
        if (d.format != name) continue;
        for (const IntDefault& f : d.ints) (void)process::kp::op_ici_attr_set_int64(*ici, f.field, f.value);
        for (const StrDefault& f : d.strs) (void)process::kp::op_ici_attr_set_str(*ici, f.field, std::string(f.value));
        break;
    }
    if (name == tpal_serv_reg_name) (void)process::kp::op_ici_attr_set_dbl(*ici, "Popularity", 0.0);
    return ici;
}

std::vector<FormatDef> all() {
    return {udp_dgram_v2(),   udp_command_v3(),  udp_command_inet(), inet_encap_req(), inet_encap_ind(),
            ip_encap_req_v4(), ip_encap_ind_v4(), tpal_req(),         tpal_ind(),       tpal_serv_reg(),
            tpal_wrapper()};
}

// Formats that another module of the same stack also declares, and declares *differently*. Each
// is a defect, not a design: the module that registers second loses every write to a field the
// first one's definition does not have, silently. They are listed here rather than hidden inside
// a blanket "if someone registered it, use theirs", so that the list can only shrink, and
// netlab_validate_tests/test_format_agreement.cpp holds it to exactly this set.
//
//   ip_encap_req_v4, ip_encap_ind_v4  -- `ip` and `multicast` declare them without the
//       reference's `RSVP Packet Route Info`, with 64-bit addresses, with `DF` appended, and
//       (for the indication) with `dest_addr` in a different position. Ours here is the
//       reference's. See sim/docs/ip.md.
//   tpal_req, tpal_ind, tpal_serv_reg -- `apps` declares them with different widths, a different
//       field order in `tpal_serv_reg`, and without `RSVP Parameters` / `Want Indication`.
//       See sim/docs/udp.md.
bool known_to_disagree(std::string_view name) {
    return name == ip_encap_req_v4_name || name == ip_encap_ind_v4_name || name == tpal_req_name ||
           name == tpal_ind_name || name == tpal_serv_reg_name;
}

packet::Status register_all(packet::FormatRegistry& reg) {
    for (auto& d : all()) {
        if (known_to_disagree(d.name) && reg.find(d.name)) continue;
        // Everything else must agree with whatever a peer already registered, field for field.
        if (auto r = reg.add_shared(std::move(d)); !r) return std::unexpected(r.error());
    }
    return {};
}

}  // namespace netlab::udp::formats
