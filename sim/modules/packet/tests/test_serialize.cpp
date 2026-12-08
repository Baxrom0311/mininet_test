#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <random>

#include "netlab/packet/bitio.hpp"
#include "netlab/packet/packet.hpp"

using namespace netlab::packet;
using netlab::SimTime;

namespace {
std::shared_ptr<const Format> fmt(FormatDef d) { return *Format::make(std::move(d)); }
Bytes B(std::initializer_list<unsigned> v) {
    Bytes b;
    for (auto x : v) b.push_back(static_cast<std::byte>(x));
    return b;
}
}  // namespace

TEST_CASE("bit io is big-endian MSB first") {
    BitWriter w;
    w.put(0b101, 3);
    w.put(0b01, 2);
    w.put(0xABC, 12);
    CHECK(w.bit_size() == 17);
    auto bytes = w.take();
    REQUIRE(bytes.size() == 3);
    // 101 01 101010111100 -> 10101101 01011110 0(0000000)
    CHECK(bytes == B({0b10101101, 0b01011110, 0b00000000}));
    BitReader r(bytes);
    CHECK(*r.get(3) == 0b101);
    CHECK(*r.get(2) == 0b01);
    CHECK(*r.get(12) == 0xABC);
    CHECK(r.get(8).error().code == Errc::truncated);
}

TEST_CASE("known wire layout: IPv4-like first word") {
    auto f = fmt({"ip", {FieldDef::uint_("version", 4), FieldDef::uint_("ihl", 4), FieldDef::uint_("dscp", 6),
                         FieldDef::uint_("ecn", 2), FieldDef::uint_("len", 16)}});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, f);
    REQUIRE(p.set_uint("version", 4));
    REQUIRE(p.set_uint("ihl", 5));
    REQUIRE(p.set_uint("dscp", 46));
    REQUIRE(p.set_uint("ecn", 1));
    REQUIRE(p.set_uint("len", 0x0054));
    CHECK(*p.to_bytes() == B({0x45, 0xB9, 0x00, 0x54}));
}

TEST_CASE("round trip with unaligned widths and all serializable kinds") {
    auto f = fmt({"mix", {FieldDef::uint_("a", 3), FieldDef::int_("b", 13), FieldDef::uint_("c", 64),
                          FieldDef::int_("d", 64), FieldDef::real("e"), FieldDef::int_("f", 1),
                          FieldDef::string("s", 40), FieldDef::bytes("raw", 24), FieldDef::uint_("g", 7)}});
    PacketIdGenerator ids;
    auto p = Packet::create(ids, SimTime{}, f);
    REQUIRE(p.set_uint("a", 5));
    REQUIRE(p.set_int("b", -4096));
    REQUIRE(p.set_uint("c", 0xDEADBEEFCAFEF00DULL));
    REQUIRE(p.set_int("d", INT64_MIN));
    REQUIRE(p.set_double("e", -3.14159));
    REQUIRE(p.set_int("f", -1));
    REQUIRE(p.set_string("s", "hi"));
    REQUIRE(p.set_bytes("raw", B({1, 2, 3})));
    REQUIRE(p.set_uint("g", 127));
    auto bytes = p.to_bytes();
    REQUIRE(bytes);
    CHECK(bytes->size() * 8 >= p.size_bits());
    CHECK(bytes->size() == (p.size_bits() + 7) / 8);

    PacketIdGenerator ids2;
    auto d = Packet::from_bytes(f, *bytes, ids2, SimTime::from_us(5));
    REQUIRE(d);
    CHECK(d->end_bit == p.size_bits());
    const Packet& q = d->packet;
    CHECK(*q.get_uint("a") == 5);
    CHECK(*q.get_int("b") == -4096);
    CHECK(*q.get_uint("c") == 0xDEADBEEFCAFEF00DULL);
    CHECK(*q.get_int("d") == INT64_MIN);
    CHECK(*q.get_double("e") == -3.14159);
    CHECK(*q.get_int("f") == -1);
    CHECK(*q.get_string("s") == "hi");
    CHECK(*q.get_bytes("raw") == B({1, 2, 3}));
    CHECK(*q.get_uint("g") == 127);
    CHECK(q.creation_time() == SimTime::from_us(5));
    CHECK(*q.to_bytes() == *bytes);
}

TEST_CASE("every integer width round trips at every bit offset") {
    PacketIdGenerator ids;
    for (unsigned pre = 0; pre < 8; ++pre) {
        for (unsigned w = 1; w <= 64; ++w) {
            FormatDef d{"t", {}};
            if (pre) d.fields.push_back(FieldDef::uint_("pre", pre));
            d.fields.push_back(FieldDef::uint_("u", w));
            d.fields.push_back(FieldDef::int_("i", w));
            auto f = fmt(d);
            auto p = Packet::create(ids, SimTime{}, f);
            std::uint64_t maxu = w == 64 ? ~0ULL : ((1ULL << w) - 1);
            REQUIRE(p.set_uint("u", maxu));
            std::int64_t mini = w == 64 ? INT64_MIN : -(std::int64_t{1} << (w - 1));
            REQUIRE(p.set_int("i", mini));
            auto bytes = p.to_bytes();
            auto q = Packet::from_bytes(f, *bytes, ids, SimTime{});
            REQUIRE(q);
            CHECK(*q->packet.get_uint("u") == maxu);
            CHECK(*q->packet.get_int("i") == mini);
        }
    }
}

