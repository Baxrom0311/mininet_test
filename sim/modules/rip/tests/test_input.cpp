#include <catch2/catch_test_macros.hpp>
#include <cstdio>

#include "ripnet.hpp"

using namespace netlab;
using namespace netlab::rip;
using namespace netlab::rip::testing;

TEST_CASE("TEMP debug") {
    Topology t;
    disable_sim_efficiency(t.net());
    build_s1(t);
    REQUIRE(t.run(sec(8)).has_value());
    const ip::ModuleData* md1 = t.ip_data("R1");
    for (const ip::RouteEntry& e : md1->fib.entries()) {
        std::printf("R1 FIB %s proto=%s d=%u hops=%zu\n", e.prefix.to_string().c_str(),
                    std::string(ip::to_string(e.proto)).c_str(), e.admin_distance, e.hops.size());
        for (const ip::NextHop& h : e.hops) {
            std::printf("    hop %s iface=%d metric=%f\n", h.addr.to_string().c_str(), h.port.iface, h.metric);
        }
    }
    const auto u = [] { return 0.5; };
    const ip::LookupResult lr = md1->fib.lookup(a4("10.0.1.255"), u);
    std::printf("lookup 10.0.1.255 found=%d proto=%s iface=%d steps=%u loop=%d\n", lr.found ? 1 : 0,
                std::string(ip::to_string(lr.proto)).c_str(), lr.port.iface, lr.steps, lr.loop ? 1 : 0);
    const ip::LookupResult lr2 = md1->fib.lookup(a4("10.0.1.2"), u);
    std::printf("lookup 10.0.1.2 found=%d iface=%d\n", lr2.found ? 1 : 0, lr2.port.iface);
}
