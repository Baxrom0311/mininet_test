// A node model is part of what this project reproduces, and this test holds the builder to it.
//
// Why this test exists. Until 2026-12-18 the reference's node models were the one thing nothing
// could check mechanically: they are binary, and no text converter ships with the installation.
// Their structure was read by eye, once, and written into `spec-ethernet-arp.md`. Section 2 of
// that document recorded "stream 0 of each MAC is towards its transceivers" -- and when the
// models were finally read by machine (the reference's own `Ema_Model_Code_Gen` emits a program
// that recreates any model; see sim/docs/node-models.md), `ethernet4_switch_adv` turned out to
// wire `hub_rx_to_mac_00` as source 0 / destination 2 and `mac_0_to_hub_tx0` as source 2 /
// destination 0. The transceivers are on stream 2, not 0, and `ethernet_station_adv` keeps
// stream 0 for its higher layer.
//
// It cost nothing: the MAC and the bridge find a transceiver stream by asking whether the module
// at its far end is one, never by index, so every suite passed either way. That is precisely the
// kind of error a suite cannot see, and the reason the structure is pinned here instead.
//
// The expectations below are the reference's, named device by device. A difference fails this
// test in both directions, so a wiring that drifts and a reference fact that is corrected both
// have to come through here.
#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/ethernet/builder.hpp"
#include "netlab/ethernet/constants.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "netlab/process/module.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

// "src_module[src_index] -> dst_module[dest_index]", the form the reference's own generated
// programs state a stream in ("src stream" / "dest stream" against "src module" / "dest module").
std::vector<std::string> streams_of(process::Network& net, ObjId node) {
    std::vector<std::string> out;
    for (ObjId id : net.objects_of(process::ObjType::Stream)) {
        const auto* rec = net.stream(id);
        if (rec == nullptr) continue;
        if (net.object(rec->from).parent != node) continue;
        out.push_back(std::format("{}[{}] -> {}[{}]", net.object(rec->from).name, rec->attrs.src_index,
                                  net.object(rec->to).name, rec->attrs.dest_index));
    }
    std::ranges::sort(out);
    return out;
}

// "src_module '<statistic>' -> instat[n] dst_module".
std::vector<std::string> statwires_of(process::Network& net, ObjId node) {
    std::vector<std::string> out;
    for (ObjId id : net.objects_of(process::ObjType::Statwire)) {
        const auto* rec = net.statwire(id);
        if (rec == nullptr) continue;
        if (net.object(rec->from).parent != node) continue;
        out.push_back(std::format("{} '{}' -> instat[{}] {}", net.object(rec->from).name, rec->attrs.src_stat,
                                  rec->attrs.dest_index, net.object(rec->to).name));
    }
    std::ranges::sort(out);
    return out;
}

// "module(process model)" for every processor and queue of the node.
std::vector<std::string> modules_of(process::Network& net, ObjId node) {
    std::vector<std::string> out;
    for (const auto& m : net.modules()) {
        if (m == nullptr || net.object(m->objid()).parent != node) continue;
        const std::string& model = m->attrs().process_model;
        // A transceiver is a distinct object kind in the reference and carries no process model
        // there, so it is left out of the comparison. `is_transceiver` cannot be used here: it
        // reads the `transceiver` attribute the transceiver processes publish when they run, and
        // nothing has run yet.
        if (model == "eth_pt_tx" || model == "eth_pt_rx" || model == "eth_bus_tx" || model == "eth_bus_rx")
            continue;
        out.push_back(std::format("{}({})", net.object(m->objid()).name, m->attrs().process_model));
    }
    std::ranges::sort(out);
    return out;
}

}  // namespace

