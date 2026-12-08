#include <catch2/catch_test_macros.hpp>
#include <thread>
#include <vector>

#include "netlab/packet/packet.hpp"

using namespace netlab::packet;
using netlab::SimTime;

TEST_CASE("pool recycles blocks and tracks live count") {
    PacketPool pool;
    PacketIdGenerator ids;
    auto f = *Format::make({"h", {FieldDef::uint_("a", 8), FieldDef::bytes("d", 64)}});
    {
        std::vector<Packet> v;
        for (int i = 0; i < 1000; ++i) v.push_back(Packet::create(ids, SimTime{}, f, &pool));
        CHECK(pool.live_blocks() >= 1000);
        auto chunks = pool.chunk_count();
        v.clear();
        CHECK(pool.live_blocks() == 0);
        for (int i = 0; i < 1000; ++i) v.push_back(Packet::create(ids, SimTime{}, f, &pool));
        CHECK(pool.chunk_count() == chunks);  // reused, no growth
    }
    CHECK(pool.live_blocks() == 0);
}

TEST_CASE("pooled packets keep COW semantics and the pool resource across detach") {
    PacketPool pool;
    PacketIdGenerator ids;
    auto f = *Format::make({"h", {FieldDef::uint_("a", 8)}});
    {
        auto a = Packet::create(ids, SimTime{}, f, &pool);
        Packet b = a;
        REQUIRE(b.set_uint("a", 5));
        CHECK(*a.get_uint("a") == 0);
        CHECK(a.rec().resource() == pool.resource());
        CHECK(b.rec().resource() == pool.resource());
    }
    CHECK(pool.live_blocks() == 0);
}

TEST_CASE("pooled packet destroyed on another thread after move") {
    PacketPool pool;
    PacketIdGenerator ids;
    std::vector<Packet> v;
    for (int i = 0; i < 200; ++i) v.push_back(Packet::abstract(ids, SimTime{}, 8, &pool));
    std::thread t([vv = std::move(v)]() mutable { vv.clear(); });
    t.join();
    CHECK(pool.live_blocks() == 0);
}
