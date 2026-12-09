#pragma once
// Minimal built-in process behaviours (traffic source, forwarder, sink) used by tests and as
// factories for .nlm instantiation when no real process-model implementation is registered.
#include <cstdint>
#include <memory>

#include "netlab/core/time.hpp"
#include "netlab/netmodel/network.hpp"

namespace netlab::netmodel::behaviours {

// Emits abstract packets of `size_bits` on output stream 0 every `interval`, starting at `start`.
// `count` == 0 means unlimited.
class PeriodicSource : public ProcessBehaviour {
public:
    PeriodicSource(SimTime start, SimTime interval, std::uint64_t size_bits, std::uint64_t count = 0)
        : start_(start), interval_(interval), size_(size_bits), count_(count) {}
    void setup(ModuleSetup& s) override;
    void begin(ModuleContext& c) override;
    void on_self(ModuleContext& c, std::uint32_t code, std::uint64_t arg) override;
    std::uint64_t sent() const { return sent_; }

private:
    SimTime start_, interval_;
    std::uint64_t size_, count_, sent_ = 0;
    Statistic* sent_stat_ = nullptr;
};

// Forwards every packet received on any input stream to output stream `out`.
class Forwarder : public ProcessBehaviour {
public:
    explicit Forwarder(unsigned out = 0) : out_(out) {}
    void on_packet(ModuleContext& c, unsigned in_stream, packet::Packet p) override;
    std::uint64_t forwarded() const { return n_; }

private:
    unsigned out_;
    std::uint64_t n_ = 0;
};

// Counts and destroys packets; records "Traffic Sink.Traffic Received (packets/sec)" and
// "Traffic Sink.End-to-End Delay (seconds)".
class Sink : public ProcessBehaviour {
public:
    void setup(ModuleSetup& s) override;
    void on_packet(ModuleContext& c, unsigned in_stream, packet::Packet p) override;
    std::uint64_t received() const { return n_; }
    std::uint64_t bits() const { return bits_; }
    SimTime last_arrival() const { return last_; }

private:
    std::uint64_t n_ = 0, bits_ = 0;
    SimTime last_;
    Statistic* pk_stat_ = nullptr;
    Statistic* delay_stat_ = nullptr;
};

}  // namespace netlab::netmodel::behaviours
