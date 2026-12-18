#include "netlab/udp/formats.hpp"

#include <string>
#include <utility>
#include <vector>

#include "netlab/process/kp.hpp"
#include "netlab/udp/constants.hpp"

namespace netlab::udp::formats {

using packet::FieldDef;
using packet::FormatDef;

namespace {
// A field the reference model fills with a pointer: we carry a dense id instead, 0 == NIL.
// A handle attribute. Every one of these in the nine reference ICI files is declared `@OPC_NIL@`
// or `@0@` -- a DECLARED nil default, so the attribute has a value and `op_ici_attr_get` answers
// it. That is why the default is here and not at the call sites: an undeclared field would read as
// unset and the get would fail (finding K2). A future attribute the reference declares `@@` must
// use num()/FieldDef::int_ directly, and sim/tools/opnet/ici_default_check.py checks that.
FieldDef handle(std::string n) { return FieldDef::int_(std::move(n), 64, 0); }
// A field that carries an address of either family as canonical text; "" == invalid / NIL.
FieldDef inet_addr(std::string n) { return FieldDef::string(std::move(n)); }
// The same, declared with OPC_NIL as its default -- which for this representation is "". The
// distinction matters and it is not cosmetic: a field the reference declares `@OPC_NIL@` HAS a
// value and reads as set, while one declared `@@` has none and the get fails for it (findings K1
// and K2). `rip/udp_command_inet.ic.m` declares `src_addr@structure@OPC_NIL@` and, three lines
// above it, `rem_addr@structure@@` -- so the two are genuinely different states in one file.
FieldDef inet_addr_nil(std::string n) { return FieldDef::string(std::move(n), 0, std::string{}); }
// A plain model-data integer: no wire width, unrestricted range (pseudo field).
FieldDef num(std::string n) { return FieldDef::int_(std::move(n), 0); }
// The same, with the default the reference's ICI file declares for the attribute. Read one with
// `strings -n 1 ip/inet_encap_req.ic.m`: each record is `@@@<name>@<type>@<default>@<flag>@`.
// Until 2026-12-18 these lived in a module-local default_table() applied by a module-local
// create_ici(), because FieldDef could not express a default at all (finding K1).
FieldDef num(std::string n, std::int64_t init) { return FieldDef::int_(std::move(n), 0, init); }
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
                num("strm_index", 0),
                FieldDef::int_("rem_addr", 32),
                num("rem_port", -1),
                num("local_port", -1),
                num("status", 0),
                num("connection_class", 0),
                num("Type of Service", 0),
                FieldDef::int_("interface received", 32),
                num("local_minor_port"),
                FieldDef::int_("src_addr", 32, kIpv4AddrInvalid),
                num("inet_support", 0),
                FieldDef::int_("src_mac_addr", 64, -1),
                num("incoming_intf_index"),
                num("routing instance", -1),
            }};
}

FormatDef udp_command_inet() {
    return {std::string(udp_command_inet_name),
            {
                num("strm_index", 0),
                inet_addr("rem_addr"),
                num("rem_port", -1),
                num("local_port", -1),
                num("status", 0),
                num("connection_class", 0),
                num("Type of Service", 0),
                inet_addr("interface received"),
                num("local_minor_port"),
                num("inet_support", 1),
                inet_addr_nil("src_addr"),
                FieldDef::int_("src_mac_addr", 64, -1),
                num("incoming_intf_index", -50),
                num("routing instance", -1),
            }};
}

FormatDef inet_encap_req() {
    return {std::string(inet_encap_req_name),
            {
                num("connection_class", 0),
                inet_addr("dest_addr"),
                num("multicast_major_port"),
                num("Type of Service", 0),
                inet_addr_nil("src_addr"),
                handle("RSVP Packet Route Info"),
                num("multicast_minor_port", 0),
                num("TTL", 32),
                num("ECN", 0),
                num("out_intf_index", -50),
                num("version", 6),
                FieldDef::int_("src_mac_addr", 64, -1),
                num("vrf_index", -1),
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
                num("Type of Service", 0),
                num("major_port_received"),
                num("minor_port_received"),
                num("congestion_experienced", 0),
                inet_addr("dest_addr"),
                num("incoming_intf_index", -50),
                num("vrf_index", -1),
            }};
}

// Must stay identical to `ip::register_formats`'s declaration of the same name, which owns it;
// `netlab_format_agreement_tests` fails if the two drift. The addresses are width-free, like
// every other integer attribute: a signed 32-bit field cannot hold an IPv4 address written as a
// positive `uint32`, and the refused write is discarded by its caller.
FormatDef ip_encap_req_v4() {
    return {std::string(ip_encap_req_v4_name),
            {
                num("connection_class", 0),
                num("dest_addr"),
                num("multicast_major_port"),
                num("Type of Service", 0),
                num("src_addr", kIpv4AddrInvalid),
                handle("RSVP Packet Route Info"),
                num("multicast_minor_port", 0),
                num("TTL", 32),
                num("ECN", 0),
                num("out_intf_index", -50),
                num("version", 4),
                num("src_mac_addr", -1),
                num("vrf_index", -1),
                // `ip`'s own addition (spec 20.29): the reference has no way for a transport to
                // ask for "do not fragment". Declared here too so the two declarations agree.
                num("DF"),
            }};
}

