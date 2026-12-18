#include "netlab/ip/formats.hpp"

namespace netlab::ip {

using packet::FieldDef;
using packet::FormatDef;

namespace {

// Field widths follow the real header where one exists (spec 4.1/4.3); they never determine the
// packet's size, which is set explicitly (see the header comment of formats.hpp).
FormatDef dgram_def() {
    FormatDef d;
    d.name = std::string(fmt_name::dgram_v4);
    d.fields = {
        FieldDef::uint_("orig_len", 32),  FieldDef::uint_("frag_len", 32), FieldDef::uint_("ident", 16),
        FieldDef::int_("ttl", 32),        FieldDef::uint_("src_addr", 32), FieldDef::uint_("dest_addr", 32),
        FieldDef::uint_("next_addr", 32), FieldDef::int_("protocol", 32),  FieldDef::uint_("tos", 8),
        FieldDef::uint_("offset", 32),    FieldDef::uint_("CE", 1),        FieldDef::uint_("ECT", 1),
        FieldDef::uint_("DF", 1),         FieldDef::uint_("frag", 1),      FieldDef::uint_("connection_class", 8),
        FieldDef::uint_("original_size", 64), FieldDef::uint_("options_field_set", 1),
        FieldDef::int_("icmp_type", 32),  FieldDef::uint_("encap_count", 8),
        FieldDef::uint_("src_hops_module", 32),
        // MPLS (sim/docs/spec-mpls.md 4.4, 21.1): the label stack is a field of the IP datagram,
        // four bytes per entry, so its declared size is 32 bits per label; "MPLS Info" carries
        // the transmit timestamp the egress uses for the LSP delay statistic, as an integer
        // count of SimTime picoseconds rather than a double of seconds, so the delay sample does
        // not depend on the absolute simulation time (sim/CONTRACT.md, spec 24.1). Both are
        // unset on a datagram no MPLS node has touched and contribute nothing to its size.
        FieldDef::bytes("MPLS Shim Header"), FieldDef::int_("MPLS Info", 64),
    };
    return d;
}

FormatDef icmp_def() {
    FormatDef d;
    d.name = std::string(fmt_name::icmp);
    d.fields = {
        FieldDef::int_("message_type", 32), FieldDef::int_("code", 32),
        FieldDef::uint_("pointer", 32),     FieldDef::uint_("next_hop_mtu", 32),
        FieldDef::uint_("gateway", 32),     FieldDef::uint_("orig_src", 32),
        FieldDef::uint_("orig_dest", 32),   FieldDef::int_("orig_protocol", 32),
        FieldDef::uint_("orig_ident", 32),
    };
    return d;
}

FormatDef echo_def() {
    FormatDef d;
    d.name = std::string(fmt_name::icmp_echo);
    d.fields = {
        FieldDef::int_("type", 8),         FieldDef::int_("code", 8),
        FieldDef::uint_("checksum", 16),   FieldDef::uint_("identifier", 16),
        FieldDef::uint_("sequence number", 16), FieldDef::int_("source module objid", 64),
    };
    return d;
}

// An ICI attribute of the reference carries no bit width: the file declares only a kind and a
// default, and an ICI is never transmitted, so a width would describe nothing. It is not merely
// redundant here — a declared width is range-checked on every write (packet/src/record.cpp), and
// an IPv4 address held as a positive `uint32` does not fit a signed 32-bit field, so the write is
// refused and the address is silently lost. Integer attributes of an ICI are therefore declared
// width-free, as pseudo fields.
FieldDef num(std::string n) { return FieldDef::int_(std::move(n), 0); }
// The same, with the default the reference's format file declares for the attribute. Read one with
// `strings -n 1 ip/ip_encap_req_v4.ic.m`: each record is `@@@<name>@<type>@<default>@<flag>@`.
FieldDef num(std::string n, std::int64_t init) { return FieldDef::int_(std::move(n), 0, init); }

// What ip/ip_encap_req_v4.ic.m declares for `src_addr`: 254.254.254.254 read as a signed 32-bit
// value, the reference's invalid-address sentinel. `udp` names the same number
// `kIpv4AddrInvalid` (udp/include/netlab/udp/constants.hpp:47); this module cannot depend on that
// header, so the value is restated with its derivation rather than copied as a bare literal.
inline constexpr std::int64_t kSrcAddrUnspecified = -16843010;
// A structure attribute is carried as a handle into the owning module's pool, never as a pointer
// value (sim/CONTRACT.md: a pointer must not influence results).
// A handle attribute. Every one of these in the nine reference ICI files is declared `@OPC_NIL@`
// or `@0@` -- a DECLARED nil default, so the attribute has a value and `op_ici_attr_get` answers
// it. That is why the default is here and not at the call sites: an undeclared field would read as
// unset and the get would fail (finding K2). A future attribute the reference declares `@@` must
// use num()/FieldDef::int_ directly, and sim/tools/opnet/ici_default_check.py checks that.
FieldDef handle(std::string n) { return FieldDef::int_(std::move(n), 64, 0); }

FormatDef ici(std::string_view name, std::vector<FieldDef> f) {
    FormatDef d;
    d.name = std::string(name);
    d.fields = std::move(f);
    return d;
}

std::uint64_t u(std::uint32_t v) { return static_cast<std::uint64_t>(v); }
std::uint32_t narrow32(std::uint64_t v) { return static_cast<std::uint32_t>(v); }

}  // namespace

void register_formats(packet::FormatRegistry& reg) {
    auto add = [&reg](FormatDef d) {
        if (reg.find(d.name) == nullptr) (void)reg.add(std::move(d));
    };
    add(dgram_def());
    add(icmp_def());
    add(echo_def());
    // ICI formats (spec 5). Each attribute's default is declared with it, below, as the
    // reference's own .ic.m file declares it; before 2026-12-18 they were the creating code's job.
    // The reference's thirteen attributes, in the reference's order (ip/ip_encap_req_v4.ic.m),
    // followed by the one attribute that is ours. `udp` declares this format too and must declare
    // it identically; `netlab_format_agreement_tests` is the gate that keeps the two in step.
    // The defaults are the ones ip/ip_encap_req_v4.ic.m declares, attribute for attribute. Until
    // 2026-12-18 none of them was declared here and every attribute started at zero, so a higher
    // layer that set only the attributes it cares about -- which is what the reference's own TCP
    // does -- had its datagram sent with a TTL of zero and forced out of interface 0 (finding K1).
    // `dest_addr` and `multicast_major_port` are declared with an EMPTY default in the reference,
    // which means "no value until written" and makes the get fail; this slot cannot say that
    // (finding K2), so they keep the kind's zero. For `multicast_major_port` that matches the
    // reference's effective behaviour anyway: ip_encap_v4.pr.c:395-397 answers the failed get with
    // 0 and a warning, so only the warning is missing.
    add(ici(fmt_name::encap_req_v4,
            {num("connection_class", 0), num("dest_addr"), num("multicast_major_port"),
             num("Type of Service", 0), num("src_addr", kSrcAddrUnspecified),
             handle("RSVP Packet Route Info"),
             num("multicast_minor_port", 0), num("TTL", 32), num("ECN", 0),
             num("out_intf_index", -50), num("version", 4), num("src_mac_addr", -1),
             num("vrf_index", -1),
             // Our addition (spec 20.29): no standard OPNET transport can ask for "do not
             // fragment", so the flag is unreachable there; this attribute makes it reachable.
             num("DF")}));
    // The reference's order (ip/ip_encap_ind_v4.ic.m): `dest_addr` is the eighth attribute, after
    // `Type of Service`, not the second. Order costs nothing at run time for an ICI, but two
    // modules declaring the same name in two orders is a disagreement, and the first registration
    // wins for everyone.
    add(ici(fmt_name::encap_ind_v4,
            // ip/ip_encap_ind_v4.ic.m: the first six and the two port attributes carry an empty
            // default (finding K2), the rest are declared here.
            {num("src_addr"), num("interface_received"), num("iface_mtu"),
             FieldDef::real("iface_reliability"), FieldDef::real("iface_load"),
             FieldDef::real("iface_speed"), num("Type of Service", 0), num("dest_addr"),
             num("major_port_received"), num("minor_port_received"),
             num("congestion_experienced", 0), num("incoming_intf_index", -50),
             num("vrf_index", -1)}));
    add(ici(fmt_name::rte_req_v4,
            {FieldDef::int_("multicast_major_port", 32), FieldDef::int_("multicast_group_address", 64),
             FieldDef::int_("type", 32), FieldDef::int_("multicast_minor_port", 32),
             // `mcast_type` (0 = join, 1 = leave) is what tells `ip_dispatch` which of the two
             // IGMP requests an application is making; its default is "undefined"
             // (spec-ip-multicast.md 7.1). The two RSVP structure attributes of the real ICI are
             // out of scope here.
             FieldDef::int_("mcast_type", 32),
             FieldDef::int_("multicast_application_port", 32), FieldDef::int_("out_intf_index", 32),
             FieldDef::int_("src_mac_addr", 64)}));
    // `rte_info_fields` is a handle into the module's routing-record pool, not a pointer
    // (spec 20.24): pointer values must never influence results.
    add(ici(fmt_name::rte_ind_v4, {FieldDef::int_("rte_info_fields", 64)}));
    // Six attributes, identical to `arp`'s declaration of the same name: the reference's single
    // `next_addr` structure travels by value in three of them (see the header's `arp_attr`).
    add(ici(fmt_name::arp_req_v4,
            {FieldDef::int_(std::string(arp_attr::next_addr_family), 32),
             FieldDef::uint_(std::string(arp_attr::next_addr_v4), 32),
             FieldDef::bytes(std::string(arp_attr::next_addr_v6), 128), FieldDef::int_("minor_port", 32),
             FieldDef::int_("src_mac_addr", 64), FieldDef::int_("destroy_after_arping", 32)}));
    add(ici(fmt_name::arp_ind_v4, {FieldDef::int_("minor_port", 32), FieldDef::int_("tunnel_index", 32)}));
    add(ici(fmt_name::qos_info,
            {FieldDef::int_("next_addr", 64), FieldDef::real("arrival_time"), FieldDef::int_("pkt_txtype", 32),
             FieldDef::real("virtual_arrival_time"), FieldDef::int_("incoming_iface", 32),
             FieldDef::int_("minor_port", 32), FieldDef::int_("traffic_class", 32),
             FieldDef::int_("src_mac_addr", 64), FieldDef::int_("outstrm", 32)}));
    // Spec-ip-routing-core.md 13.6: the format carries exactly ONE attribute, `redist info`,
    // whose value is the {entry copy, redistribution type, table} record. It is written and read
    // with the pointer accessors, which store it as an unsigned field.
    add(ici(fmt_name::ext_route, {FieldDef::uint_("redist info", 64)}));
}

bool is_dgram(const packet::Packet& pk) {
    return pk.valid() && pk.format() != nullptr && pk.format()->name() == fmt_name::dgram_v4;
}

std::optional<Dgram> dgram_get(const packet::Packet& pk) {
    if (!is_dgram(pk)) return std::nullopt;
    Dgram d;
    const packet::Record& r = pk.rec();
    auto gi = [&r](std::string_view f, std::int64_t& out) {
        auto v = r.get_int(f);
        if (!v) return false;
        out = *v;
        return true;
    };
    auto gu = [&r](std::string_view f, std::uint64_t& out) {
        auto v = r.get_uint(f);
        if (!v) return false;
        out = *v;
        return true;
    };
    std::uint64_t t = 0;
    std::int64_t s = 0;
    if (!gu("orig_len", t)) return std::nullopt;
    d.orig_len = narrow32(t);
    if (gu("frag_len", t)) d.frag_len = narrow32(t);
    if (gu("ident", t)) d.ident = narrow32(t);
    if (gi("ttl", s)) d.ttl = static_cast<std::int32_t>(s);
    if (gu("src_addr", t)) d.src = netaddr::Ipv4Address{narrow32(t)};
    if (gu("dest_addr", t)) d.dest = netaddr::Ipv4Address{narrow32(t)};
    if (gu("next_addr", t)) d.next_addr = netaddr::Ipv4Address{narrow32(t)};
    if (gi("protocol", s)) d.protocol = static_cast<std::int32_t>(s);
    if (gu("tos", t)) d.tos = narrow32(t);
    if (gu("offset", t)) d.offset = narrow32(t);
    if (gu("CE", t)) d.ce = t != 0;
    if (gu("ECT", t)) d.ect = t != 0;
    if (gu("DF", t)) d.df = t != 0;
    if (gu("frag", t)) d.frag = t != 0;
    if (gu("connection_class", t)) d.connection_class = narrow32(t);
    if (gu("original_size", t)) d.original_size = t;
    if (gu("options_field_set", t)) d.options_set = t != 0;
    if (gi("icmp_type", s)) d.icmp_type = static_cast<std::int32_t>(s);
    if (gu("encap_count", t)) d.encap_count = narrow32(t);
    if (gu("src_hops_module", t)) d.src_hops_module = narrow32(t);
    // The length only: `bytes_size` does not copy the field, and this runs on every datagram.
    if (auto shim = r.bytes_size("MPLS Shim Header")) {
        d.shim_entries = narrow32(*shim / 4);
    }
    return d;
}

bool dgram_set(packet::Packet& pk, const Dgram& d) {
    if (!is_dgram(pk)) return false;
    packet::Record& r = pk.rec_mut();
    bool ok = true;
    auto su = [&r, &ok](std::string_view f, std::uint64_t v) { ok = ok && r.set_uint(f, v).has_value(); };
    auto si = [&r, &ok](std::string_view f, std::int64_t v) { ok = ok && r.set_int(f, v).has_value(); };
    su("orig_len", u(d.orig_len));
    su("frag_len", u(d.frag_len));
    su("ident", u(d.ident) & 0xFFFFu);
    si("ttl", d.ttl);
    su("src_addr", u(d.src.value()));
    su("dest_addr", u(d.dest.value()));
    su("next_addr", u(d.next_addr.value()));
    si("protocol", d.protocol);
    su("tos", u(d.tos) & 0xFFu);
    su("offset", u(d.offset));
    su("CE", d.ce ? 1u : 0u);
    su("ECT", d.ect ? 1u : 0u);
    su("DF", d.df ? 1u : 0u);
    su("frag", d.frag ? 1u : 0u);
    su("connection_class", u(d.connection_class) & 0xFFu);
    su("original_size", d.original_size);
    su("options_field_set", d.options_set ? 1u : 0u);
    si("icmp_type", d.icmp_type);
    su("encap_count", u(d.encap_count) & 0xFFu);
    su("src_hops_module", u(d.src_hops_module));
    return ok;
}

std::uint64_t dgram_own_bits(const Dgram& d) {
    return kIpv4HeaderBits + (d.options_set ? kOptionsBits : 0) + kMplsShimEntryBits * d.shim_entries;
}

std::optional<IcmpEcho> echo_get(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::icmp_echo) return std::nullopt;
    IcmpEcho e;
    const packet::Record& r = pk.rec();
    if (auto v = r.get_int("type")) e.type = static_cast<std::int32_t>(*v);
    if (auto v = r.get_int("code")) e.code = static_cast<std::int32_t>(*v);
    if (auto v = r.get_uint("checksum")) e.checksum = narrow32(*v);
    if (auto v = r.get_uint("identifier")) e.identifier = narrow32(*v);
    if (auto v = r.get_uint("sequence number")) e.sequence = narrow32(*v);
    if (auto v = r.get_int("source module objid")) e.source_module = *v;
    return e;
}