// `ethernet4_hub_adv`: one `ethernet_hub_v2` processor, four ports. Port i takes the receiver's
// channel 0 into hub stream i and leaves hub stream i for the transmitter's channel 0, with the
// receiver's `busy` on instat i.
TEST_CASE("node agreement: ethernet4_hub_adv", "[node][hub]") {
    Scenario s;
    HubNode hub = s.build->add_hub("hub", 4);

    CHECK(modules_of(s.n(), hub.node) == std::vector<std::string>{"hub(ethernet_hub_v2)"});
    CHECK(streams_of(s.n(), hub.node) ==
          std::vector<std::string>{"hub[0] -> hub_tx_0[0]", "hub[1] -> hub_tx_1[0]", "hub[2] -> hub_tx_2[0]",
                                   "hub[3] -> hub_tx_3[0]", "hub_rx_0[0] -> hub[0]", "hub_rx_1[0] -> hub[1]",
                                   "hub_rx_2[0] -> hub[2]", "hub_rx_3[0] -> hub[3]"});
    std::vector<std::string> wires;
    for (int i = 0; i < 4; ++i)
        wires.push_back(std::format("hub_rx_{} '{}' -> instat[{}] hub", i, stat_name::kRxBusy, i));
    std::ranges::sort(wires);
    CHECK(statwires_of(s.n(), hub.node) == wires);
}

// `ethernet4_switch_adv` (and `ethernet4_bridge_adv`, which differs only in naming its dispatch
// `stb_bridge_functions`): four `ethernet_mac_v2` queues and one `bridge_dispatch_v2`. Each MAC
// reaches its transceivers on stream 2 and the dispatch on stream 1; the dispatch reaches MAC i
// on its own stream i, arriving at the MAC's stream 1.
TEST_CASE("node agreement: ethernet4_switch_adv", "[node][switch]") {
    Scenario s;
    SwitchNode sw = s.build->add_switch("sw", 4);

    CHECK(modules_of(s.n(), sw.node) ==
          std::vector<std::string>{"eth_switch(bridge_dispatch_v2)", "mac_0(ethernet_mac_v2)",
                                   "mac_1(ethernet_mac_v2)", "mac_2(ethernet_mac_v2)", "mac_3(ethernet_mac_v2)"});

    std::vector<std::string> want;
    for (int i = 0; i < 4; ++i) {
        want.push_back(std::format("eth_switch[{}] -> mac_{}[1]", i, i));
        want.push_back(std::format("hub_rx_{}[0] -> mac_{}[{}]", i, i, kMacTransceiverStream));
        want.push_back(std::format("mac_{}[1] -> eth_switch[{}]", i, i));
        want.push_back(std::format("mac_{}[{}] -> hub_tx_{}[0]", i, kMacTransceiverStream, i));
    }
    std::ranges::sort(want);
    CHECK(streams_of(s.n(), sw.node) == want);

    std::vector<std::string> wires;
    for (int i = 0; i < 4; ++i) {
        wires.push_back(std::format("hub_rx_{} '{}' -> instat[{}] mac_{}", i, stat_name::kRxBusy, kReceivingInstat, i));
        wires.push_back(
            std::format("hub_tx_{} '{}' -> instat[{}] mac_{}", i, stat_name::kTxBusy, kTransmittingInstat, i));
    }
    std::ranges::sort(wires);
    CHECK(statwires_of(s.n(), sw.node) == wires);
}

// `ethernet_station_adv`: a generator, `ethernet_mac_interface`, a sink and one
// `ethernet_mac_v2`. The MAC keeps stream 0 for the interface and reaches its transceivers on
// stream 2; the interface answers on its own stream 1 and sends to the sink on stream 0.
//
// Two differences from the reference are deliberate and are NOT pinned as agreement. The
// reference's generator is `bursty_gen` running `bursty_source` where ours is `source` running
// `simple_source`, and its interface module is `eth_mac_intf` where ours is `mac_if`; and its
// transceivers declare four channels, wiring all four into MAC streams 2..5, where ours build
// one. Both are recorded in sim/docs/node-models.md section 3, the second as an open question.
TEST_CASE("node agreement: ethernet_station_adv", "[node][station]") {
    Scenario s;
    StationNode st = s.build->add_station("sta");

    CHECK(modules_of(s.n(), st.node) ==
          std::vector<std::string>{"mac(ethernet_mac_v2)", "mac_if(ethernet_mac_interface)", "sink(eth_sink_v2)",
                                   "source(simple_source)"});
    std::vector<std::string> want{std::format("hub_rx_0[0] -> mac[{}]", kMacTransceiverStream),
                                  std::format("mac[{}] -> mac_if[1]", kMacHigherLayerStream),
                                  std::format("mac[{}] -> hub_tx_0[0]", kMacTransceiverStream),
                                  "mac_if[0] -> sink[0]",
                                  std::format("mac_if[1] -> mac[{}]", kMacHigherLayerStream),
                                  "source[0] -> mac_if[0]"};
    std::ranges::sort(want);
    CHECK(streams_of(s.n(), st.node) == want);
    std::vector<std::string> wires{
        std::format("hub_rx_0 '{}' -> instat[{}] mac", stat_name::kRxBusy, kReceivingInstat),
        std::format("hub_tx_0 '{}' -> instat[{}] mac", stat_name::kTxBusy, kTransmittingInstat)};
    std::ranges::sort(wires);
    CHECK(statwires_of(s.n(), st.node) == wires);
}

