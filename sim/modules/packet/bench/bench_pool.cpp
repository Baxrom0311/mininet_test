// Pool vs default allocator: create + destroy of header-carrying packets in a rolling window.
#include <chrono>
#include <cstdio>
#include <vector>

#include "netlab/packet/packet.hpp"

using namespace netlab::packet;

static double run(PacketPool* pool, int rounds, int window) {
    auto f = *Format::make({"h", {FieldDef::uint_("a", 8), FieldDef::uint_("b", 16), FieldDef::uint_("c", 32),
                                  FieldDef::uint_("d", 32)}});
    PacketIdGenerator ids;
    std::vector<Packet> ring(static_cast<std::size_t>(window));
    auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < rounds; ++r)
        for (auto& slot : ring) slot = Packet::create(ids, netlab::SimTime{}, f, pool);
    auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / (static_cast<double>(rounds) * window);
}

int main() {
    constexpr int rounds = 2000, window = 1000;
    run(nullptr, 50, window);  // warm up
    double heap = run(nullptr, rounds, window);
    PacketPool pool;
    run(&pool, 50, window);
    double pooled = run(&pool, rounds, window);
    std::printf("default allocator: %.1f ns/packet\npacket pool:       %.1f ns/packet\nspeedup: %.2fx\n", heap, pooled,
                heap / pooled);
    return 0;
}
