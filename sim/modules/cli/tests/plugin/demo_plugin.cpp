// Demo plugin: what a protocol module does to publish its models to the CLI. Deliberately
// outside sim/modules/cli/src, linked only through the NETLAB_CLI_PLUGINS property.
#include <memory>
#include <string>

#include "netlab/cli/registry.hpp"
#include "netlab/netmodel/network.hpp"

namespace {

// Counts the packets it receives and publishes them as one statistic.
class Counter final : public netlab::netmodel::ProcessBehaviour {
public:
    void setup(netlab::netmodel::ModuleSetup& s) override {
        stat_ = &s.stat("Demo.Packets Received", netlab::netmodel::StatKind::Sample);
    }
    void on_packet(netlab::netmodel::ModuleContext& c, unsigned, netlab::packet::Packet) override {
        ++n_;
        if (stat_) stat_->record(c.now(), static_cast<double>(n_));
    }

private:
    netlab::netmodel::Statistic* stat_ = nullptr;
    std::uint64_t n_ = 0;
};

}  // namespace

void netlab_register_cli_demo(netlab::cli::Registry& r) {
    using namespace netlab;

    cli::ProcessModelInfo p;
    p.name = "demo.counter";
    p.provider = "cli-demo-plugin";
    p.description = "Counts received packets (plugin discovery fixture).";
    p.statistics = {{"Demo.Packets Received", "packets", "running count of received packets"}};
    p.factory = [](const netmodel::ProcessSpec&) -> std::unique_ptr<netmodel::ProcessBehaviour> {
        return std::make_unique<Counter>();
    };
    p.fsm_json = [] {
        return std::string(R"({"model":"demo.counter","states":["idle"],"transitions":[]})");
    };
    r.add_process_model(std::move(p));

    cli::NodeModelInfo n;
    n.name = "demo.station";
    n.provider = "cli-demo-plugin";
    n.description = "One counter module, one point-to-point transceiver pair.";
    n.make = [] {
        model::NodeModel nm;
        nm.name = "demo.station";
        nm.description = "demo station";
        nm.modules.push_back(model::Module{"proc", model::ModuleKind::Processor, "demo.counter", {}});
        nm.modules.push_back(model::Module{"tx", model::ModuleKind::Transmitter, "", {}});
        nm.modules.push_back(model::Module{"rx", model::ModuleKind::Receiver, "", {}});
        nm.connections.push_back(
            model::Connection{"rx_to_proc", model::ConnKind::Stream, "rx", 0, "proc", 0, "", ""});
        return nm;
    };
    r.add_node_model(std::move(n));

    cli::LinkModelInfo l;
    l.name = "demo.link";
    l.provider = "cli-demo-plugin";
    l.description = "1 Mbit/s point-to-point link, 1 ms delay.";
    l.make = [] {
        model::LinkModel lm;
        lm.name = "demo.link";
        lm.kind = model::LinkKind::PointToPoint;
        lm.rate_bps = 1e6;
        lm.delay = SimTime::from_ms(1);
        return lm;
    };
    r.add_link_model(std::move(l));
}
