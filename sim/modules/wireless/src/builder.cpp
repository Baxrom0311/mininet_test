#include "netlab/wireless/builder.hpp"

#include <cmath>
#include <utility>

#include "netlab/process/models.hpp"
#include "netlab/wireless/frames.hpp"

namespace netlab::wireless {

using namespace process::kp;
using process::AttrValue;
using process::IntrptMethod;
using process::IntrptType;
using process::ModuleAttrs;
using process::ModuleKind;
using process::StatwireAttrs;
using process::StreamAttrs;

// ---- wlan_mac_interface ----------------------------------------------------------------------

const FsmDef& WlanMacInterface::table() {
    static const FsmDef def = [] {
        FsmDef d;
        d.model = "wlan_mac_interface";
        d.doc = "Attaches the wlan_mac_request ICI going down and passes everything coming up "
                "through unchanged.";
        d.initial = "INIT";
        d.states = {
            {"INIT", true, "init_enter", "", "Reads the destination address."},
            {"IDLE", false, "", "idle_exit", "Relays packets in both directions."},
        };
        d.transitions = {
            {"INIT", "IDLE", "", "", "tr_init"},
            {"IDLE", "IDLE", "", "", "tr_idle"},
        };
        d.attributes = {
            {"Destination Address", AttrValue{std::int64_t{kBroadcastAddr}}, "",
             "MAC address the higher layer's traffic goes to; -1 = broadcast", {}},
            {"Protocol Type", AttrValue{std::int64_t{-1}}, "", "", {}},
            {"Type of Service", AttrValue{std::int64_t{0}}, "", "", {}},
        };
        d.intrpts.begsim = true;
        return d;
    }();
    return def;
}

void WlanMacInterface::bind(Binder& b) {
    b.exec("init_enter", &WlanMacInterface::init_enter);
    b.exec("idle_exit", &WlanMacInterface::idle_exit);
}

void WlanMacInterface::init_enter() {
    self_ = op_id_self().value_or(process::kInvalidObjId);
    std::int64_t v = kBroadcastAddr;
    if (op_ima_obj_attr_get(self_, "Destination Address", v)) dest_ = v;
    std::int64_t p = -1;
    if (op_ima_obj_attr_get(self_, "Protocol Type", p)) protocol_ = static_cast<std::int32_t>(p);
    std::int64_t t = 0;
    if (op_ima_obj_attr_get(self_, "Type of Service", t)) tos_ = static_cast<std::int32_t>(t);
}

void WlanMacInterface::idle_exit() {
    if (op_intrpt_type().value_or(IntrptType::Invalid) != IntrptType::Stream) return;
    const int strm = op_intrpt_strm().value_or(-1);
    auto got = op_pk_get(strm);
    if (!got) return;
    if (strm == 0) {
        // Downwards: stamp the request and hand it to the MAC on output stream 1.
        if (auto ici = op_ici_create(ici_name::kWlanMacRequest)) {
            (void)op_ici_attr_set_int64(*ici, "dest_addr", dest_);
            (void)op_ici_attr_set_int32(*ici, "protocol_type", protocol_);
            (void)op_ici_attr_set_int32(*ici, "type_of_service", tos_);
            (void)op_ici_install(std::move(*ici));
        }
        (void)op_pk_send(std::move(*got), 1);
        (void)op_ici_install(std::nullopt);
    } else {
        // Upwards: straight through on output stream 0.
        (void)op_pk_send(std::move(*got), 0);
    }
}

// ---- registration ----------------------------------------------------------------------------

void register_models(process::Network& net) {
    register_formats(net.formats());
    register_radio_models(net.models());
    register_mac_model(net.models());
    (void)net.models().add<WlanMacInterface>("wlan_mac_interface");
    process::models::register_std_models(net.models());
}

// ---- WlanBuilder -----------------------------------------------------------------------------

WlanBuilder::WlanBuilder(process::Network& net, WirelessShared& shared,
                         kernel::PartitionId medium_partition)
    : net_(&net), shared_(&shared), partition_(medium_partition) {
    register_models(net);
    WirelessShared::install(net, shared);
    ModuleAttrs attrs;
    attrs.process_model = "wlan_radio_medium";
    const ObjId node = *net_->add_node("radio_medium", partition_);
    medium_ = *net_->add_module(node, "medium", ModuleKind::Processor, attrs);
    shared_->set_medium(medium_);
}

StationNode WlanBuilder::add_station(const std::string& name, const StationOptions& opt) {
    StationNode st;
    st.node = *net_->add_node(name, partition_);
    ++station_counter_;

    // ---- the MAC ------------------------------------------------------------------------------
    ModuleAttrs mac_attrs;
    mac_attrs.process_model = "wlan_mac";
    mac_attrs.subqueues = 1;
    st.mac = *net_->add_module(st.node, "wireless_lan_mac", ModuleKind::Queue, mac_attrs);
    const std::int64_t address =
        opt.address == kUnsetAddr ? static_cast<std::int64_t>(station_counter_) : opt.address;
    net_->set_attr(st.mac, attr::kAddress, AttrValue{address});
    net_->set_attr(st.mac, attr::kBssIdentifier, AttrValue{opt.bss_id});
    net_->set_attr(st.mac, attr::kAccessPointFunctionality,
                   AttrValue{static_cast<std::int64_t>(opt.access_point ? 1 : 0)});
    net_->set_attr(st.mac, attr::kPhysicalCharacteristics, AttrValue{std::string(to_string(opt.phy))});
    net_->set_attr(st.mac, attr::kDataRate, AttrValue{opt.data_rate_bps});
    net_->set_attr(st.mac, attr::kRtsThreshold,
                   AttrValue{opt.rts_threshold_octets});
    net_->set_attr(st.mac, attr::kFragThreshold,
                   AttrValue{opt.frag_threshold_octets});
    net_->set_attr(st.mac, attr::kShortRetryLimit, AttrValue{static_cast<std::int64_t>(opt.short_retry_limit)});
    net_->set_attr(st.mac, attr::kLongRetryLimit, AttrValue{static_cast<std::int64_t>(opt.long_retry_limit)});
    net_->set_attr(st.mac, attr::kRxPowerThreshold, AttrValue{opt.rx_power_threshold_dbm});
    net_->set_attr(st.mac, attr::kBufferSize, AttrValue{static_cast<std::int64_t>(opt.buffer_bits)});
    net_->set_attr(st.mac, attr::kApBeaconInterval, AttrValue{opt.beacon_interval.seconds()});

    // ---- the radio transceivers ---------------------------------------------------------------
    ModuleAttrs tx_attrs;
    tx_attrs.process_model = "wlan_radio_tx";
    st.tx = *net_->add_module(st.node, "ra_tx", ModuleKind::Processor, tx_attrs);
    ModuleAttrs rx_attrs;
    rx_attrs.process_model = "wlan_radio_rx";
    st.rx = *net_->add_module(st.node, "ra_rx", ModuleKind::Processor, rx_attrs);

    const PhyParams phy = phy_params(opt.phy, opt.data_rate_bps);
    const double min_freq = opt.phy == PhyType::Ofdm11a
                                ? phy.first_channel_min_freq_hz +
                                      static_cast<double>(opt.channel - 1) * phy.channel_spacing_hz
                                : dsss_channel_min_freq_hz(opt.channel);

    TxChannelAttrs txc;
    txc.data_rate_bps = opt.data_rate_bps;
    txc.bandwidth_hz = phy.channel_bandwidth_hz;
    txc.min_frequency_hz = min_freq;
    txc.power_w = opt.transmit_power_w;
    txc.modulation = opt.modulation;
    txc.packet_formats = {std::string(fmt_name::kWlanControl), std::string(fmt_name::kWlanMac)};

    RxChannelAttrs rxc;
    rxc.data_rate_bps = opt.data_rate_bps;
    rxc.bandwidth_hz = phy.channel_bandwidth_hz;
    rxc.min_frequency_hz = min_freq;
    rxc.modulation = opt.modulation;
    rxc.noise_figure = opt.noise_figure;
    rxc.ecc_threshold = opt.ecc_threshold;
    rxc.packet_formats = {std::string(fmt_name::kWlanControl), std::string(fmt_name::kWlanMac)};

    RadioRegistration txreg;
    txreg.node = st.node;
    txreg.module = st.tx;
    txreg.mac = st.mac;
    txreg.initial_position = opt.position;
    txreg.trajectory = opt.trajectory;
    txreg.tx = txc;
    st.tx_radio = shared_->add_radio(std::move(txreg));

    RadioRegistration rxreg;
    rxreg.node = st.node;
    rxreg.module = st.rx;
    rxreg.mac = st.mac;
    rxreg.initial_position = opt.position;
    rxreg.trajectory = opt.trajectory;
    rxreg.rx = rxc;
    // MEASURED (fact 7): the same number the MAC compares its carrier sense against also bounds
    // what the ecc stage will accept, because the reference copies it into the receiver channel's
    // state. Without this the field was dead and every builder-made scenario ran with a 0 W
    // reception threshold, so a station would decode a frame at any power the SNR curve allowed.
    rxreg.rx_power_threshold_w = std::pow(10.0, opt.rx_power_threshold_dbm / 10.0) / 1000.0;
    st.rx_radio = shared_->add_radio(std::move(rxreg));

    if (opt.antenna) {
        shared_->antennas().set(ModuleRef{st.node, st.tx}, *opt.antenna);
        shared_->antennas().set(ModuleRef{st.node, st.rx}, *opt.antenna);
    }

    // ---- the wiring the reference's node model has ---------------------------------------------
    (void)net_->add_stream(st.mac, st.tx, StreamAttrs{kStrmToPhy, 0, SimTime{}, IntrptMethod::Scheduled});
    (void)net_->add_stream(st.rx, st.mac, StreamAttrs{0, kStrmFromPhy, SimTime{}, IntrptMethod::Scheduled});
    // MEASURED (fact 6): received power to input statistic 0, transmitter busy to 1.
    (void)net_->add_statwire(st.rx, st.mac,
                             StatwireAttrs{std::string(stat::kRadioRxPower), kInstatRxPower, SimTime{},
                                           IntrptMethod::Scheduled, {}});
    (void)net_->add_statwire(st.tx, st.mac,
                             StatwireAttrs{std::string(stat::kRadioTxBusy), kInstatTxBusy, SimTime{},
                                           IntrptMethod::Scheduled, {}});

    // ---- the higher layer ---------------------------------------------------------------------
    if (opt.with_traffic_stack) {
        ModuleAttrs if_attrs;
        if_attrs.process_model = "wlan_mac_interface";
        st.mac_if = *net_->add_module(st.node, "mac_if", ModuleKind::Processor, if_attrs);
        net_->set_attr(st.mac_if, "Destination Address", AttrValue{opt.traffic_destination});

        ModuleAttrs src_attrs;
        src_attrs.process_model = "simple_source";
        st.source = *net_->add_module(st.node, "source", ModuleKind::Processor, src_attrs);
        net_->set_attr(st.source, "Packet Interarrival Time", AttrValue{opt.interarrival});
        net_->set_attr(st.source, "Packet Size", AttrValue{opt.packet_size});
        net_->set_attr(st.source, "Start Time", AttrValue{opt.start_time});
        if (opt.stop_time >= 0.0)
            net_->set_attr(st.source, "Stop Time", AttrValue{opt.stop_time});

        ModuleAttrs sink_attrs;
        sink_attrs.process_model = "sink";
        st.sink = *net_->add_module(st.node, "sink", ModuleKind::Processor, sink_attrs);

        (void)net_->add_stream(st.source, st.mac_if, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac_if, st.mac, StreamAttrs{1, kStrmFromHigher, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac, st.mac_if, StreamAttrs{kStrmToHigher, 1, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac_if, st.sink, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Scheduled});
    } else if (!opt.higher_model.empty()) {
        ModuleAttrs hl;
        hl.process_model = opt.higher_model;
        st.mac_if = *net_->add_module(st.node, "higher", ModuleKind::Processor, hl);
        (void)net_->add_stream(st.mac_if, st.mac, StreamAttrs{0, kStrmFromHigher, SimTime{}, IntrptMethod::Scheduled});
        (void)net_->add_stream(st.mac, st.mac_if, StreamAttrs{kStrmToHigher, 0, SimTime{}, IntrptMethod::Scheduled});
    }
    return st;
}

void WlanBuilder::set_antenna(const StationNode& s, AntennaMount a) {
    shared_->antennas().set(ModuleRef{s.node, s.tx}, a);
    shared_->antennas().set(ModuleRef{s.node, s.rx}, std::move(a));
}

}  // namespace netlab::wireless
