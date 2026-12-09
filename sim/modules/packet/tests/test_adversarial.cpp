#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "netlab/packet/packet.hpp"
#include "netlab/packet/bitio.hpp"

using namespace netlab;
using namespace netlab::packet;

static std::shared_ptr<const Format> mk(std::vector<FieldDef> f, std::string n = "f") {
    auto r = Format::make({std::move(n), std::move(f)});
    REQUIRE(r.has_value());
    return *r;
}

TEST_CASE("bitwriter masks excess high bits of value") {
    BitWriter w;
    w.put(0xFFFF, 4);
    w.put(0, 4);
    auto b = w.take();
    REQUIRE(b.size() == 1);
    CHECK(b[0] == std::byte{0xF0});
}

TEST_CASE("64-bit ints at odd offsets and extremes round trip") {
    auto f = mk({FieldDef::uint_("a", 3), FieldDef::uint_("u", 64), FieldDef::int_("i", 64), FieldDef::int_("s", 1),
                 FieldDef::real("d")});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, f);
    REQUIRE(p.set_uint("a", 5));
    REQUIRE(p.set_uint("u", ~0ull));
    REQUIRE(p.set_int("i", INT64_MIN));
    REQUIRE(p.set_int("s", -1));
    REQUIRE(p.set_double("d", -0.0));
    auto b = p.to_bytes();
    REQUIRE(b);
    auto q = Packet::from_bytes(f, *b, ids, SimTime{});
    REQUIRE(q);
    CHECK(*q->packet.get_uint("u") == ~0ull);
    CHECK(*q->packet.get_int("i") == INT64_MIN);
    CHECK(*q->packet.get_int("s") == -1);
    CHECK(std::signbit(*q->packet.get_double("d")));
    CHECK(q->end_bit == 3 + 64 + 64 + 1 + 64);
}

TEST_CASE("1-bit signed range") {
    auto f = mk({FieldDef::int_("s", 1)});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, f);
    CHECK(p.set_int("s", -1));
    CHECK(p.set_int("s", 0));
    CHECK(!p.set_int("s", 1));
    CHECK(!p.set_int("s", -2));
}

TEST_CASE("from_bytes with bit_offset past end / exact end") {
    auto f = mk({FieldDef::uint_("a", 8)});
    PacketIdGenerator ids;
    std::vector<std::byte> d(2, std::byte{0xAB});
    CHECK(!Packet::from_bytes(f, d, ids, SimTime{}, 9));
    CHECK(!Packet::from_bytes(f, d, ids, SimTime{}, 1000000000000ull));
    CHECK(Packet::from_bytes(f, d, ids, SimTime{}, 8));
    CHECK(!Packet::from_bytes(f, d, ids, SimTime{}, 17));
    auto r = Packet::from_bytes(f, d, ids, SimTime{}, 4);
    REQUIRE(r);
    CHECK(*r->packet.get_uint("a") == 0xBA);
}

TEST_CASE("failed from_bytes consumes no id") {
    auto f = mk({FieldDef::uint_("a", 16)});
    PacketIdGenerator ids;
    std::vector<std::byte> d(1);
    CHECK(!Packet::from_bytes(f, d, ids, SimTime{}));
    auto p = Packet::create(ids, SimTime{});
    CHECK(p.id() == 1);
}

TEST_CASE("encapsulating an empty handle must not crash size accounting") {
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 100);
    p.encapsulate(Packet{});
    CHECK(p.size_bits() == 100);
}

TEST_CASE("self encapsulation has no cycle") {
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 10);
    p.encapsulate(p);
    CHECK(p.size_bits() == 20);
    CHECK(p.depth() == 1);
}

TEST_CASE("payload_mut on shared outer does not leak into copy") {
    auto f = mk({FieldDef::uint_("a", 8)});
    PacketIdGenerator ids;
    auto in = Packet::create(ids, SimTime{}, f);
    REQUIRE(in.set_uint("a", 1));
    auto out = Packet::abstract(ids, SimTime{}, 8);
    out.encapsulate(in);
    Packet copy = out;
    REQUIRE(out.payload_mut()->set_uint("a", 9));
    CHECK(*copy.payload()->get_uint("a") == 1);
    CHECK(*in.get_uint("a") == 1);
    CHECK(*out.payload()->get_uint("a") == 9);
}

