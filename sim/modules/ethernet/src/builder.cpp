#include "netlab/ethernet/builder.hpp"

#include <format>

#include "netlab/ethernet/bridge.hpp"
#include "netlab/ethernet/bus.hpp"
#include "netlab/ethernet/formats.hpp"
#include "netlab/ethernet/hub.hpp"
#include "netlab/ethernet/mac.hpp"
#include "netlab/ethernet/station.hpp"
#include "netlab/ethernet/stp.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "netlab/process/attributes.hpp"
#include "netlab/process/models.hpp"

namespace netlab::ethernet {

void register_models(process::Network& net) {
    register_formats(net.formats());
    auto& reg = net.models();
    register_transceiver_models(reg);
    register_bus_models(reg);
    (void)reg.add<EthernetMac>("ethernet_mac_v2");
    (void)reg.add<EthernetHub>("ethernet_hub_v2");
    (void)reg.add<MacInterface>("ethernet_mac_interface");
    (void)reg.add<EthSink>("eth_sink_v2");
    (void)reg.add<BridgeDispatch>("bridge_dispatch_v2");
    (void)reg.add<BridgeRelay>("bridge_mac_relay_entity_v2");
    (void)reg.add<BridgeProtocolEntity>("bridge_protocol_entity");
    process::models::register_std_models(reg);
}

EthBuilder::EthBuilder(process::Network& net, EthShared& shared) : net_(&net), shared_(&shared) {
    register_models(net);
    EthShared::install(net, shared);
}

Port EthBuilder::add_transceivers(ObjId node, const std::string& prefix, int index) {
    Port p;
    p.node = node;
    process::ModuleAttrs tx_attrs;
    tx_attrs.process_model = "eth_pt_tx";
    process::ModuleAttrs rx_attrs;
    rx_attrs.process_model = "eth_pt_rx";
    p.tx = *net_->add_module(node, std::format("{}_tx_{}", prefix, index), process::ModuleKind::Processor, tx_attrs);
    p.rx = *net_->add_module(node, std::format("{}_rx_{}", prefix, index), process::ModuleKind::Processor, rx_attrs);
    return p;
}

StationNode EthBuilder::add_station(const std::string& name, const StationOptions& opt,
                                    kernel::PartitionId partition) {
    StationNode st;
    st.node = *net_->add_node(name, partition);

    process::ModuleAttrs mac_attrs;
    mac_attrs.process_model = "ethernet_mac_v2";
    mac_attrs.subqueues = 1;
    st.mac = *net_->add_module(st.node, "mac", process::ModuleKind::Queue, mac_attrs);
    net_->set_attr(st.mac, "MAC Parameters.Address", process::AttrValue{opt.address});
    net_->set_attr(st.mac, "MAC Parameters.Operational Mode",
                   process::AttrValue{static_cast<std::int64_t>(opt.full_duplex ? 1 : 0)});
    net_->set_attr(st.mac, "MAC Parameters.Promiscuous Mode",
                   process::AttrValue{static_cast<std::int64_t>(opt.promiscuous ? 1 : 0)});

    st.port = add_transceivers(st.node, "hub", 0);
    st.port.mac = st.mac;
    // The address pool is filled before the run, so the allocation cannot depend on how far
    // each partition has got through its time-0 interrupts (see shared.hpp).
    shared_->addresses().register_mac(st.mac, opt.address, false, false);

    // MAC stream 2 <-> transceiver channel 0, which is what `ethernet_station_adv` wires: its
    // `hub_rx0` channel 0 enters the MAC on stream 2 and the MAC leaves on stream 2 for
    // `hub_tx0` channel 0, with stream 0 reserved for the higher layer. (The station's
    // transceivers declare four channels and wire all four, on MAC streams 2..5; we build one --
    // see sim/docs/node-models.md section 3.) Nothing behavioural rests on the index: both sides
    // find the transceiver stream by looking for a module that is one, not by number
    // (topology.cpp, out_stream_to_transceiver), which is why this was free to be wrong.
    (void)net_->add_stream(st.mac, st.port.tx, process::StreamAttrs{kMacTransceiverStream, 0, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net_->add_stream(st.port.rx, st.mac, process::StreamAttrs{0, kMacTransceiverStream, SimTime{}, process::IntrptMethod::Scheduled});
    // Statistic wires: transmitter busy -> instat 0, receiver busy -> instat 1.
    (void)net_->add_statwire(st.port.tx, st.mac,
                             process::StatwireAttrs{std::string(stat_name::kTxBusy), kTransmittingInstat, SimTime{},
                                                    process::IntrptMethod::Scheduled, {}});
    (void)net_->add_statwire(st.port.rx, st.mac,
                             process::StatwireAttrs{std::string(stat_name::kRxBusy), kReceivingInstat, SimTime{},
                                                    process::IntrptMethod::Scheduled, {}});

    if (opt.with_traffic_stack) {
        process::ModuleAttrs if_attrs;
        if_attrs.process_model = "ethernet_mac_interface";
        st.mac_if = *net_->add_module(st.node, "mac_if", process::ModuleKind::Processor, if_attrs);
        process::ModuleAttrs src_attrs;
        src_attrs.process_model = "simple_source";
        st.source = *net_->add_module(st.node, "source", process::ModuleKind::Processor, src_attrs);
        net_->set_attr(st.source, "Packet Interarrival Time", process::AttrValue{opt.interarrival});
        net_->set_attr(st.source, "Packet Size", process::AttrValue{opt.packet_size});
        net_->set_attr(st.source, "Start Time", process::AttrValue{opt.start_time});
        process::ModuleAttrs sink_attrs;
        sink_attrs.process_model = "eth_sink_v2";
        st.sink = *net_->add_module(st.node, "sink", process::ModuleKind::Processor, sink_attrs);

        (void)net_->add_stream(st.source, st.mac_if, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac_if, st.sink, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
        // `eth_mac_intf` stream 1 <-> MAC stream 0, as `ethernet_station_adv` has it.
        (void)net_->add_stream(st.mac_if, st.mac, process::StreamAttrs{1, kMacHigherLayerStream, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac, st.mac_if, process::StreamAttrs{kMacHigherLayerStream, 1, SimTime{}, process::IntrptMethod::Scheduled});
    } else if (!opt.higher_model.empty()) {
        process::ModuleAttrs hl;
        hl.process_model = opt.higher_model;
        hl.subqueues = 1;
        st.mac_if = *net_->add_module(st.node, "llc", process::ModuleKind::Queue, hl);
        (void)net_->add_stream(st.mac_if, st.mac, process::StreamAttrs{0, kMacHigherLayerStream, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac, st.mac_if, process::StreamAttrs{kMacHigherLayerStream, 0, SimTime{}, process::IntrptMethod::Scheduled});
    }
    return st;
}

HubNode EthBuilder::add_hub(const std::string& name, int ports, kernel::PartitionId partition) {
    HubNode hub;
    hub.node = *net_->add_node(name, partition);
    process::ModuleAttrs hub_attrs;
    hub_attrs.process_model = "ethernet_hub_v2";
    hub.hub = *net_->add_module(hub.node, "hub", process::ModuleKind::Processor, hub_attrs);
    for (int i = 0; i < ports; ++i) {
        Port p = add_transceivers(hub.node, "hub", i);
        // Port i: in stream i from the receiver, out stream i to the transmitter, instat i.
        (void)net_->add_stream(p.rx, hub.hub, process::StreamAttrs{0, i, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(hub.hub, p.tx, process::StreamAttrs{i, 0, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_statwire(p.rx, hub.hub,
                                 process::StatwireAttrs{std::string(stat_name::kRxBusy), i, SimTime{},
                                                        process::IntrptMethod::Scheduled, {}});
        hub.ports.push_back(p);
    }
    return hub;
}

SwitchNode EthBuilder::add_switch(const std::string& name, int ports, kernel::PartitionId partition,
                                  const SwitchOptions& opt) {
    SwitchNode sw;
    sw.node = *net_->add_node(name, partition);

    // The port MACs and their transceivers are created *before* the queue module that runs the
    // bridge processes. Our kernel runs all events of one timestamp in module order (the event
    // key is (time, priority, source module, sequence)), so every port MAC finishes its two-step
    // initialisation before the dispatch reaches `spawn` and the spanning-tree entity sends its
    // first BPDU. The real kernel orders equal-time interrupts by generation instead, which is
    // what makes the dispatch's four initialisation steps enough there.
    for (int i = 0; i < ports; ++i) {
        process::ModuleAttrs mac_attrs;
        mac_attrs.process_model = "ethernet_mac_v2";
        mac_attrs.subqueues = 1;
        const ObjId mac = *net_->add_module(sw.node, std::format("mac_{}", i), process::ModuleKind::Queue, mac_attrs);
        // The switch preset: promiscuous, full duplex, automatic address.
        net_->set_attr(mac, "MAC Parameters.Promiscuous Mode", process::AttrValue{std::int64_t{1}});
        net_->set_attr(mac, "MAC Parameters.Operational Mode", process::AttrValue{std::int64_t{1}});
        Port p = add_transceivers(sw.node, "hub", i);
        p.mac = mac;
        // MAC stream 2 <-> transceiver channel 0, as `ethernet4_switch_adv` and
        // `ethernet4_bridge_adv` wire it (`hub_rx_to_mac_00` is src 0 / dest 2, `mac_0_to_hub_tx0`
        // is src 2 / dest 0). Stream 1 goes to the dispatch, below.
        (void)net_->add_stream(mac, p.tx, process::StreamAttrs{kMacTransceiverStream, 0, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(p.rx, mac, process::StreamAttrs{0, kMacTransceiverStream, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_statwire(p.tx, mac,
                                 process::StatwireAttrs{std::string(stat_name::kTxBusy), kTransmittingInstat,
                                                        SimTime{}, process::IntrptMethod::Scheduled, {}});
        (void)net_->add_statwire(p.rx, mac,
                                 process::StatwireAttrs{std::string(stat_name::kRxBusy), kReceivingInstat, SimTime{},
                                                        process::IntrptMethod::Scheduled, {}});
        // A bridge port is never a valid destination for a random traffic source.
        shared_->addresses().register_mac(mac, kAutoAssignAddr, false, true);
        sw.macs.push_back(mac);
        sw.ports.push_back(p);
    }

    process::ModuleAttrs disp_attrs;
    disp_attrs.process_model = "bridge_dispatch_v2";
    disp_attrs.subqueues = 2;  // 0 = BPDUs, 1 = data
    sw.dispatch = *net_->add_module(sw.node, "eth_switch", process::ModuleKind::Queue, disp_attrs);

    for (int i = 0; i < ports; ++i) {
        // mac_<n> stream 1 <-> dispatch stream n.
        const ObjId mac = sw.macs[static_cast<std::size_t>(i)];
        (void)net_->add_stream(mac, sw.dispatch, process::StreamAttrs{1, i, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(sw.dispatch, mac, process::StreamAttrs{i, 1, SimTime{}, process::IntrptMethod::Scheduled});
        net_->set_attr(sw.dispatch, std::format("Port Configuration.{}.Name", i),
                       process::AttrValue{std::format("P{}", i)});
        // The port rows of the studied switch node models: P1..P(N-1) carry an explicit
        // `Fast Start Mode = Disabled`, so an inter-switch port is not an edge port that would
        // forward (and duplicate) frames before the tree has converged; P0 keeps the process
        // model's default. `SwitchOptions::fast_start` overrides every row.
        std::optional<FastStart> fs = opt.fast_start;
        if (!fs && i > 0) fs = FastStart::Disabled;
        if (fs)
            net_->set_attr(sw.dispatch, std::format("Port Configuration.{}.Fast Start Mode", i),
                           process::AttrValue{static_cast<std::int64_t>(*fs)});
    }
    return sw;
}

BusNode EthBuilder::add_bus(const std::string& name, int taps, double rate, kernel::PartitionId partition) {
    BusNode bus;
    bus.node = *net_->add_node(name, partition);
    process::ModuleAttrs attrs;
    attrs.process_model = "eth_bus_medium";
    bus.medium = *net_->add_module(bus.node, "medium", process::ModuleKind::Processor, attrs);
    net_->set_attr(bus.medium, "data rate", process::AttrValue{rate});
    bus.taps = taps;
    for (int i = 0; i < taps; ++i) net_->set_attr(bus.medium, std::format("tap {} offset", i), process::AttrValue{0.0});
    return bus;
}

void EthBuilder::set_tap_offset(const BusNode& bus, int tap, SimTime offset) {
    net_->set_attr(bus.medium, std::format("tap {} offset", tap), process::AttrValue{offset.seconds()});
}

CoaxStation EthBuilder::add_coax_station(const std::string& name, const BusNode& bus, int tap,
                                         const StationOptions& opt, kernel::PartitionId partition) {
    CoaxStation st;
    st.node = *net_->add_node(name, partition);
    const double rate = [&] {
        auto v = net_->attr(bus.medium, "data rate");
        if (!v) return kRate10M;
        auto d = process::attr_as_double(*v);
        return d ? *d : kRate10M;
    }();

    process::ModuleAttrs mac_attrs;
    mac_attrs.process_model = "ethernet_mac_v2";
    mac_attrs.subqueues = 1;
    st.mac = *net_->add_module(st.node, "mac", process::ModuleKind::Queue, mac_attrs);
    net_->set_attr(st.mac, "MAC Parameters.Address", process::AttrValue{opt.address});
    // A bus MAC is always half duplex.
    net_->set_attr(st.mac, "MAC Parameters.Operational Mode", process::AttrValue{std::int64_t{0}});
    net_->set_attr(st.mac, "MAC Parameters.Promiscuous Mode",
                   process::AttrValue{static_cast<std::int64_t>(opt.promiscuous ? 1 : 0)});

    // A tap is always connected to its segment.
    shared_->addresses().register_mac(st.mac, opt.address, true, false);

    process::ModuleAttrs tx_attrs;
    tx_attrs.process_model = "eth_bus_tx";
    st.tx = *net_->add_module(st.node, "bus_tx", process::ModuleKind::Processor, tx_attrs);
    net_->set_attr(st.tx, "data rate", process::AttrValue{rate});
    process::ModuleAttrs rx_attrs;
    rx_attrs.process_model = "eth_bus_rx";
    st.rx = *net_->add_module(st.node, "bus_rx", process::ModuleKind::Processor, rx_attrs);
    net_->set_attr(st.rx, "data rate", process::AttrValue{rate});
    process::ModuleAttrs def_attrs;
    def_attrs.process_model = "eth_defer_v2";
    st.defer = *net_->add_module(st.node, "defer", process::ModuleKind::Processor, def_attrs);
    net_->set_attr(st.defer, "data rate", process::AttrValue{rate});

    // MAC <-> bus transceivers, transceivers <-> medium (zero delay: one partition).
    (void)net_->add_stream(st.mac, st.tx, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net_->add_stream(st.rx, st.mac, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net_->add_stream(st.tx, bus.medium, process::StreamAttrs{0, tap, SimTime{}, process::IntrptMethod::Scheduled});
    (void)net_->add_stream(bus.medium, st.rx, process::StreamAttrs{tap, 0, SimTime{}, process::IntrptMethod::Scheduled});

    // Statistic wires: deference -> instat 0, collision -> instat 1, transmitting -> instat 2;
    // the medium's carrier sense feeds the deference process on its instat 1.
    (void)net_->add_statwire(st.defer, st.mac,
                             process::StatwireAttrs{"deference", kBusDeferenceInstat, SimTime{},
                                                    process::IntrptMethod::Scheduled, {}});
    (void)net_->add_statwire(bus.medium, st.mac,
                             process::StatwireAttrs{std::format("{} {}", stat_name::kBusCollision, tap),
                                                    kBusCollisionInstat, SimTime{},
                                                    process::IntrptMethod::Scheduled, {}});
    (void)net_->add_statwire(st.tx, st.mac,
                             process::StatwireAttrs{std::string(stat_name::kTxBusy), kBusTransmittingInstat,
                                                    SimTime{}, process::IntrptMethod::Scheduled, {}});
    (void)net_->add_statwire(bus.medium, st.defer,
                             process::StatwireAttrs{std::format("{} {}", stat_name::kBusBusy, tap),
                                                    kDeferCarrierInstat, SimTime{},
                                                    process::IntrptMethod::Scheduled, {}});
    // ... and the MAC's own `Frame Waiting` feeds it on instat 0, which is how the deference
    // process knows whether this station has anything to be released for. The reference enables
    // only the falling edge on this wire; we enable both, because our kernel updates an input
    // statistic's level when an interrupt is delivered over the wire and not when the source
    // writes it, so a wire with the rising edge switched off would never show a 1 at all. The
    // state machine ignores the rising edge instead (the `eth_defer_v2` state table in
    // sim/docs/ethernet.md).
    (void)net_->add_statwire(st.mac, st.defer,
                             process::StatwireAttrs{"Ethcoax.Frame Waiting", kDeferFrameWaitingInstat,
                                                    SimTime{}, process::IntrptMethod::Scheduled, {}});

    if (opt.with_traffic_stack) {
        process::ModuleAttrs if_attrs;
        if_attrs.process_model = "ethernet_mac_interface";
        st.mac_if = *net_->add_module(st.node, "mac_if", process::ModuleKind::Processor, if_attrs);
        process::ModuleAttrs src_attrs;
        src_attrs.process_model = "simple_source";
        st.source = *net_->add_module(st.node, "source", process::ModuleKind::Processor, src_attrs);
        net_->set_attr(st.source, "Packet Interarrival Time", process::AttrValue{opt.interarrival});
        net_->set_attr(st.source, "Packet Size", process::AttrValue{opt.packet_size});
        net_->set_attr(st.source, "Start Time", process::AttrValue{opt.start_time});
        process::ModuleAttrs sink_attrs;
        sink_attrs.process_model = "eth_sink_v2";
        st.sink = *net_->add_module(st.node, "sink", process::ModuleKind::Processor, sink_attrs);
        (void)net_->add_stream(st.source, st.mac_if, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac_if, st.sink, process::StreamAttrs{0, 0, SimTime{}, process::IntrptMethod::Scheduled});
        // The coax MAC's streams are FIXED, not discovered: 0 is the bus transceivers and 1 the
        // higher layer, which is what `eth_mac_v2` reads (spec-ethernet-arp.md section 16).
        // The ptp station's renumbering above must not reach here.
        (void)net_->add_stream(st.mac_if, st.mac, process::StreamAttrs{1, 1, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac, st.mac_if, process::StreamAttrs{1, 1, SimTime{}, process::IntrptMethod::Scheduled});
    } else if (!opt.higher_model.empty()) {
        process::ModuleAttrs hl;
        hl.process_model = opt.higher_model;
        hl.subqueues = 1;
        st.mac_if = *net_->add_module(st.node, "llc", process::ModuleKind::Queue, hl);
        (void)net_->add_stream(st.mac_if, st.mac, process::StreamAttrs{0, 1, SimTime{}, process::IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac, st.mac_if, process::StreamAttrs{1, 0, SimTime{}, process::IntrptMethod::Scheduled});
    }
    return st;
}

void EthBuilder::connect(const Port& a, const Port& b, const LinkSpec& spec) {
    (void)net_->add_stream(a.tx, b.rx, process::StreamAttrs{0, 0, spec.delay, process::IntrptMethod::Scheduled});
    (void)net_->add_stream(b.tx, a.rx, process::StreamAttrs{0, 0, spec.delay, process::IntrptMethod::Scheduled});
    const double delay_s = spec.delay.seconds();
    for (ObjId tx : {a.tx, b.tx}) {
        net_->set_attr(tx, "data rate", process::AttrValue{spec.rate});
        net_->set_attr(tx, "delay", process::AttrValue{delay_s});
    }
    for (ObjId rx : {a.rx, b.rx}) {
        net_->set_attr(rx, "data rate", process::AttrValue{spec.rate});
        net_->set_attr(rx, "delay", process::AttrValue{delay_s});
        net_->set_attr(rx, "ber", process::AttrValue{spec.ber});
        net_->set_attr(rx, "ecc threshold", process::AttrValue{spec.ecc_threshold});
    }
    net_->set_attr(a.tx, "peer rx", process::AttrValue{static_cast<std::int64_t>(b.rx)});
    net_->set_attr(b.tx, "peer rx", process::AttrValue{static_cast<std::int64_t>(a.rx)});
    // Both ends are connected now, so their MACs take part in the address allocation.
    for (const Port& p : {a, b}) {
        if (p.mac == process::kInvalidObjId) continue;
        std::int64_t configured = kAutoAssignAddr;
        if (auto v = net_->attr(p.mac, "MAC Parameters.Address"))
            if (auto i = process::attr_as_int(*v)) configured = *i;
        shared_->addresses().register_mac(p.mac, configured, true, false);
    }
}

}  // namespace netlab::ethernet