// `ethcoax_station_adv`: the coax station is NOT renumbered. `eth_mac_v2` reads its streams by
// number -- 0 for the bus transceivers, 1 for the higher layer -- and the model agrees with the
// spec on it: its MAC leaves stream 0 for the bus transmitter and stream 1 for `eth_mac_intf`,
// and the bus receiver arrives on stream 0. Its three input statistic wires are the deference
// variable on instat 0, the receiver's collision status on instat 1 and the transmitter's `busy`
// on instat 2, which is what `kBusDeferenceInstat`, `kBusCollisionInstat` and
// `kBusTransmittingInstat` are.
//
// This case exists because the point-to-point renumbering above must not reach here, and in the
// first attempt at it, it did.
TEST_CASE("node agreement: the coax MAC keeps its fixed stream numbers", "[node][coax]") {
    Scenario s;
    BusNode bus = s.build->add_bus("bus", 2);
    CoaxStation cs = s.build->add_coax_station("cs", bus, 0);

    const auto streams = streams_of(s.n(), cs.node);
    // Stream 0 of the MAC goes to a bus transmitter, stream 1 to the higher layer. Matched on the
    // prefix because the transceiver module's name is the builder's, not the reference's.
    const auto leaves_on = [&streams](int index) {
        const std::string prefix = std::format("mac[{}] -> ", index);
        for (const std::string& x : streams)
            if (x.starts_with(prefix)) return x.substr(prefix.size());
        return std::string{};
    };
    CHECK(leaves_on(0).starts_with("bus_tx"));
    CHECK(leaves_on(1) == "mac_if[1]");
    CHECK(std::ranges::any_of(streams, [](const std::string& x) {
        return x.starts_with("bus_rx") && x.ends_with("-> mac[0]");
    }));

    // The statistic wires are NOT pinned here, and that is a deviation rather than an omission.
    // In `ethcoax_station_adv` the carrier and collision state comes from the station's own bus
    // receiver, which the link's pipeline stages drive. We compute it in one medium process per
    // segment instead (`ethernet.md` section 3: "the bus medium is one process per segment"), so
    // two of this station's input wires leave a module of the medium's node, not of its own, and
    // a per-node comparison cannot see them. The instat indices they arrive on are the ones the
    // model uses -- deference 0, collision status 1, transmitter busy 2 -- and `test_bus.cpp`
    // and `test_deference.cpp` exercise them.
    // What IS comparable is the three wires whose source is a module of this node, and the instat
    // indices they arrive on, which are the model's: the deference variable on 0 and the
    // transmitter's `busy` on 2.
    const auto wires = statwires_of(s.n(), cs.node);
    REQUIRE(wires.size() == 3);  // defer -> mac, mac -> defer, bus transmitter -> mac
    const auto arrives = [&wires](std::string_view src_prefix, std::string_view dst) {
        for (const std::string& w : wires)
            if (w.starts_with(src_prefix) && w.ends_with(dst)) {
                const auto open = w.rfind("instat[");
                return std::stoi(w.substr(open + 7));
            }
        return -1;
    };
    CHECK(arrives("defer ", "mac") == kBusDeferenceInstat);
    CHECK(arrives("bus_tx", "mac") == kBusTransmittingInstat);
}