TEST_CASE("payload serialization and chained decode at a bit offset") {
    auto outer = fmt({"o", {FieldDef::uint_("t", 5)}});
    auto inner = fmt({"i", {FieldDef::uint_("v", 11), FieldDef::bytes("b", 8)}});
    PacketIdGenerator ids;
    auto in = Packet::create(ids, SimTime{}, inner);
    REQUIRE(in.set_uint("v", 0x555));
    REQUIRE(in.set_bytes("b", B({0xEE})));
    auto o = Packet::create(ids, SimTime{}, outer);
    REQUIRE(o.set_uint("t", 17));
    o.encapsulate(in);
    auto bytes = o.to_bytes();
    REQUIRE(bytes);
    CHECK(bytes->size() == 3);  // 5 + 11 + 8 = 24 bits

    auto d1 = Packet::from_bytes(outer, *bytes, ids, SimTime{});
    REQUIRE(d1);
    CHECK(d1->end_bit == 5);
    auto d2 = Packet::from_bytes(inner, *bytes, ids, SimTime{}, d1->end_bit);
    REQUIRE(d2);
    d1->packet.encapsulate(std::move(d2->packet));
    CHECK(d1->packet.depth() == 1);
    CHECK(*d1->packet.payload()->get_uint("v") == 0x555);
    CHECK(*d1->packet.to_bytes() == *bytes);
}

TEST_CASE("non-serializable inputs fail with errors") {
    PacketIdGenerator ids;
    auto a = Packet::abstract(ids, SimTime{}, 64);
    CHECK(a.to_bytes().error().code == Errc::not_serializable);
    auto v = fmt({"v", {FieldDef::string("s")}});
    CHECK(Packet::create(ids, SimTime{}, v).to_bytes().error().code == Errc::not_serializable);
    CHECK(Packet::from_bytes(v, B({1}), ids, SimTime{}).error().code == Errc::not_serializable);
    auto n = fmt({"n", {FieldDef::packet("p")}});
    CHECK(Packet::from_bytes(n, B({1}), ids, SimTime{}).error().code == Errc::not_serializable);
    // A serializable layer wrapping an abstract payload fails too.
    auto f = fmt({"f", {FieldDef::uint_("x", 8)}});
    auto o = Packet::create(ids, SimTime{}, f);
    o.encapsulate(a);
    CHECK(o.to_bytes().error().code == Errc::not_serializable);
}

TEST_CASE("truncated input is rejected without consuming ids") {
    auto f = fmt({"f", {FieldDef::uint_("x", 12), FieldDef::uint_("y", 12)}});
    PacketIdGenerator ids;
    CHECK(Packet::from_bytes(f, B({1, 2}), ids, SimTime{}).error().code == Errc::truncated);
    CHECK(Packet::from_bytes(f, B({1, 2, 3}), ids, SimTime{}, 1).error().code == Errc::truncated);
    CHECK(Packet::from_bytes(f, B({1, 2, 3}), ids, SimTime{}, 100).error().code == Errc::truncated);
    auto ok = Packet::from_bytes(f, B({1, 2, 3}), ids, SimTime{});
    REQUIRE(ok);
    CHECK(ok->packet.id() == 1);
}

TEST_CASE("fuzz: from_bytes on random bytes never crashes and valid decodes re-encode identically") {
    std::mt19937_64 rng(0x5EEDULL);
    PacketIdGenerator ids;
    for (int iter = 0; iter < 3000; ++iter) {
        FormatDef d{"fz", {}};
        int nf = static_cast<int>(rng() % 7) + 1;
        for (int k = 0; k < nf; ++k) {
            std::string n = "f" + std::to_string(k);
            switch (rng() % 5) {
                case 0: d.fields.push_back(FieldDef::uint_(n, static_cast<unsigned>(rng() % 64) + 1)); break;
                case 1: d.fields.push_back(FieldDef::int_(n, static_cast<unsigned>(rng() % 64) + 1)); break;
                case 2: d.fields.push_back(FieldDef::real(n)); break;
                case 3: d.fields.push_back(FieldDef::string(n, 8 * static_cast<unsigned>(rng() % 6 + 1))); break;
                default: d.fields.push_back(FieldDef::bytes(n, 8 * static_cast<unsigned>(rng() % 6 + 1))); break;
            }
        }
        auto f = fmt(d);
        Bytes data(rng() % 40);
        for (auto& b : data) b = static_cast<std::byte>(rng());
        std::size_t off = rng() % (data.size() * 8 + 3);
        auto r = Packet::from_bytes(f, data, ids, SimTime{}, off);
        if (!r) {
            CHECK(r.error().code == Errc::truncated);
            continue;
        }
        CHECK(r->end_bit == off + *f->fixed_bits());
        auto re = r->packet.to_bytes();
        REQUIRE(re);
        // The re-encoded bits equal the source bits [off, end_bit).
        BitReader a(data, off), b(*re, 0);
        for (std::size_t bit = 0; bit < *f->fixed_bits(); ++bit) {
            REQUIRE(*a.get(1) == *b.get(1));
        }
    }
}
