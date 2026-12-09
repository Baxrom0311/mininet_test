#pragma once
// The textbook example: simple_source -> acb_fifo -> sink, built from the standard models.
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "netlab/process/models.hpp"
#include "netlab/process/module.hpp"

namespace netlab::process::testing {

struct Mm1Config {
    std::uint64_t seed = 1;
    double lambda = 7.03125;       // arrivals / s
    double service_rate = 9600;    // bits / s
    double mean_size = 1024;       // bits (exponential)
    double warmup = 200;           // s
    double horizon = 2000;         // s
    std::uint32_t partitions = 1;
    std::uint32_t threads = 1;
    SimTime link_delay = SimTime::from_ms(1);  // source -> queue stream (lookahead when partitioned)
};

struct Mm1Result {
    std::vector<Sample> delays;      // sink end-to-end delay samples (whole run)
    std::vector<SimTime> arrivals;   // source send times (whole run)
    std::vector<SimTime> departures; // sink receive times (whole run)
    double q_pksize_avg = 0;         // subqueue time-average occupancy (whole run)
    double q_delay = 0;              // subqueue mean time in queue (whole run)
    std::uint64_t received = 0;
    // over [warmup, warmup + horizon]
    double L = 0, W = 0, util = 0, thr = 0;
    std::size_t errors = 0;
};

inline Mm1Result run_mm1(const Mm1Config& c) {
    Network net({.seed = c.seed, .partitions = c.partitions, .threads = c.threads});
    models::register_std_models(net.models());
    const ObjId n_src = *net.add_node("src", 0);
    const ObjId n_srv = *net.add_node("srv", c.partitions > 1 ? 1u : 0u);
    ModuleAttrs sa;
    sa.process_model = "simple_source";
    const ObjId src = *net.add_module(n_src, "gen", ModuleKind::Processor, sa);
    ModuleAttrs qa;
    qa.process_model = "acb_fifo";
    const ObjId q = *net.add_module(n_srv, "queue", ModuleKind::Queue, qa);
    ModuleAttrs ka;
    ka.process_model = "sink";
    const ObjId sink = *net.add_module(n_srv, "sink", ModuleKind::Processor, ka);
    char buf[64];
    std::snprintf(buf, sizeof buf, "exponential (%.17g)", 1.0 / c.lambda);
    net.set_attr(src, "Packet Interarrival Time", AttrValue{std::string(buf)});
    std::snprintf(buf, sizeof buf, "exponential (%.17g)", c.mean_size);
    net.set_attr(src, "Packet Size", AttrValue{std::string(buf)});
    net.set_attr(src, "Start Time", AttrValue{0.0});
    net.set_attr(q, "service_rate", AttrValue{c.service_rate});
    (void)net.add_stream(src, q, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = c.link_delay});
    (void)net.add_stream(q, sink, StreamAttrs{.src_index = 0, .dest_index = 0});
    const SimTime end = SimTime::from_seconds(c.warmup + c.horizon);
    (void)net.run_until(end);

    Mm1Result r;
    r.errors = net.errors().size();
    if (const auto* d = net.local_stat(sink, "Traffic Sink.End-to-End Delay (seconds)")) r.delays = *d;
    // the source writes "Generator.Traffic Sent (packets/sec)" as 1.0 then 0.0 per packet
    if (const auto* a = net.local_stat(src, "Generator.Traffic Sent (packets/sec)"))
        for (const auto& s : *a)
            if (s.value == 1.0) r.arrivals.push_back(s.time);
    if (const auto* d = net.local_stat(sink, "Traffic Sink.Traffic Received (packets)"))
        for (const auto& s : *d) r.departures.push_back(s.time);
    r.q_pksize_avg = net.module(q)->subqueues()[0].stat(QStat::PkSizeAvg, end);
    r.q_delay = net.module(q)->subqueues()[0].stat(QStat::Delay, end);
    r.received = r.departures.size();

    // time average of n(t) = arrivals(t) - departures(t) over the measurement window
    const SimTime t0 = SimTime::from_seconds(c.warmup);
    std::size_t ia = 0, id = 0;
    std::int64_t n = 0;
    while (ia < r.arrivals.size() && r.arrivals[ia] < t0) {
        ++ia;
        ++n;
    }
    while (id < r.departures.size() && r.departures[id] < t0) {
        ++id;
        --n;
    }
    double area = 0, busy = 0;
    SimTime last = t0;
    std::uint64_t completed = 0;
    double sojourn = 0;
    const double link = c.link_delay.seconds();
    while (ia < r.arrivals.size() || id < r.departures.size()) {
        const bool take_arrival = id >= r.departures.size() || (ia < r.arrivals.size() && r.arrivals[ia] <= r.departures[id]);
        const SimTime t = take_arrival ? r.arrivals[ia] : r.departures[id];
        if (t > end) break;
        const double dt = (t - last).seconds();
        area += static_cast<double>(n) * dt;
        if (n > 0) busy += dt;
        last = t;
        if (take_arrival) {
            ++n;
            ++ia;
        } else {
            --n;
            sojourn += r.delays[id].value - link;
            ++completed;
            ++id;
        }
    }
    const double dt = (end - last).seconds();
    area += static_cast<double>(n) * dt;
    if (n > 0) busy += dt;
    r.L = area / c.horizon;
    r.util = busy / c.horizon;
    r.thr = static_cast<double>(completed) / c.horizon;
    r.W = completed ? sojourn / static_cast<double>(completed) : 0.0;
    return r;
}

}  // namespace netlab::process::testing
