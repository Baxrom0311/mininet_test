// Temporary diagnostic driver (removed before the branch is finished).
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

int main() {
    for (std::int64_t thr : {(std::int64_t)-1, (std::int64_t)256}) {
        Scenario s;
        PipelineDefaults d;
        d.max_range_m = 500.0;
        s.s().install_standard_pipeline(d);
        auto sender = [&](const char* name, double x, std::int64_t address) {
            StationOptions o;
            o.address = address;
            o.bss_id = kBssidNotUsed;
            o.position = Position{x, 0, 0};
            o.data_rate_bps = 11000000.0;
            o.traffic_destination = 3;
            o.packet_size = "constant (16368)";
            o.interarrival = "constant (0.0005)";
            o.start_time = 0.1;
            o.buffer_bits = 10000000;
            o.rts_threshold_octets = thr;
            return s.b().add_station(name, o);
        };
        StationNode a = sender("a", -400.0, 1);
        StationNode b = sender("b", 400.0, 2);
        StationOptions ro;
        ro.address = 3;
        ro.bss_id = kBssidNotUsed;
        ro.position = Position{0, 0, 0};
        ro.data_rate_bps = 11000000.0;
        ro.traffic_destination = 1;
        ro.interarrival = "constant (1000.0)";
        ro.start_time = -1.0;
        ro.rts_threshold_octets = thr;
        StationNode r = s.b().add_station("r", ro);
        (void)s.n().run_until(SimTime::from_seconds(3.1));
        WlanMac* ma = s.mac_of(a);
        WlanMac* mb = s.mac_of(b);
        WlanMac* mr = s.mac_of(r);
        std::printf("thr=%lld  a.frags=%llu b.frags=%llu r.delivered=%llu r.acks=%llu "
                    "drops=%llu+%llu rts=%llu+%llu cts=%llu thr_bps=%.0f\n",
                    (long long)thr, (unsigned long long)ma->fragments_sent(),
                    (unsigned long long)mb->fragments_sent(),
                    (unsigned long long)mr->msdus_delivered(), (unsigned long long)mr->acks_sent(),
                    (unsigned long long)ma->dropped_retry(), (unsigned long long)mb->dropped_retry(),
                    (unsigned long long)ma->rts_sent(), (unsigned long long)mb->rts_sent(),
                    (unsigned long long)mr->cts_sent(),
                    static_cast<double>(mr->bits_delivered()) / 3.0);
        std::printf("   a state=%s q=%zu cw=%d bo=%g nav=%s busy=%d\n",
                    std::string(ma->state_name()).c_str(), ma->queue_size(), ma->cw(),
                    ma->backoff_slots(), to_string(ma->nav()).c_str(), (int)ma->receiver_busy());
        std::printf("   b state=%s q=%zu cw=%d bo=%g nav=%s busy=%d\n",
                    std::string(mb->state_name()).c_str(), mb->queue_size(), mb->cw(),
                    mb->backoff_slots(), to_string(mb->nav()).c_str(), (int)mb->receiver_busy());
        std::printf("   a arms=%llu freezes=%llu completions=%llu draws=%zu\n",
                    (unsigned long long)ma->backoff_arms(), (unsigned long long)ma->backoff_freezes(),
                    (unsigned long long)ma->backoff_completions(),
                    s.stat_values(a.mac, stat::kBackoffSlots).size());
        std::printf("   b arms=%llu freezes=%llu completions=%llu draws=%zu\n",
                    (unsigned long long)mb->backoff_arms(), (unsigned long long)mb->backoff_freezes(),
                    (unsigned long long)mb->backoff_completions(),
                    s.stat_values(b.mac, stat::kBackoffSlots).size());
        std::printf("   rx r accepted=%llu rejected=%llu  a.navs=%llu b.navs=%llu\n",
                    (unsigned long long)s.rx_of(r)->accepted(),
                    (unsigned long long)s.rx_of(r)->rejected(),
                    (unsigned long long)ma->nav_updates_from_others(),
                    (unsigned long long)mb->nav_updates_from_others());
    }
    return 0;
}