bool echo_set(packet::Packet& pk, const IcmpEcho& e) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::icmp_echo) return false;
    packet::Record& r = pk.rec_mut();
    bool ok = r.set_int("type", e.type).has_value();
    ok = ok && r.set_int("code", e.code).has_value();
    ok = ok && r.set_uint("checksum", u(e.checksum) & 0xFFFFu).has_value();
    ok = ok && r.set_uint("identifier", u(e.identifier) & 0xFFFFu).has_value();
    ok = ok && r.set_uint("sequence number", u(e.sequence) & 0xFFFFu).has_value();
    ok = ok && r.set_int("source module objid", e.source_module).has_value();
    return ok;
}

std::optional<IcmpMessage> icmp_get(const packet::Packet& pk) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::icmp) return std::nullopt;
    IcmpMessage m;
    const packet::Record& r = pk.rec();
    if (auto v = r.get_int("message_type")) m.message_type = static_cast<std::int32_t>(*v);
    if (auto v = r.get_int("code")) m.code = static_cast<std::int32_t>(*v);
    if (auto v = r.get_uint("pointer")) m.pointer = narrow32(*v);
    if (auto v = r.get_uint("next_hop_mtu")) m.next_hop_mtu = narrow32(*v);
    if (auto v = r.get_uint("gateway")) m.gateway = netaddr::Ipv4Address{narrow32(*v)};
    if (auto v = r.get_uint("orig_src")) m.orig_src = netaddr::Ipv4Address{narrow32(*v)};
    if (auto v = r.get_uint("orig_dest")) m.orig_dest = netaddr::Ipv4Address{narrow32(*v)};
    if (auto v = r.get_int("orig_protocol")) m.orig_protocol = static_cast<std::int32_t>(*v);
    if (auto v = r.get_uint("orig_ident")) m.orig_ident = narrow32(*v);
    return m;
}

bool icmp_set(packet::Packet& pk, const IcmpMessage& m) {
    if (!pk.valid() || pk.format() == nullptr || pk.format()->name() != fmt_name::icmp) return false;
    packet::Record& r = pk.rec_mut();
    bool ok = r.set_int("message_type", m.message_type).has_value();
    ok = ok && r.set_int("code", m.code).has_value();
    ok = ok && r.set_uint("pointer", u(m.pointer)).has_value();
    ok = ok && r.set_uint("next_hop_mtu", u(m.next_hop_mtu)).has_value();
    ok = ok && r.set_uint("gateway", u(m.gateway.value())).has_value();
    ok = ok && r.set_uint("orig_src", u(m.orig_src.value())).has_value();
    ok = ok && r.set_uint("orig_dest", u(m.orig_dest.value())).has_value();
    ok = ok && r.set_int("orig_protocol", m.orig_protocol).has_value();
    ok = ok && r.set_uint("orig_ident", u(m.orig_ident)).has_value();
    return ok;
}

std::uint64_t icmp_own_bits(std::int32_t message_type) {
    if (message_type == icmp::msg_echo_request || message_type == icmp::msg_echo_reply) return 0;
    return kIcmpDestUnreachBits;
}

}  // namespace netlab::ip
