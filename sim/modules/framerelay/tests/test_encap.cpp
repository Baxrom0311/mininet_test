// RFC 2427 encapsulation: the charged size, the NLPID, and what the SNAP form costs.
#include <catch2/catch_test_macros.hpp>

#include "netlab/framerelay/formats.hpp"
#include "netlab/packet/format.hpp"
#include "netlab/packet/packet.hpp"

using namespace netlab::framerelay;
using netlab::SimTime;

namespace {

struct Fixture {
    netlab::packet::FormatRegistry reg;
    netlab::packet::PacketIdGenerator ids{1};
    Fixture() { register_formats(reg); }
    netlab::packet::Packet payload(std::uint64_t bits) {
        return netlab::packet::Packet::abstract(ids, SimTime{}, bits);
    }
};

}  // namespace

TEST_CASE("the format registry gains exactly the three Frame Relay formats", "[framerelay][encap]") {
    netlab::packet::FormatRegistry reg;
    register_formats(reg);
    const std::size_t after_first = reg.all().size();
    CHECK(after_first == 3);
    register_formats(reg);  // idempotent
    CHECK(reg.all().size() == after_first);
    REQUIRE(reg.find(fmt_name::kFrFrame) != nullptr);
    // The declared widths add up to the SNAP overhead; the `information` field is a nested
    // packet, so the format is not serialisable and has no fixed size.
    CHECK_FALSE(reg.find(fmt_name::kFrFrame)->serializable());
}

TEST_CASE("an NLPID-encapsulated frame costs 72 bits over its payload", "[framerelay][encap]") {
    Fixture f;
    auto frame = make_frame(f.ids, SimTime{}, f.reg, 16, f.payload(8000));
    REQUIRE(frame.has_value());
    CHECK(frame->own_size_bits() == 72);
    CHECK(frame->size_bits() == 8000 + 72);
    CHECK(frame->get_uint(fr_fd::kNlpid).value_or(0) == kNlpidIpv4);
    CHECK(frame->get_uint(fr_fd::kControl).value_or(0) == kControlUi);
    CHECK(frame->get_uint(fr_fd::kPad).value_or(0xFF) == kPad);
    CHECK(frame->get_uint(fr_fd::kBeginFlag).value_or(0) == kFlag);
    CHECK(frame->get_uint(fr_fd::kEndFlag).value_or(0) == kFlag);
    CHECK(encapsulation_of(*frame) == Encapsulation::Nlpid);
    CHECK(dlci_of(*frame) == 16);
    // The payload is reachable without taking it out, and is unchanged.
    const auto inner = peek_payload(*frame);
    REQUIRE(inner.has_value());
    CHECK(inner->size_bits() == 8000);
}

TEST_CASE("a SNAP-encapsulated frame costs 40 bits more", "[framerelay][encap]") {
    Fixture f;
    auto frame = make_frame(f.ids, SimTime{}, f.reg, 100, f.payload(1000), Encapsulation::Snap, kNlpidSnap,
                            kSnapPidIpv4);
    REQUIRE(frame.has_value());
    CHECK(frame->own_size_bits() == 112);
    CHECK(frame->size_bits() == 1000 + 112);
    CHECK(frame->get_uint(fr_fd::kNlpid).value_or(0) == kNlpidSnap);
    CHECK(frame->get_uint(fr_fd::kSnapPid).value_or(0) == kSnapPidIpv4);
    CHECK(frame->get_uint(fr_fd::kSnapOui).value_or(1) == kSnapOuiEther);
    CHECK(encapsulation_of(*frame) == Encapsulation::Snap);
    CHECK(fr_header_bits(Encapsulation::Snap) - fr_header_bits(Encapsulation::Nlpid) == 40);
}

TEST_CASE("the payload carries no frame overhead of its own", "[framerelay][encap]") {
    Fixture f;
    // A zero-length payload is still a legal frame: just the 9 octets.
    auto empty = make_frame(f.ids, SimTime{}, f.reg, 16, netlab::packet::Packet{});
    REQUIRE(empty.has_value());
    CHECK(empty->size_bits() == 72);
    // Every payload size adds exactly itself.
    for (std::uint64_t bits : {1u, 7u, 8u, 9u, 1500u * 8u}) {
        auto frame = make_frame(f.ids, SimTime{}, f.reg, 16, f.payload(bits));
        REQUIRE(frame.has_value());
        CHECK(frame->size_bits() == bits + 72);
    }
}

TEST_CASE("the notification bits are settable and start clear", "[framerelay][encap]") {
    Fixture f;
    auto frame = make_frame(f.ids, SimTime{}, f.reg, 16, f.payload(80));
    REQUIRE(frame.has_value());
    CHECK_FALSE(fecn_of(*frame));
    CHECK_FALSE(becn_of(*frame));
    CHECK_FALSE(de_of(*frame));
    set_de(*frame, true);
    set_fecn(*frame, true);
    set_becn(*frame, true);
    CHECK(de_of(*frame));
    CHECK(fecn_of(*frame));
    CHECK(becn_of(*frame));
    // Setting a bit never changes the charged size.
    CHECK(frame->size_bits() == 80 + 72);
    // The address-field view agrees with the fields, and survives a wire round trip.
    const AddressField a = address_of(*frame);
    CHECK(a.dlci == 16);
    CHECK(a.de);
    const auto back = decode_address(encode_address(a));
    REQUIRE(back.has_value());
    CHECK(back->dlci == a.dlci);
    CHECK(back->fecn);
    CHECK(back->becn);
    CHECK(back->de);
}

TEST_CASE("a DLCI the field cannot hold is refused at frame construction", "[framerelay][encap]") {
    Fixture f;
    CHECK_FALSE(make_frame(f.ids, SimTime{}, f.reg, 1024, f.payload(80)).has_value());
    CHECK_FALSE(make_frame(f.ids, SimTime{}, f.reg, -2, f.payload(80)).has_value());
    CHECK(make_frame(f.ids, SimTime{}, f.reg, 1023, f.payload(80)).has_value());
}
