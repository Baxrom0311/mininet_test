#pragma once
// Shared test helpers: simple source / sink / forwarding processes and traces.
#include <cstdint>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "netlab/netmodel/network.hpp"

namespace nmtest {
using namespace netlab;
using namespace netlab::netmodel;

struct Send {
    SimTime at;
    std::uint64_t bits;
    std::uint32_t out = 0;
};

// Sends the listed packets at the listed times (Begin -> self events -> send).
inline ProcessFn source(std::vector<Send> sends) {
    auto plan = std::make_shared<std::vector<Send>>(std::move(sends));
    return [plan](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind == ProcessEvent::Kind::Begin) {
            for (std::size_t i = 0; i < plan->size(); ++i) c.schedule_self((*plan)[i].at, i);
        } else if (ev.kind == ProcessEvent::Kind::Self) {
            const Send& s = (*plan)[static_cast<std::size_t>(ev.code)];
            c.send(c.new_packet(s.bits), s.out);
        }
    };
}

struct Received {
    SimTime time;
    std::uint64_t id;
    std::uint64_t bits;
    std::uint32_t stream;
    bool operator==(const Received&) const = default;
};

// Records every packet it receives into `out` (one vector per node: written only by that node's handler).
inline ProcessFn sink(std::vector<Received>& out) {
    auto* p = &out;
    return [p](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind == ProcessEvent::Kind::Stream) p->push_back(Received{c.now(), ev.packet.id(), ev.packet.size_bits(), ev.index});
    };
}

// Forwards whatever arrives on any input to output stream 0 (optionally recording it).
inline ProcessFn forwarder(std::vector<Received>* trace = nullptr) {
    return [trace](ProcessContext& c, const ProcessEvent& ev) {
        if (ev.kind != ProcessEvent::Kind::Stream) return;
        if (trace) trace->push_back(Received{c.now(), ev.packet.id(), ev.packet.size_bits(), ev.index});
        c.send(ev.packet, 0);
    };
}

inline RunOptions run_opts(std::uint32_t partitions, std::uint32_t threads, std::uint64_t seed = 0) {
    RunOptions o;
    o.partitions = partitions;
    o.threads = threads;
    o.seed = seed;
    return o;
}

inline SimTime us(std::int64_t v) { return SimTime::from_us(v); }
inline SimTime ms(std::int64_t v) { return SimTime::from_ms(v); }
inline SimTime ps(std::int64_t v) { return SimTime::from_ps(v); }

}  // namespace nmtest
