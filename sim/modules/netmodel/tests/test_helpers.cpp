#include "test_helpers.hpp"

namespace nmtest {

PtpHost add_ptp_host(Network& net, const std::string& name, std::unique_ptr<ProcessBehaviour> source,
                     std::unique_ptr<ProcessBehaviour> sink, Position pos, double tx_rate_bps, double ecc_threshold, Trajectory traj) {
    PtpHost h;
    h.node = *net.add_node(name, pos, std::move(traj));
    h.src = *net.add_processor(h.node, "src", std::move(source));
    TxChannelAttrs ta;
    ta.data_rate_bps = tx_rate_bps;
    h.tx = *net.add_transmitter(h.node, "tx", LinkKind::PointToPoint, {ta});
    RxChannelAttrs ra;
    ra.ecc_threshold = ecc_threshold;
    h.rx = *net.add_receiver(h.node, "rx", LinkKind::PointToPoint, {ra});
    h.sink = *net.add_processor(h.node, "sink", std::move(sink));
    (void)net.add_stream(h.node, StreamSpec{h.src, 0, h.tx, 0});
    (void)net.add_stream(h.node, StreamSpec{h.rx, 0, h.sink, 0});
    return h;
}

Result<void> run_network(Network& net, SimTime until, std::uint32_t partitions, std::uint32_t threads) {
    auto part = partition_network(net, partitions);
    std::uint32_t used = 0;
    for (auto p : part) used = std::max(used, p + 1);
    kernel::Simulation sim(kernel::Config{used, threads});
    if (auto r = net.attach(sim, part); !r) return r;
    return net.run(sim, until);
}

}  // namespace nmtest
