#pragma once
// Shared builders for the netmodel tests.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "netlab/kernel/simulation.hpp"
#include "netlab/netmodel/behaviours.hpp"
#include "netlab/netmodel/network.hpp"
#include "netlab/netmodel/partition.hpp"

namespace nmtest {

using namespace netlab;
using namespace netlab::netmodel;

// Point-to-point host: processor `proc` -> tx channel 0, rx channel 0 -> processor `sink`.
struct PtpHost {
    NodeIndex node = kNone;
    ModuleIndex src = kNone, tx = kNone, rx = kNone, sink = kNone;
};

// Adds a node with a source behaviour, a 1-channel ptp transmitter/receiver and a sink behaviour.
PtpHost add_ptp_host(Network& net, const std::string& name, std::unique_ptr<ProcessBehaviour> source,
                     std::unique_ptr<ProcessBehaviour> sink, Position pos = {}, double tx_rate_bps = 0.0,
                     double ecc_threshold = 0.0, Trajectory traj = {});

// Attaches and runs `net` on a fresh kernel with the given partitioning.
Result<void> run_network(Network& net, SimTime until, std::uint32_t partitions = 1, std::uint32_t threads = 1);

// Records (wire, value, time) triples delivered through statwires, and packets received.
class Recorder : public ProcessBehaviour {
public:
    struct Sample {
        unsigned wire;
        double value;
        SimTime time;
    };
    void on_statwire(ModuleContext& c, unsigned wire, double value) override { wires.push_back({wire, value, c.now()}); }
    void on_packet(ModuleContext& c, unsigned in_stream, packet::Packet p) override {
        arrivals.push_back(c.now());
        streams.push_back(in_stream);
        ids.push_back(p.id());
    }
    std::vector<Sample> wires;
    std::vector<SimTime> arrivals;
    std::vector<unsigned> streams;
    std::vector<packet::PacketId> ids;
};

}  // namespace nmtest