TEST_CASE("clone gets new id, parent set, shares nothing mutable") {
    auto f = mk({FieldDef::uint_("a", 8)});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, f);
    auto c = p.clone(ids);
    CHECK(c.id() != p.id());
    CHECK(c.parent_id() == p.id());
    CHECK(p.parent_id() == 0);
    REQUIRE(c.set_uint("a", 3));
    CHECK(*p.get_uint("a") == 0);
}

TEST_CASE("ICI COW through packet copies") {
    auto f = mk({FieldDef::uint_("k", 8)}, "ici");
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 8);
    Ici i(f);
    REQUIRE(i.set_uint("k", 1));
    p.set_ici(i);
    Packet q = p;
    REQUIRE(q.ici_mut()->set_uint("k", 2));
    CHECK(*p.ici()->get_uint("k") == 1);
    CHECK(*i.get_uint("k") == 1);
    CHECK(*q.ici()->get_uint("k") == 2);
}

TEST_CASE("trace copies are independent") {
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 8);
    p.add_trace(SimTime{}, "ignored");
    CHECK(p.trace().empty());
    p.enable_trace();
    Packet q = p;
    q.add_trace(SimTime{}, "x");
    CHECK(p.trace().empty());
    CHECK(q.trace().size() == 1);
}

TEST_CASE("fixed strings: exact width, too long rejected, bytes keep trailing zeros") {
    auto f = mk({FieldDef::string("s", 32), FieldDef::bytes("b", 24)});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, f);
    CHECK(p.set_string("s", "abcd"));
    CHECK(!p.set_string("s", "abcde"));
    CHECK(p.set_bytes("b", {std::byte{1}, std::byte{0}}));
    auto b = p.to_bytes();
    REQUIRE(b);
    CHECK(b->size() == 7);
    auto q = Packet::from_bytes(f, *b, ids, SimTime{});
    REQUIRE(q);
    CHECK(*q->packet.get_string("s") == "abcd");
    // short bytes value is zero padded on the wire, so it comes back padded to width
    CHECK(q->packet.get_bytes("b")->size() == 3);
}

TEST_CASE("format validation edge cases") {
    CHECK(!Format::make({"", {}}));
    CHECK(Format::make({"x", {FieldDef::uint_("a", 0)}}));  // width 0 declares a pseudo field
    CHECK(!Format::make({"x", {FieldDef::uint_("a", 65)}}));
    CHECK(!Format::make({"x", {FieldDef::uint_("a", 8), FieldDef::int_("a", 8)}}));
    CHECK(!Format::make({"x", {FieldDef::string("a", 7)}}));
    CHECK(!Format::make({"x", {FieldDef::uint_("", 8)}}));
    auto e = mk({});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, e);
    CHECK(p.size_bits() == 0);
    auto b = p.to_bytes();
    REQUIRE(b);
    CHECK(b->empty());
    CHECK(Packet::from_bytes(e, {}, ids, SimTime{}));
}

TEST_CASE("abstract override blocks serialization, also for inner layers") {
    auto f = mk({FieldDef::uint_("a", 8)});
    PacketIdGenerator ids;
    auto in = Packet::abstract(ids, SimTime{}, 64);
    auto out = Packet::create(ids, SimTime{}, f);
    out.encapsulate(in);
    CHECK(!out.to_bytes());
    CHECK(out.size_bits() == 72);
}

TEST_CASE("wrong-kind and unknown accessors fail, packet w/o format") {
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 8);
    CHECK(!p.set_uint("a", 1));
    CHECK(!p.get_uint("a"));
}

TEST_CASE("ids unique across streams and deterministic") {
    PacketIdGenerator a(1), b(2), a2(1);
    CHECK(a.next() != b.next());
    a2.next();
    CHECK(a.next() == a2.next());
}

TEST_CASE("deep nesting destructor and copy (1000 layers)") {
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 1);
    for (int i = 0; i < 1000; ++i) {
        auto o = Packet::abstract(ids, SimTime{}, 1);
        o.encapsulate(std::move(p));
        p = std::move(o);
    }
    CHECK(p.size_bits() == 1001);
    CHECK(p.depth() == 1000);
}
