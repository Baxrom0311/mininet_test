// Temporary diagnostic driver (removed before the branch is finished).
#include <cstdio>
#include <string>
#include <algorithm>
#include <map>
#include <vector>

#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::wireless;
using namespace netlab::wireless::test;

int main() {
    const double t_data = 192e-6 + 8408.0 / 11e6;
    const double t_s = t_data + 10e-6 + 304e-6 + 50e-6;
    const double ceiling = 8184.0 / t_s;
    std::printf("ceiling=%.0f\n", ceiling);
    for (int n : {5}) {
        Scenario s;
        std::vector<StationNode> nodes;
        StationOptions sink;
        sink.address = 100;
        sink.bss_id = kBssidNotUsed;
        sink.position = Position{0, 0, 0};
        sink.data_rate_bps = 11000000.0;
        sink.traffic_destination = 1;
        sink.interarrival = "constant (1000.0)";
        sink.start_time = -1.0;
        StationNode sinknode = s.b().add_station("sink", sink);
        for (int i = 0; i < n; ++i) {
            StationOptions o;
            o.address = i + 1;
            o.bss_id = kBssidNotUsed;
            o.position = Position{1.0 + static_cast<double>(i) * 0.1, 0, 0};
            o.data_rate_bps = 11000000.0;
            o.traffic_destination = 100;
            o.packet_size = "constant (8184)";
            o.interarrival = "constant (0.0005)";
            o.start_time = 0.1 + static_cast<double>(i) * 1e-6;
            o.buffer_bits = 10000000;
            nodes.push_back(s.b().add_station("st" + std::to_string(i), o));
        }
        nodes.push_back(sinknode);
        (void)s.n().run_until(SimTime::from_seconds(2.1));
        std::uint64_t bits = 0, drops = 0, ovf = 0;
        for (const StationNode& nd : nodes) {
            bits += s.mac_of(nd)->bits_delivered();
            drops += s.mac_of(nd)->dropped_retry();
            ovf += s.mac_of(nd)->dropped_overflow();
        }
        const double thr = static_cast<double>(bits) / 2.0;
        std::printf("n=%2d thr=%9.0f ratio=%.4f retry_drops=%llu overflow=%llu errors=%zu\n", n, thr,
                    thr / ceiling, (unsigned long long)drops, (unsigned long long)ovf,
                    s.n().errors().size());
        std::uint64_t sent = 0, retr = 0, deliv = 0;
        for (const StationNode& nd : nodes) {
            sent += s.mac_of(nd)->fragments_sent();
            retr += s.mac_of(nd)->retries();
            deliv += s.mac_of(nd)->msdus_delivered();
        }
        std::printf("  frames_sent=%llu retries=%llu delivered=%llu collision_rate=%.3f\n",
                    (unsigned long long)sent, (unsigned long long)retr, (unsigned long long)deliv,
                    static_cast<double>(retr) / static_cast<double>(sent));
        // Air occupancy: total time any transmitter was busy, over the run.
        double busy_total = 0.0;
        for (const StationNode& nd : nodes) {
            const auto* sm = s.n().local_stat(nd.tx, stat::kRadioTxBusy);
            if (!sm) continue;
            SimTime up{};
            bool on = false;
            for (const auto& x : *sm) {
                if (x.value > 0.0 && !on) { up = x.time; on = true; }
                else if (x.value == 0.0 && on) { busy_total += (x.time - up).seconds(); on = false; }
            }
        }
        std::printf("  tx busy seconds total=%.4f over 2.0 s\n", busy_total);
        // Every transmission in the network, by start time, to see HOW collisions happen:
        // simultaneous starts (normal DCF) or a station starting mid-frame (broken sense).
        std::vector<std::pair<SimTime, SimTime>> all;
        for (const StationNode& nd : nodes) {
            const auto* sm = s.n().local_stat(nd.tx, stat::kRadioTxBusy);
            if (!sm) continue;
            SimTime up{};
            bool on = false;
            for (const auto& x : *sm) {
                if (x.value > 0.0 && !on) { up = x.time; on = true; }
                else if (x.value == 0.0 && on) { all.emplace_back(up, x.time); on = false; }
            }
        }
        std::sort(all.begin(), all.end());
        int simultaneous = 0, midframe = 0, clean = 0;
        std::map<std::int64_t, int> gap_hist;
        for (std::size_t i = 0; i + 1 < all.size(); ++i) {
            if (all[i + 1].first >= all[i].second) { ++clean; continue; }
            const std::int64_t gap_ps = (all[i + 1].first - all[i].first).ps();
            if (gap_ps < 1000000) ++simultaneous; else ++midframe;
            gap_hist[gap_ps / 1000000]++;   // microsecond buckets
        }
        std::printf("  transmissions=%zu clean=%d simultaneous=%d midframe=%d\n", all.size(), clean,
                    simultaneous, midframe);
        int shown = 0;
        for (const auto& [us, c] : gap_hist) {
            std::printf("    overlap start gap %lld us : %d\n", (long long)us, c);
            if (++shown > 14) break;
        }
    }
    return 0;
}