FormatDef ip_encap_ind_v4() {
    return {std::string(ip_encap_ind_v4_name),
            {
                num("src_addr"),
                num("interface_received"),
                num("iface_mtu"),
                FieldDef::real("iface_reliability"),
                FieldDef::real("iface_load"),
                FieldDef::real("iface_speed"),
                num("Type of Service", 0),
                num("dest_addr"),
                num("major_port_received"),
                num("minor_port_received"),
                num("congestion_experienced", 0),
                num("incoming_intf_index", -50),
                num("vrf_index", -1),
            }};
}

FormatDef tpal_req() {
    return {std::string(tpal_req_name),
            {
                handle("Transport ID"),
                handle("Session ID"),
                num("flags"),
                handle("Application ID"),
                inet_addr_nil("Remote Address"),
                inet_addr_nil("Service"),
                num("Remote Port"),
                num("Local Port"),
                FieldDef::string("Protocol"),
                num("Type of Service", 0),
                num("Sess Type", 0),
                num("AAL Type", 5),
                handle("RSVP Parameters"),
                num("Application Type", -2),
                // Our own field, not one of the reference's fourteen: it carries
                // OpenRequest::want_indication down to the transport interface, which the
                // reference passes as a C argument of its open_process function instead.
                // 1 (the default) = schedule TPALC_EV_CONF_OPEN when the session is open.
                num("Want Indication", 1),
            }};
}

FormatDef tpal_ind() {
    return {std::string(tpal_ind_name),
            {
                handle("Session ID"),
                handle("Application ID"),
                num("flags", 0),
                inet_addr_nil("Remote Address"),
                num("Remote Port", 0),
                num("Sess Type", 0),
                num("Application Type", -1),
                // `interface received` has no declared default in the reference file; ours is the
                // invalid IPv4 address, so that an indication for a session that has not received
                // a datagram yet reads as "no interface" instead of as 0.0.0.0. This is the one
                // default in this file that is ours rather than the reference's.
                num("interface received", kIpv4AddrInvalid),
            }};
}

FormatDef tpal_serv_reg() {
    return {std::string(tpal_serv_reg_name),
            {
                FieldDef::string("Protocol"),
                inet_addr_nil("Service Name"),
                num("Port", 0),
                FieldDef::real("Popularity", 0.0),
                // tpal/tpal_serv_reg.ic.m declares `Server Type@integer@@` -- an empty
                // default, i.e. no value until written (finding K2). It reads as 0 either way
                // today; not declaring one keeps the claim honest.
                num("Server Type"),
            }};
}

FormatDef tpal_wrapper() {
    return {std::string(tpal_wrapper_name), {FieldDef::packet("payload")}};
}

// Every ICI default this module used to stamp on by hand is now declared in the format itself
// (finding K1), so creating one is just creating one. Kept as a named function because thirty-odd
// call sites use it and because the reference's op_ici_create is the thing being modelled.
process::KpResult<packet::Ici> create_ici(std::string_view name) {
    return process::kp::op_ici_create(name);
}

std::vector<FormatDef> all() {
    return {udp_dgram_v2(),   udp_command_v3(),  udp_command_inet(), inet_encap_req(), inet_encap_ind(),
            ip_encap_req_v4(), ip_encap_ind_v4(), tpal_req(),         tpal_ind(),       tpal_serv_reg(),
            tpal_wrapper()};
}

// Every format this module declares that a peer also declares must agree with the peer's
// declaration field for field, and there is no exception list any more. `inet_encap_req` and
// `inet_encap_ind` left it on 2026-12-17 when `tcp` adopted this module's declarations;
// `ip_encap_req_v4` and `ip_encap_ind_v4` the same day when `ip` did; the three TPAL ICIs when
// `apps` did. A drift is refused outright rather than absorbed into whichever module happened to
// register first.

packet::Status register_all(packet::FormatRegistry& reg) {
    for (auto& d : all()) {
        const std::string name = d.name;
        if (auto r = reg.add_shared(std::move(d)); !r) {
            // Reported here as well as returned: two of this function's three callers discard the
            // status, and a conflicting declaration is a modelling defect that must not be quiet —
            // the module that registers second loses every write the first one's definition has no
            // field for, and nothing at run time distinguishes that from a value never written.
            (void)process::kp::op_sim_error(process::kp::OPC_SIM_ERROR_ABORT,
                                            "udp: the ICI format '" + name + "' cannot be shared",
                                            r.error().message);
            return std::unexpected(r.error());
        }
    }
    return {};
}

}  // namespace netlab::udp::formats
