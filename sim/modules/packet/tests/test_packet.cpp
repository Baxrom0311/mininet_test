#include <catch2/catch_test_macros.hpp>

#include "netlab/packet/packet.hpp"

using namespace netlab::packet;
using netlab::SimTime;

namespace {
std::shared_ptr<const Format> fmt(FormatDef d) { return *Format::make(std::move(d)); }
std::shared_ptr<const Format> hdr() {
    return fmt({"hdr", {FieldDef::uint_("ttl", 8), FieldDef::int_("off", 12), FieldDef::real("x"),
                        FieldDef::string("name", 32)}});
}
}  // namespace

TEST_CASE("size accounting: fields, payload, abstract override") {
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime::from_us(1), hdr());
    CHECK(p.size_bits() == 8 + 12 + 64 + 32);
    CHECK(p.creation_time() == SimTime::from_us(1));

    auto var = fmt({"var", {FieldDef::bytes("data"), FieldDef::uint_("n", 4)}});
    auto q = Packet::create(ids, SimTime{}, var);
    CHECK(q.size_bits() == 4);
    REQUIRE(q.set_bytes("data", Bytes(10, std::byte{1})));
    CHECK(q.size_bits() == 84);

    p.encapsulate(q);
    CHECK(p.size_bits() == 116 + 84);
    p.set_abstract_size(1000);  // replaces own layer only
    CHECK(p.own_size_bits() == 1000);
    CHECK(p.size_bits() == 1084);
    p.set_abstract_size(std::nullopt);
    CHECK(p.size_bits() == 200);

    auto a = Packet::abstract(ids, SimTime{}, 12000);
    CHECK(a.size_bits() == 12000);
    CHECK(a.format() == nullptr);
}

TEST_CASE("typed field access and validation") {
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, hdr());
    CHECK(p.set_uint("ttl", 255));
    CHECK(p.set_uint("ttl", 256).error().code == Errc::out_of_range);
    CHECK(p.set_int("off", -2048));
    CHECK(p.set_int("off", 2048).error().code == Errc::out_of_range);
    CHECK(p.set_int("ttl", 1).error().code == Errc::type_mismatch);
    CHECK(p.set_uint("nope", 1).error().code == Errc::unknown_field);
    CHECK(p.set_string("name", "toolong").error().code == Errc::out_of_range);
    CHECK(p.set_double("x", 2.5));
    CHECK(*p.get_uint("ttl") == 255);
    CHECK(*p.get_int("off") == -2048);
    CHECK(*p.get_double("x") == 2.5);
    CHECK(p.get_string("ttl").error().code == Errc::type_mismatch);
}

TEST_CASE("encapsulation depth and decapsulation") {
    PacketIdGenerator ids;
    auto f = fmt({"l", {FieldDef::uint_("v", 8)}});
    Packet top = Packet::create(ids, SimTime{}, f);
    CHECK(top.depth() == 0);
    CHECK(top.payload() == nullptr);
    Packet cur = Packet::create(ids, SimTime{}, f);
    for (int i = 0; i < 50; ++i) {
        Packet outer = Packet::create(ids, SimTime{}, f);
        outer.encapsulate(std::move(cur));
        cur = std::move(outer);
    }
    CHECK(cur.depth() == 50);
    CHECK(cur.size_bits() == 51 * 8);
    auto in = cur.decapsulate();
    REQUIRE(in);
    CHECK(in->depth() == 49);
    CHECK(cur.depth() == 0);
    CHECK_FALSE(cur.decapsulate());
}

TEST_CASE("copy-on-write semantics") {
    PacketIdGenerator ids;
    auto a = Packet::create(ids, SimTime{}, hdr());
    REQUIRE(a.set_uint("ttl", 10));
    Packet b = a;
    CHECK(a.shares_storage_with(b));
    CHECK(a.id() == b.id());
    CHECK(a.use_count() == 2);
    REQUIRE(b.set_uint("ttl", 20));  // detaches b
    CHECK_FALSE(a.shares_storage_with(b));
    CHECK(*a.get_uint("ttl") == 10);
    CHECK(*b.get_uint("ttl") == 20);
    CHECK(a.id() == b.id());

    // Reads never detach.
    Packet c = a;
    (void)c.get_uint("ttl");
    (void)c.size_bits();
    CHECK(a.shares_storage_with(c));

    // Payload is COW too: mutating through the outer copy leaves the original untouched.
    auto inner = Packet::create(ids, SimTime{}, hdr());
    REQUIRE(inner.set_uint("ttl", 1));
    a.encapsulate(inner);
    Packet d = a;
    REQUIRE(d.payload_mut()->set_uint("ttl", 2));
    CHECK(*a.payload()->get_uint("ttl") == 1);
    CHECK(*d.payload()->get_uint("ttl") == 2);
    CHECK(*inner.get_uint("ttl") == 1);

    // clone gets a fresh identity with a parent link.
    Packet e = a.clone(ids);
    CHECK(e.id() != a.id());
    CHECK(e.parent_id() == a.id());
    CHECK(*e.get_uint("ttl") == 10);
    REQUIRE(e.set_uint("ttl", 99));
    CHECK(*a.get_uint("ttl") == 10);
}

