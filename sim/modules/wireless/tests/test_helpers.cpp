#include "test_helpers.hpp"

#include <utility>

namespace netlab::wireless::test {

Scenario::Scenario(std::uint64_t seed, std::uint32_t partitions, std::uint32_t threads,
                   SimTime end_lookahead) {
    process::NetworkConfig cfg;
    cfg.seed = seed;
    cfg.partitions = partitions;
    cfg.threads = threads;
    cfg.end_lookahead = end_lookahead;
    // The whole radio cluster lives in one partition, so no interrupt the medium posts can be
    // refused for want of lookahead; `end_lookahead` only affects op_sim_end, which no wireless
    // model calls.
    shared = std::make_unique<WirelessShared>();
    net = std::make_unique<process::Network>(cfg);
    builder = std::make_unique<WlanBuilder>(*net, *shared);
}

const process::Process* Scenario::process_of(ObjId module) const {
    const process::ProcessorModule* m = net->module(module);
    if (m == nullptr) return nullptr;
    return m->process(m->root());
}

WlanMac* Scenario::mac_of(const StationNode& st) {
    process::ProcessorModule* m = net->module(st.mac);
    if (m == nullptr) return nullptr;
    return dynamic_cast<WlanMac*>(m->process(m->root()));
}

RadioReceiver* Scenario::rx_of(const StationNode& st) {
    process::ProcessorModule* m = net->module(st.rx);
    if (m == nullptr) return nullptr;
    return dynamic_cast<RadioReceiver*>(m->process(m->root()));
}

RadioTransmitter* Scenario::tx_of(const StationNode& st) {
    process::ProcessorModule* m = net->module(st.tx);
    if (m == nullptr) return nullptr;
    return dynamic_cast<RadioTransmitter*>(m->process(m->root()));
}

std::uint64_t Scenario::sink_received(const StationNode& st) const {
    const process::ProcessorModule* m = net->module(st.sink);
    if (m == nullptr) return 0;
    const auto* s = dynamic_cast<const process::models::Sink*>(m->process(m->root()));
    return s == nullptr ? 0 : s->received();
}

double Scenario::stat_sum(ObjId module, std::string_view name) const {
    const auto* s = net->local_stat(module, name);
    if (s == nullptr) return 0.0;
    double sum = 0.0;
    for (const auto& sm : *s) sum += sm.value;
    return sum;
}

std::size_t Scenario::stat_count(ObjId module, std::string_view name) const {
    const auto* s = net->local_stat(module, name);
    return s == nullptr ? 0 : s->size();
}

std::vector<double> Scenario::stat_values(ObjId module, std::string_view name) const {
    std::vector<double> out;
    const auto* s = net->local_stat(module, name);
    if (s == nullptr) return out;
    out.reserve(s->size());
    for (const auto& sm : *s) out.push_back(sm.value);
    return out;
}

std::vector<double> Scenario::global_values(std::string_view name) const {
    std::vector<double> out;
    for (const auto& sm : net->global_stat(name)) out.push_back(sm.value);
    return out;
}

Trajectory straight_line(Position to, SimTime arrive) {
    auto t = Trajectory::make({netmodel::Waypoint{arrive, to}});
    return t ? std::move(*t) : Trajectory{};
}

}  // namespace netlab::wireless::test
