#include "netlab/wireless/constants.hpp"

#include <cmath>

#include "netlab/netmodel/pipeline.hpp"

namespace netlab::wireless {

std::string_view to_string(PhyType p) {
    switch (p) {
        case PhyType::Fhss: return "fhss";
        case PhyType::DsssLong: return "dsss-long";
        case PhyType::DsssShort: return "dsss-short";
        case PhyType::InfraRed: return "infra-red";
        case PhyType::Ofdm11a: return "ofdm-11a";
        case PhyType::ErpOfdm11g: return "erp-ofdm-11g";
    }
    return "unknown";
}

PhyParams phy_params(PhyType p, double data_rate_bps) {
    PhyParams q;
    q.phy = p;
    switch (p) {
        case PhyType::Fhss:
            q.slot_time = SimTime::from_us(50);
            q.sifs = SimTime::from_us(28);
            q.cw_min = 15;
            q.cw_max = 1023;
            q.plcp_control = kPlcpFhss;
            q.plcp_data = kPlcpFhss;
            break;
        case PhyType::DsssLong:
            q.slot_time = SimTime::from_us(20);
            q.sifs = SimTime::from_us(10);
            q.cw_min = 31;
            q.cw_max = 1023;
            q.plcp_control = kPlcpDsssLong;
            q.plcp_data = kPlcpDsssLong;
            break;
        case PhyType::DsssShort:
            q.slot_time = SimTime::from_us(20);
            q.sifs = SimTime::from_us(10);
            q.cw_min = 31;
            q.cw_max = 1023;
            // A short-preamble station still sends its control frames with the long preamble a
            // long-preamble peer can decode; only the data preamble is short.
            q.plcp_control = kPlcpDsssLong;
            q.plcp_data = kPlcpDsssShort;
            break;
        case PhyType::InfraRed:
            q.slot_time = SimTime::from_us(8);
            q.sifs = SimTime::from_us(10);
            q.cw_min = 63;
            q.cw_max = 1023;
            q.plcp_control = kPlcpIr1Mbps;
            q.plcp_data = (data_rate_bps == 1'000'000.0) ? kPlcpIr1Mbps : kPlcpIr2Mbps;
            break;
        case PhyType::Ofdm11a:
            q.slot_time = SimTime::from_us(9);
            q.sifs = SimTime::from_us(16);
            q.cw_min = 15;
            q.cw_max = 1023;
            q.plcp_control = kPlcpOfdm;
            q.plcp_data = kPlcpOfdm;
            q.min_mandatory_rate_bps = kOfdmMinMandatoryRate;
            q.channel_bandwidth_hz = kOfdmChannelBandwidthHz;
            q.channel_spacing_hz = kOfdmChannelSpacingHz;
            q.first_channel_min_freq_hz = kOfdmFirstChannelMinFreqHz;
            q.channel_count = kOfdmChannelCount;
            break;
        case PhyType::ErpOfdm11g:
            q.slot_time = SimTime::from_us(9);
            q.sifs = SimTime::from_us(10);
            q.cw_min = 15;
            q.cw_max = 1023;
            // 802.11g keeps the 2.4 GHz channel plan and the DSSS preamble for the rates it
            // shares with 802.11b; the OFDM rates add the 6 us signal extension instead.
            q.plcp_control = kPlcpDsssLong;
            q.plcp_data = kPlcpOfdm;
            q.signal_extension = kSignalExtension11g;
            break;
    }
    return q;
}

SimTime eifs(const PhyParams& p) {
    return p.difs() + p.sifs + frame_tx_time(p, kAckBits, p.min_mandatory_rate_bps, true);
}

SimTime frame_tx_time(const PhyParams& p, std::uint64_t bits, double rate_bps, bool control) {
    if (!(rate_bps > 0.0)) return SimTime{};
    SimTime t = netmodel::stages::transmission_delay(bits, rate_bps);
    t = t + (control ? p.plcp_control : p.plcp_data);
    // MEASURED: the 802.11g signal extension applies above 5.5 Mbit/s but not at 11 Mbit/s,
    // because 11 Mbit/s is a DSSS rate the ERP station keeps.
    if (p.signal_extension.ps() != 0 && rate_bps > 5'500'000.0 && rate_bps != 11'000'000.0)
        t = t + p.signal_extension;
    return t;
}

double dsss_channel_min_freq_hz(int channel) {
    if (channel < 1 || channel > kDsssChannelCount) return 0.0;
    return kDsssFirstChannelMinFreqHz + static_cast<double>(channel - 1) * kDsssChannelSpacingHz;
}

int channels_for_no_overlap(const PhyParams& p) {
    if (!(p.channel_spacing_hz > 0.0)) return 1;
    return static_cast<int>(std::ceil(p.channel_bandwidth_hz / p.channel_spacing_hz));
}

}  // namespace netlab::wireless