TEST_CASE("packet ids are deterministic and stream-partitioned") {
    PacketIdGenerator g1, g2;
    for (int i = 1; i <= 5; ++i) {
        CHECK(Packet::abstract(g1, SimTime{}, 1).id() == static_cast<PacketId>(i));
        CHECK(Packet::abstract(g2, SimTime{}, 1).id() == static_cast<PacketId>(i));
    }
    PacketIdGenerator s7(7);
    CHECK(Packet::abstract(s7, SimTime{}, 1).id() == ((PacketId{7} << 48) | 1));
}

TEST_CASE("ici: typed bag, COW, attach to packets") {
    FormatRegistry reg;
    auto f = *reg.add({"ici_rx", {FieldDef::uint_("iface", 8), FieldDef::real("snr")}});
    Ici i(f);
    REQUIRE(i.set_uint("iface", 3));
    REQUIRE(i.set_double("snr", 12.5));
    Ici j = i;
    CHECK(i.shares_storage_with(j));
    REQUIRE(j.set_uint("iface", 4));
    CHECK(*i.get_uint("iface") == 3);
    CHECK(*j.get_uint("iface") == 4);

    // rec_shared_mut: an installed command ICI is shared by pointer, so a callee's write is seen
    // by the caller (how a transport command ICI returns a connection id).
    Ici cmd(f);
    REQUIRE(cmd.set_uint("iface", 1));
    Ici callee = cmd;
    CHECK(cmd.shares_storage_with(callee));
    REQUIRE(callee.rec_shared_mut().set_uint("iface", 7));
    CHECK(cmd.shares_storage_with(callee));
    CHECK(*cmd.get_uint("iface") == 7);

    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 8);
    CHECK(p.ici() == nullptr);
    p.set_ici(i);
    Packet q = p;
    REQUIRE(q.ici_mut()->set_uint("iface", 9));
    CHECK(*p.ici()->get_uint("iface") == 3);
    CHECK(*q.ici()->get_uint("iface") == 9);
    q.clear_ici();
    CHECK(q.ici() == nullptr);
    CHECK(p.ici() != nullptr);
}

TEST_CASE("trace is optional and records only when enabled") {
    PacketIdGenerator ids;
    auto p = Packet::abstract(ids, SimTime{}, 8);
    p.add_trace(SimTime::from_ns(1), "ignored");
    CHECK(p.trace().empty());
    p.enable_trace();
    Packet q = p;
    q.add_trace(SimTime::from_ns(2), "queue");
    CHECK(p.trace().empty());
    REQUIRE(q.trace().size() == 1);
    CHECK(q.trace()[0].what == "queue");
}

TEST_CASE("nested packet field") {
    PacketIdGenerator ids;
    auto f = fmt({"wrap", {FieldDef::uint_("k", 4), FieldDef::packet("inner")}});
    auto w = Packet::create(ids, SimTime{}, f);
    CHECK(w.size_bits() == 4);
    auto in = Packet::abstract(ids, SimTime{}, 100);
    REQUIRE(w.set_packet("inner", in));
    CHECK(w.size_bits() == 104);
    CHECK(w.get_packet("inner")->id() == in.id());
    CHECK(w.to_bytes().error().code == Errc::not_serializable);
    // storing the null (default) value clears the field again
    REQUIRE(w.rec_mut().set_at(1, default_value(FieldKind::Packet)));
    CHECK(w.size_bits() == 4);
    CHECK(w.get_packet("inner").error().code == Errc::invalid_argument);
    CHECK(in.size_bits() == 100);  // the removed packet is unaffected
}

TEST_CASE("simulator attributes live in the packet body") {
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime::from_us(1), hdr());
    CHECK(p.attrs().priority == 0.0);
    CHECK(p.attrs().creator == kNoOwner);
    CHECK(p.attrs().stamp_owner == kNoOwner);
    p.attrs_mut().priority = 3.5;
    p.attrs_mut().creator = 7;

    // a copy is the same logical packet: shared body, shared attributes
    Packet c = p;
    CHECK(c.shares_storage_with(p));
    CHECK(c.attrs().priority == 3.5);
    c.attrs_mut().priority = 9.0;  // detaches
    CHECK_FALSE(c.shares_storage_with(p));
    CHECK(p.attrs().priority == 3.5);
    CHECK(c.attrs().creator == 7);

    // clone: new identity, attributes carried over
    Packet k = p.clone(ids);
    CHECK(k.id() != p.id());
    CHECK(k.attrs().priority == 3.5);
    CHECK(k.attrs().creator == 7);
    k.attrs_mut().stamp_time = SimTime::from_ms(2);
    k.attrs_mut().stamp_owner = 11;
    CHECK(p.attrs().stamp_owner == kNoOwner);

    // attributes of an encapsulated packet are kept with it and come back on decapsulation
    auto outer = Packet::abstract(ids, SimTime::from_us(2), 64);
    outer.encapsulate(k);
    auto inner = outer.decapsulate();
    REQUIRE(inner);
    CHECK(inner->attrs().stamp_owner == 11);
    CHECK(inner->attrs().priority == 3.5);
}
