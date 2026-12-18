#include "netlab/tcp/formats.hpp"

#include <utility>

#include "netlab/process/kp.hpp"

namespace netlab::tcp {
namespace {

using packet::FieldDef;
using packet::FormatDef;

void add_format(process::Network& net, FormatDef def) {
    (void)net.formats().add(std::move(def));
}

// For the two ICIs the transport shares with the network layer: another module of the same stack
// (udp, or ip) declares them too, and the declarations have to agree field for field. Yielding
// silently to whatever was registered first -- which is what this did until 2026-12-17 -- loses
// every write to a field the other definition does not have, and a destination address lost that
// way cannot be told from one never written. See sim/docs/tcp.md section 2.
void add_shared_format(process::Network& net, FormatDef def) {
    const std::string name = def.name;
    if (auto r = net.formats().add_shared(std::move(def)); !r) {
        (void)process::kp::op_sim_error(process::kp::OPC_SIM_ERROR_ABORT,
                                        "tcp: the ICI format '" + name + "' cannot be shared", r.error().message);
    }
}

std::uint32_t get_u32(const packet::Packet& pk, std::string_view f) {
    auto v = pk.get_uint(f);
    return v ? static_cast<std::uint32_t>(*v) : 0u;
}
std::int32_t get_i32(const packet::Packet& pk, std::string_view f) {
    auto v = pk.get_int(f);
    return v ? static_cast<std::int32_t>(*v) : 0;
}

}  // namespace

void register_tcp_formats(process::Network& net) {
    add_format(net, FormatDef{std::string(kSegFormat),
                              {FieldDef::uint_("src_port", 16), FieldDef::uint_("dest_port", 16),
                               FieldDef::uint_("seq_num", 32), FieldDef::uint_("ack_num", 32),
                               FieldDef::uint_("data_len", 32), FieldDef::uint_("flags", 8),
                               FieldDef::uint_("rcv_win", 16), FieldDef::uint_("urgent_pointer", 16),
                               FieldDef::uint_("checksum", 16), FieldDef::int_("local_key", 32),
                               FieldDef::int_("remote_key", 32), FieldDef::uint_("MSS Option", 32),
                               FieldDef::uint_("SACK-Permitted Option", 32),
                               FieldDef::uint_("Window Scaling Option", 32), FieldDef::uint_("SACK Option count", 32),
                               FieldDef::bytes("SACK Option blocks"), FieldDef::uint_("Timestamp Option value", 32),
                               FieldDef::uint_("Timestamp Option echo", 32), FieldDef::uint_("set_options", 8),
                               FieldDef::packet("data")}});
    add_format(net, FormatDef{std::string(kDataFormat),
                              {FieldDef::uint_("end_seq", 32), FieldDef::packet("app_pk"), FieldDef::packet("more")}});
    add_format(net, FormatDef{std::string(kCommandIci),
                              {FieldDef::int_("conn_id", 32), FieldDef::int_("strm_index", 32),
                               FieldDef::uint_("rem_addr", 32), FieldDef::int_("rem_port", 32),
                               FieldDef::int_("local_port", 32), FieldDef::int_("num_pks", 32),
                               FieldDef::int_("urgent", 32), FieldDef::int_("Type of Service", 32),
                               FieldDef::int_("local_key", 32), FieldDef::uint_("local_addr", 32),
                               FieldDef::int_("inet_support", 32), FieldDef::int_("routing instance", 32),
                               FieldDef::int_("flags", 32)}});
    add_format(net, FormatDef{std::string(kStatusIci),
                              {FieldDef::int_("conn_id", 32), FieldDef::int_("status", 32),
                               FieldDef::int_("urgent", 32), FieldDef::int_("ICI type", 32),
                               FieldDef::int_("packet count", 32)}});
    for (std::string_view name : {kOpenIndIci, kOpenIndInetIci})
        add_format(net, FormatDef{std::string(name),
                                  {FieldDef::int_("conn id", 32), FieldDef::uint_("rem addr", 32),
                                   FieldDef::int_("local port", 32), FieldDef::int_("accept status", 32),
                                   FieldDef::int_("rem port", 32), FieldDef::int_("ICI type", 32)}});
    // The two ICIs between a transport and ip_encap. These are the reference's own field lists,
    // in the reference's order, read off `ip/inet_encap_req.ic.m` and `ip/inet_encap_ind.ic.m`:
    // thirteen fields each, with the two addresses and `interface_received` carried as the
    // canonical text of an address of either family (the reference declares them `structure`,
    // InetT_Address) and `RSVP Packet Route Info` as an opaque handle. The `udp` module declares
    // the same two formats; the declarations are identical on purpose and
    // netlab_validate_tests/test_format_agreement.cpp fails if they ever drift apart.
    //
    // Until 2026-12-17 this module declared six fields with 32-bit unsigned addresses instead,
    // plus a `protocol` field the reference does not have and nothing here ever wrote.
    // The third argument of each int_ is the default ip/inet_encap_req.ic.m declares for that
    // attribute (`strings -n 1` renders one record per attribute as
    // `@@@<name>@<type>@<default>@<flag>@`). Until 2026-12-18 none was declared, every attribute
    // started at zero, and because TcpConn::send_segment below sets only the five attributes the
    // reference's TCP sets, ip read TTL == 0 and out_intf_index == 0 and forced every segment out
    // of interface 0 with no route lookup (finding K1).
    //
    // `dest_addr` and `multicast_major_port` carry an EMPTY default there, which means "no value
    // until written", and `op_ici_attr_get` FAILS for them (finding K2) -- so they are left
    // undeclared here, which is what makes them unset.
    //
    // `src_addr` is declared OPC_NIL, and the distinction is the whole of K2. When K1 added these
    // defaults this comment said OPC_NIL "is the empty string, already the kind's zero" and left it
    // undeclared -- true about the VALUE and wrong about the STATE. A field the reference declares
    // `@OPC_NIL@` HAS a value and reads as set; one declared `@@` has none. Leaving it undeclared
    // made the get fail on a field the reference answers. `rip/udp_command_inet.ic.m` carries both
    // tokens three lines apart, so they are not two spellings of one thing.
    add_shared_format(net, FormatDef{std::string(kEncapReqIci),
                                     {FieldDef::int_("connection_class", 0, 0), FieldDef::string("dest_addr"),
                                      FieldDef::int_("multicast_major_port", 0), FieldDef::int_("Type of Service", 0, 0),
                                      FieldDef::string("src_addr", 0, std::string{}), FieldDef::int_("RSVP Packet Route Info", 64, 0),
                                      FieldDef::int_("multicast_minor_port", 0, 0), FieldDef::int_("TTL", 0, 32),
                                      FieldDef::int_("ECN", 0, 0), FieldDef::int_("out_intf_index", 0, -50),
                                      FieldDef::int_("version", 0, 6), FieldDef::int_("src_mac_addr", 64, -1),
                                      FieldDef::int_("vrf_index", 0, -1)}});
    // ip/inet_encap_ind.ic.m: the two interface attributes and the two ports carry an empty
    // default (finding K2); the rest are declared here.
    add_shared_format(net, FormatDef{std::string(kEncapIndIci),
                                     {FieldDef::string("src_addr"), FieldDef::string("interface_received"),
                                      FieldDef::int_("iface_mtu", 0), FieldDef::real("iface_reliability"),
                                      FieldDef::real("iface_load"), FieldDef::real("iface_speed"),
                                      FieldDef::int_("Type of Service", 0, 0), FieldDef::int_("major_port_received", 0),
                                      FieldDef::int_("minor_port_received", 0),
                                      FieldDef::int_("congestion_experienced", 0, 0), FieldDef::string("dest_addr"),
                                      FieldDef::int_("incoming_intf_index", 0, -50),
                                      FieldDef::int_("vrf_index", 0, -1)}});
}

std::uint32_t segment_header_bytes(const SegFields& f) {
    std::uint32_t bytes = kHeaderBytes;
    if (f.option(opt::mss)) bytes += kMssOptionBytes;
    if (f.option(opt::window_scale)) bytes += kWindowScaleOptionBytes;
    if (f.option(opt::sack_permitted)) bytes += kSackPermittedOptionBytes;
    if (f.option(opt::timestamps)) bytes += kTimestampOptionBytes;
    if (f.option(opt::sack) && !f.sack.empty())
        bytes += kKindLengthBytes + kSackBlockBytes * static_cast<std::uint32_t>(f.sack.size());
    return bytes;
}

netaddr::TcpHeader rfc_header(const SegFields& f) {
    netaddr::TcpHeader h;
    h.src_port = netaddr::Port{static_cast<std::uint16_t>(f.src_port & 0xFFFF)};
    h.dst_port = netaddr::Port{static_cast<std::uint16_t>(f.dest_port & 0xFFFF)};
    h.seq = f.seq;
    h.ack = f.ack;
    h.flags = static_cast<std::uint16_t>(f.flags);
    h.window = static_cast<std::uint16_t>(f.rcv_win > kMaxWindowUnscaled ? kMaxWindowUnscaled : f.rcv_win);
    h.urgent_pointer = static_cast<std::uint16_t>(f.urgent_pointer);
    if (f.option(opt::mss)) h.options.mss = static_cast<std::uint16_t>(f.mss);
    if (f.option(opt::window_scale)) h.options.window_scale = static_cast<std::uint8_t>(f.window_scale);
    if (f.option(opt::sack_permitted)) h.options.sack_permitted = true;
    if (f.option(opt::timestamps)) h.options.timestamps = netaddr::TcpTimestamps{f.ts_value, f.ts_echo};
    if (f.option(opt::sack))
        for (const SackBlock& b : f.sack) h.options.sack.push_back(netaddr::TcpSackBlock{b.left, b.right});
    return h;
}

SegFields seg_from_rfc(const netaddr::TcpHeader& h, std::uint32_t data_bytes) {
    SegFields f;
    f.src_port = h.src_port.value();
    f.dest_port = h.dst_port.value();
    f.seq = h.seq;
    f.ack = h.ack;
    f.flags = h.flags;
    f.rcv_win = h.window;
    f.urgent_pointer = h.urgent_pointer;
    f.data_len = data_bytes + (h.has(netaddr::tcp_flags::syn) ? 1u : 0u) + (h.has(netaddr::tcp_flags::fin) ? 1u : 0u);
    if (h.options.mss) {
        f.set_option(opt::mss);
        f.mss = *h.options.mss;
    }
    if (h.options.window_scale) {
        f.set_option(opt::window_scale);
        f.window_scale = *h.options.window_scale;
    }
    if (h.options.sack_permitted) f.set_option(opt::sack_permitted);
    if (h.options.timestamps) {
        f.set_option(opt::timestamps);
        f.ts_value = h.options.timestamps->value;
        f.ts_echo = h.options.timestamps->echo_reply;
    }
    if (!h.options.sack.empty()) {
        f.set_option(opt::sack);
        for (const auto& b : h.options.sack) f.sack.push_back(SackBlock{b.left, b.right});
    }
    return f;
}

process::KpResult<packet::Packet> create_segment(const SegFields& f, std::vector<DataPiece> data) {
    using namespace netlab::process;
    auto seg = kp::op_pk_create_fmt(kSegFormat);
    if (!seg) return seg;
    packet::Packet& pk = *seg;
    (void)pk.set_uint("src_port", static_cast<std::uint64_t>(f.src_port < 0 ? 0 : f.src_port));
    (void)pk.set_uint("dest_port", static_cast<std::uint64_t>(f.dest_port < 0 ? 0 : f.dest_port));
    (void)pk.set_uint("seq_num", f.seq);
    (void)pk.set_uint("ack_num", f.ack);
    (void)pk.set_uint("data_len", f.data_len);
    (void)pk.set_uint("flags", f.flags & 0xFFu);
    (void)pk.set_uint("rcv_win", f.rcv_win > 0xFFFFu ? 0xFFFFu : f.rcv_win);
    (void)pk.set_uint("urgent_pointer", f.urgent_pointer & 0xFFFFu);
    (void)pk.set_int("local_key", f.local_key);
    (void)pk.set_int("remote_key", f.remote_key);
    (void)pk.set_uint("set_options", f.set_options);
    if (f.option(opt::mss)) (void)pk.set_uint("MSS Option", f.mss);
    if (f.option(opt::sack_permitted)) (void)pk.set_uint("SACK-Permitted Option", 1);
    if (f.option(opt::window_scale)) (void)pk.set_uint("Window Scaling Option", f.window_scale);
    if (f.option(opt::timestamps)) {
        (void)pk.set_uint("Timestamp Option value", f.ts_value);
        (void)pk.set_uint("Timestamp Option echo", f.ts_echo);
    }
    if (f.option(opt::sack) && !f.sack.empty()) {
        (void)pk.set_uint("SACK Option count", static_cast<std::uint32_t>(f.sack.size()));
        packet::Bytes blocks;
        blocks.reserve(f.sack.size() * 8);
        for (const SackBlock& b : f.sack)
            for (Seq v : {b.left, b.right})
                for (int shift = 24; shift >= 0; shift -= 8)
                    blocks.push_back(static_cast<std::byte>((v >> shift) & 0xFFu));
        (void)pk.set_bytes("SACK Option blocks", std::move(blocks));
    }
    // Attach the application packets as a chain through the `more` field, newest last.
    if (!data.empty()) {
        std::optional<packet::Packet> chain;
        for (std::size_t i = data.size(); i > 0; --i) {
            auto rec = kp::op_pk_create_fmt(kDataFormat);
            if (!rec) return rec;
            // The chain's records are bookkeeping, not wire structure: they occupy no bits, and
            // the application packets they carry are charged through the segment's own size
            // below. A structural override says that; the bulk size would now ADD to the fields
            // rather than replace them (finding K4).
            rec->set_abstract_size(0);
            (void)rec->set_uint("end_seq", data[i - 1].end_seq);
            (void)rec->set_packet("app_pk", data[i - 1].pk);
            if (chain) (void)rec->set_packet("more", *chain);
            chain = std::move(*rec);
        }
        (void)pk.set_packet("data", *chain);
    }
    // The segment occupies exactly its header plus its data, whatever widths our option fields
    // declare, so this is a structural override and not a bulk size (finding K4).
    pk.set_abstract_size((segment_header_bytes(f) + f.data_bytes()) * 8ull);
    return seg;
}

SegFields read_segment(const packet::Packet& pk) {
    SegFields f;
    f.src_port = static_cast<int>(get_u32(pk, "src_port"));
    f.dest_port = static_cast<int>(get_u32(pk, "dest_port"));
    f.seq = get_u32(pk, "seq_num");
    f.ack = get_u32(pk, "ack_num");
    f.data_len = get_u32(pk, "data_len");
    f.flags = get_u32(pk, "flags");
    f.rcv_win = get_u32(pk, "rcv_win");
    f.urgent_pointer = get_u32(pk, "urgent_pointer");
    f.local_key = get_i32(pk, "local_key");
    f.remote_key = get_i32(pk, "remote_key");
    f.set_options = get_u32(pk, "set_options");
    f.mss = get_u32(pk, "MSS Option");
    f.window_scale = get_u32(pk, "Window Scaling Option");
    f.ts_value = get_u32(pk, "Timestamp Option value");
    f.ts_echo = get_u32(pk, "Timestamp Option echo");
    if (f.option(opt::sack)) {
        const std::uint32_t count = get_u32(pk, "SACK Option count");
        auto blocks = pk.get_bytes("SACK Option blocks");
        if (blocks && blocks->size() >= count * 8) {
            for (std::uint32_t i = 0; i < count; ++i) {
                Seq v[2] = {0, 0};
                for (int half = 0; half < 2; ++half)
                    for (int b = 0; b < 4; ++b)
                        v[half] = (v[half] << 8) |
                                  static_cast<std::uint32_t>((*blocks)[i * 8 + static_cast<std::size_t>(half) * 4 +
                                                                       static_cast<std::size_t>(b)]);
                f.sack.push_back(SackBlock{v[0], v[1]});
            }
        }
    }
    return f;
}

std::vector<DataPiece> take_segment_data(packet::Packet& pk) {
    std::vector<DataPiece> out;
    auto node = pk.get_packet("data");
    if (!node) return out;
    packet::Packet cur = std::move(*node);
    while (true) {
        DataPiece piece;
        auto end = cur.get_uint("end_seq");
        piece.end_seq = end ? static_cast<Seq>(*end) : 0u;
        auto app = cur.get_packet("app_pk");
        if (app) piece.pk = std::move(*app);
        out.push_back(std::move(piece));
        auto more = cur.get_packet("more");
        if (!more || !more->valid()) break;
        cur = std::move(*more);
    }
    (void)process::kp::op_pk_nfd_strip(pk, "data");
    return out;
}

}  // namespace netlab::tcp
