// Temporary diagnostic driver (removed before the branch is finished).
#include <cstdio>
#include <string>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

int main() {
    for (double d : {100.0, 400.0, 600.0, 700.0, 750.0, 800.0, 850.0, 900.0, 1000.0, 1200.0, 1300.0}) {
        Scenario s;
        StationOptions o;
        o.address = 1;
        o.position = Position{0, 0, 0};
        o.traffic_destination = 2;
        o.interarrival = "constant (0.05)";
        o.packet_size = "constant (1024)";
        o.start_time = 1.0;
        (void)s.b().add_station("a", o);
        StationOptions bo = o;
        bo.address = 2;
        bo.position = Position{d, 0, 0};
        bo.traffic_destination = 1;
        bo.interarrival = "constant (1000.0)";
        bo.start_time = -1.0;
        auto b = s.b().add_station("b", bo);
        (void)s.n().run_until(SimTime::from_seconds(3.0));
        auto* mb = s.mac_of(b);
        auto* rxb = s.rx_of(b);
        std::printf("d=%6.0f delivered=%4llu rx_accepted=%4llu rx_rejected=%4llu\n", d,
                    (unsigned long long)mb->msdus_delivered(), (unsigned long long)rxb->accepted(),
                    (unsigned long long)rxb->rejected());
    }
    return 0;
}
