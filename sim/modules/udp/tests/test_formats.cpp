// The packet and ICI formats, the address value type, and the datagram's size arithmetic.
#include <catch2/catch_test_macros.hpp>

#include "netlab/packet/packet.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/formats.hpp"
#include "netlab/udp/inet_address.hpp"
#include "netlab/udp/tpal.hpp"
#include "netlab/udp/udp.hpp"

using namespace netlab;
using namespace netlab::udp;
using namespace netlab::process;

TEST_CASE("every UDP/TPAL format registers and keeps its declared widths") {
    packet::FormatRegistry reg;
    REQUIRE(formats::register_all(reg));
    REQUIRE(formats::register_all(reg));  // idempotent: another module may register the same names

    auto dgram = reg.find(formats::udp_dgram_v2_name);
    REQUIRE(dgram);
    // Only the 8-byte header structure has a width; the five numbers inside it are pseudo
    // fields and `data` inherits the payload's size.
    REQUIRE(dgram->fields().size() == 7);
    CHECK(dgram->fields()[0].bits == 64);
    for (std::size_t i = 1; i < 6; ++i) CHECK(dgram->fields()[i].bits == 0);
    CHECK(dgram->fields()[6].kind == packet::FieldKind::Packet);
    CHECK_FALSE(dgram->serializable());

    auto v3 = reg.find(formats::udp_command_v3_name);
    REQUIRE(v3);
    CHECK(v3->fields().size() == 14);
    CHECK(v3->index_of("rem_addr").has_value());
    CHECK(v3->fields()[*v3->index_of("rem_addr")].bits == 32);
    CHECK(v3->index_of("routing instance").has_value());

    auto inet = reg.find(formats::udp_command_inet_name);
    REQUIRE(inet);
    CHECK(inet->fields().size() == 14);
    // The inet form carries addresses as text, the v3 form as IPv4 integers.
    CHECK(inet->fields()[*inet->index_of("rem_addr")].kind == packet::FieldKind::String);

    for (auto name : {formats::inet_encap_req_name, formats::inet_encap_ind_name, formats::ip_encap_req_v4_name,
                      formats::ip_encap_ind_v4_name})
        CHECK(reg.find(name) != nullptr);
    REQUIRE(reg.find(formats::tpal_req_name));
    // The reference's fourteen fields plus our own `Want Indication` (the reference passes that
    // one as a C argument of open_process instead; spec section 5.1).
    CHECK(reg.find(formats::tpal_req_name)->fields().size() == 15);
    CHECK(reg.find(formats::tpal_req_name)->index_of("Want Indication").has_value());
    REQUIRE(reg.find(formats::tpal_ind_name));
    CHECK(reg.find(formats::tpal_ind_name)->fields().size() == 8);
    REQUIRE(reg.find(formats::tpal_serv_reg_name));
    CHECK(reg.find(formats::tpal_serv_reg_name)->fields().size() == 5);
}

TEST_CASE("a datagram is the 8-byte header plus its payload") {
    packet::FormatRegistry reg;
    REQUIRE(formats::register_all(reg));
    packet::PacketIdGenerator ids(0);

    auto payload = packet::Packet::abstract(ids, SimTime{}, 8000);
    auto dgram = packet::Packet::create(ids, SimTime{}, reg.find(formats::udp_dgram_v2_name));
    CHECK(dgram.size_bits() == 64);  // the header alone
    REQUIRE(dgram.set_packet(formats::fd_data, payload));
    CHECK(dgram.size_bits() == 64 + 8000);

    // Writing the pseudo fields never changes the size, and they take values the wire header
    // could not hold (the reference initialises the ports to -1).
    REQUIRE(dgram.set_int(formats::fd_src_port, -1));
    REQUIRE(dgram.set_int(formats::fd_dest_port, 65535));
    REQUIRE(dgram.set_int(formats::fd_length, 1008));
    REQUIRE(dgram.set_int(formats::fd_checksum, 0));
    REQUIRE(dgram.set_int(formats::fd_src_minor_port, -1));
    CHECK(dgram.size_bits() == 64 + 8000);
    CHECK(*dgram.get_int(formats::fd_src_port) == -1);
    CHECK(*dgram.get_int(formats::fd_length) == 1008);
}

TEST_CASE("the TPAL wrapper adds no size of its own") {
    packet::FormatRegistry reg;
    REQUIRE(formats::register_all(reg));
    packet::PacketIdGenerator ids(0);
    auto app = packet::Packet::abstract(ids, SimTime{}, 4096);
    auto w = packet::Packet::create(ids, SimTime{}, reg.find(formats::tpal_wrapper_name));
    CHECK(w.size_bits() == 0);
    REQUIRE(w.set_packet("payload", app));
    CHECK(w.size_bits() == 4096);
}

TEST_CASE("InetAddress round-trips both families and the invalid value") {
    CHECK_FALSE(InetAddress::invalid().valid());
    CHECK(InetAddress::invalid().to_string().empty());
    CHECK(InetAddress::invalid().to_ipv4_int() == kIpv4AddrInvalid);

    auto a = InetAddress::parse("192.0.2.7");
    REQUIRE(a);
    CHECK(a->is_v4());
    CHECK(a->to_string() == "192.0.2.7");
    CHECK(InetAddress::from_ipv4_int(a->to_ipv4_int()) == *a);

    auto six = InetAddress::parse("2001:db8::1");
    REQUIRE(six);
    CHECK(six->is_v6());
    CHECK(six->to_string() == "2001:db8::1");
    // An IPv6 address has no IPv4 integer form, so it reads back as invalid.
    CHECK(six->to_ipv4_int() == kIpv4AddrInvalid);

    // 254.254.254.254 is the invalid marker, so it must not survive the integer round trip.
    CHECK_FALSE(InetAddress::from_ipv4_int(kIpv4AddrInvalid).valid());

    CHECK(InetAddress::broadcast_v4().is_limited_broadcast());
    CHECK(InetAddress::parse("224.0.0.9")->is_multicast());
    CHECK(name_is_ip_mcast_addr("224.0.0.9"));
    CHECK(name_is_ip_mcast_addr("ff02::5"));
    CHECK_FALSE(name_is_ip_mcast_addr("10.0.0.1"));
    CHECK_FALSE(name_is_ip_mcast_addr("server_1"));
    CHECK_FALSE(InetAddress::parse("not an address").has_value());
    CHECK(InetAddress::parse("")->valid() == false);
}

TEST_CASE("session handles carry their transport and are never zero") {
    const ObjId transport = 42;
    const SessionId s = make_session_id(transport, 1);
    CHECK(s != kNoSession);
    CHECK(session_transport(s) == transport);
    CHECK(transport_id_of(transport) == 43);
    CHECK(session_transport(make_session_id(transport, 7)) == transport);
    CHECK(make_session_id(transport, 1) != make_session_id(transport, 2));
}

TEST_CASE("register_udp refuses to run if another module holds one of its model names") {
    // Dropping the result of the model registration would let every node of the scenario run a
    // foreign process model under the name `tpal_v3`, silently.
    NetworkConfig cfg;
    Network net(cfg);
    // A different model registered under our name.
    REQUIRE(net.models().add<UdpProcess>(std::string(kTpalModel)));
    const auto r = register_udp(net);
    CHECK_FALSE(r);
    if (!r) CHECK(r.error().message.find(kTpalModel) != std::string::npos);

    // On a clean network it succeeds, and a second call on the same network is tolerated (the
    // formats and the models are already there).
    Network clean(cfg);
    CHECK(register_udp(clean));
    CHECK(register_udp(clean));
}
