#pragma once
// IEEE 802.11 physical-layer and DCF constants, and the 802.11b/g channel plan.
//
// Every number here was measured from the reference installation's own headers and process
// model (see sim/docs/wireless.md section 9, which names the file each fact came from) or is
// taken from IEEE 802.11-1999 / 802.11b-1999 / 802.11g-2003. Nothing is invented.
#include <cstdint>
#include <string_view>

#include "netlab/core/time.hpp"

namespace netlab::wireless {

// ---- MAC frame and PLCP sizes (bits) ---------------------------------------------------------
// MEASURED: the reference's WLAN support header declares these in bits.
inline constexpr std::uint64_t kAckBits = 112;
inline constexpr std::uint64_t kCtsBits = 112;
inline constexpr std::uint64_t kRtsBits = 160;
inline constexpr std::uint64_t kMpduHeaderBits = 224;      // 28 octets: the non-QoS MAC header
inline constexpr std::uint64_t kQosMpduHeaderBits = 240;   // 30 octets (unused: no 802.11e here)
inline constexpr std::uint64_t kMaxMsduBits = 18432;       // 2304 octets
inline constexpr std::uint64_t kServiceAndTailBits = 22;   // OFDM SERVICE + TAIL
// The PLCP preamble/header is carried as a packet field of this many bits, because 57 bits at
// 1 Mbit/s is exactly the 57 us infra-red preamble; every other technology adds the difference
// between its own preamble *time* expressed in bits at the frame's data rate and this field as
// bulk size. MEASURED: the field's declared default and the documented 11 * 192 - 57 = 2055
// example in the reference's data-frame format.
inline constexpr std::uint64_t kPlcpOverheadBits = 57;

// Sequence control.
inline constexpr unsigned kSeqNumBits = 12;
inline constexpr unsigned kFragNumBits = 4;
inline constexpr std::uint32_t kFragNumMask = 0x000Fu;
inline constexpr std::uint32_t kSeqNumWrap = 4096;

// ---- beacon body component sizes (bits) ------------------------------------------------------
inline constexpr std::uint64_t kBeaconDsParamSetBits = 24;
inline constexpr std::uint64_t kBeaconFhParamSetBits = 56;
inline constexpr std::uint64_t kBeaconCfParamSetBits = 64;
inline constexpr std::uint64_t kBeaconSupportedRatesBits = 8;
inline constexpr std::uint64_t kBeaconExtendedRatesBits = 16;
inline constexpr std::uint64_t kBeaconErpInfoBits = 24;

// ---- physical-layer technologies -------------------------------------------------------------
enum class PhyType : std::uint8_t {
    Fhss = 0,       // 802.11 frequency hopping
    DsssLong,       // 802.11b direct sequence, long PLCP preamble
    DsssShort,      // 802.11b direct sequence, short PLCP preamble
    InfraRed,       // 802.11 infra-red
    Ofdm11a,        // 802.11a OFDM (constants carried; no 11a MAC behaviour here)
    ErpOfdm11g,     // 802.11g extended-rate PHY
};
std::string_view to_string(PhyType p);

// Everything the DCF needs from the PHY. MEASURED per technology from the reference's MAC
// process model; `difs`, `pifs` and `eifs` are *derived* there, not stored, so they are derived
// here by the same formulas (sim/docs/wireless.md section 4.2).
struct PhyParams {
    PhyType phy = PhyType::DsssLong;
    SimTime slot_time;
    SimTime sifs;
    int cw_min = 31;
    int cw_max = 1023;
    SimTime plcp_control;        // preamble + header time for control frames
    SimTime plcp_data;           // preamble + header time for data frames
    double min_mandatory_rate_bps = 1'000'000.0;
    double channel_bandwidth_hz = 22'000'000.0;
    double channel_spacing_hz = 5'000'000.0;
    double first_channel_min_freq_hz = 2'401'000'000.0;
    int channel_count = 11;
    SimTime signal_extension;    // 802.11g only: 6 us above 5.5 Mbit/s and not at 11 Mbit/s

    SimTime difs() const { return sifs + SimTime::from_ps(slot_time.ps() * 2); }
    SimTime pifs() const { return sifs + slot_time; }
};

// MEASURED PLCP preamble + header durations.
inline constexpr SimTime kPlcpFhss = SimTime::from_ps(128'000'000);         // 128 us
inline constexpr SimTime kPlcpDsssLong = SimTime::from_ps(192'000'000);     // 192 us
inline constexpr SimTime kPlcpDsssShort = SimTime::from_ps(96'000'000);     //  96 us
inline constexpr SimTime kPlcpIr1Mbps = SimTime::from_ps(57'000'000);       //  57 us
inline constexpr SimTime kPlcpIr2Mbps = SimTime::from_ps(45'000'000);       //  45 us
inline constexpr SimTime kPlcpOfdm = SimTime::from_ps(20'000'000);          //  20 us
inline constexpr SimTime kSignalExtension11g = SimTime::from_ps(6'000'000); //   6 us

// The parameter set of a technology at a given data rate (the data rate only matters for the
// infra-red PLCP overhead and for the 802.11g signal extension).
PhyParams phy_params(PhyType p, double data_rate_bps = 1'000'000.0);

// EIFS = DIFS + SIFS + TXTIME(ACK at the technology's lowest mandatory rate).
// MEASURED: the reference derives it with exactly that expression.
SimTime eifs(const PhyParams& p);

// Transmission time of `bits` payload bits at `rate_bps` on this PHY, PLCP preamble/header and
// the 802.11g signal extension included. `control` selects the control-frame preamble.
SimTime frame_tx_time(const PhyParams& p, std::uint64_t bits, double rate_bps, bool control);

// ---- 802.11b/g channel plan ------------------------------------------------------------------
// MEASURED: 22 MHz channel bandwidth, 5 MHz spacing, 11 channels, channel 1 starting at
// 2401 MHz and channel 11 ending at 2473 MHz.
inline constexpr double kDsssChannelBandwidthHz = 22'000'000.0;
inline constexpr double kDsssChannelSpacingHz = 5'000'000.0;
inline constexpr double kDsssFirstChannelMinFreqHz = 2'401'000'000.0;
inline constexpr double kDsssLastChannelMaxFreqHz = 2'473'000'000.0;
inline constexpr int kDsssChannelCount = 11;
inline constexpr double kDsssChipRate = 11'000'000.0;
inline constexpr double kDsssMinMandatoryRate = 1'000'000.0;

inline constexpr double kOfdmChannelBandwidthHz = 20'000'000.0;
inline constexpr double kOfdmChannelSpacingHz = 20'000'000.0;
inline constexpr double kOfdmFirstChannelMinFreqHz = 5'170'000'000.0;
inline constexpr int kOfdmChannelCount = 12;
inline constexpr double kOfdmMinMandatoryRate = 6'000'000.0;

// Lowest frequency of 802.11b channel `n` (1..11). Returns 0 for an out-of-range channel.
double dsss_channel_min_freq_hz(int channel);
// Channel-number step between two non-overlapping channels: ceil(bandwidth / spacing), i.e. 5
// for 802.11b. MEASURED: the reference computes it with exactly that expression.
int channels_for_no_overlap(const PhyParams& p);

// ---- DCF defaults ----------------------------------------------------------------------------
// The attribute *names* are measured (see `attr` below); these values are the defaults of the
// standard, which is what the reference's station node model ships.
inline constexpr int kDefaultShortRetryLimit = 7;
inline constexpr int kDefaultLongRetryLimit = 4;
// MEASURED (from the reference MAC process model): both thresholds are attributes in OCTETS which the model multiplies
// by 8 to get bits, and -1 is the sentinel the model tests for - the value the GUI shows as
// "None". The RTS threshold is compared against the MSDU size plus the 224-bit MPDU header; the
// fragmentation threshold is compared against the MSDU size alone. Neither applies to a
// broadcast MSDU.
inline constexpr std::int64_t kThresholdNone = -1;
inline constexpr std::int64_t kDefaultRtsThresholdOctets = kThresholdNone;
inline constexpr std::int64_t kDefaultFragThresholdOctets = kThresholdNone;
// MEASURED: the reference refuses an MSDU that needs more than 16 fragments, because the
// sequence-control field's fragment number is 4 bits wide.
inline constexpr std::uint64_t kMaxFragmentsPerMsdu = 16;
inline constexpr double kDefaultRxPowerThresholdDbm = -95.0;
inline constexpr double kDefaultTransmitPowerW = 0.005;
inline constexpr SimTime kDefaultBeaconInterval = SimTime::from_ps(20'000'000'000);       // 20 ms
inline constexpr SimTime kDefaultMaxReceiveLifetime = SimTime::from_ps(500'000'000'000);  // 0.5 s

// Sentinels of the reference's attribute vocabulary.
inline constexpr std::int64_t kBssidNotUsed = -1;
inline constexpr std::int64_t kBssIdUnknown = -2;
inline constexpr std::int64_t kApUnconnected = -1;
inline constexpr std::int64_t kBroadcastAddr = -1;
inline constexpr std::int64_t kUnsetAddr = -2;

// The reference's "no backoff drawn yet" guard value.
inline constexpr double kBackoffSlotsUnset = -1.0;

// ---- statistic names -------------------------------------------------------------------------
// MEASURED, exactly as the reference registers them: local statistics under "Wireless Lan.",
// the seven global ones under "Wireless LAN." (the capitalisation really does differ).
namespace stat {
inline constexpr std::string_view kLoadBits = "Wireless Lan.Load (bits/sec)";
inline constexpr std::string_view kLoadPackets = "Wireless Lan.Load (packets/sec)";
inline constexpr std::string_view kThroughput = "Wireless Lan.Throughput (bits/sec)";
inline constexpr std::string_view kDelay = "Wireless Lan.Delay (sec)";
inline constexpr std::string_view kMediaAccessDelay = "Wireless Lan.Media Access Delay (sec)";
inline constexpr std::string_view kRetransmissionAttempts = "Wireless Lan.Retransmission Attempts (packets)";
inline constexpr std::string_view kBackoffSlots = "Wireless Lan.Backoff Slots (slots)";
inline constexpr std::string_view kQueueSize = "Wireless Lan.Queue Size (packets)";
inline constexpr std::string_view kDataTrafficSentBits = "Wireless Lan.Data Traffic Sent (bits/sec)";
inline constexpr std::string_view kDataTrafficSentPackets = "Wireless Lan.Data Traffic Sent (packets/sec)";
inline constexpr std::string_view kDataTrafficRcvdBits = "Wireless Lan.Data Traffic Rcvd (bits/sec)";
inline constexpr std::string_view kDataTrafficRcvdPackets = "Wireless Lan.Data Traffic Rcvd (packets/sec)";
inline constexpr std::string_view kControlTrafficSentBits = "Wireless Lan.Control Traffic Sent (bits/sec)";
inline constexpr std::string_view kControlTrafficSentPackets = "Wireless Lan.Control Traffic Sent (packets/sec)";
inline constexpr std::string_view kControlTrafficRcvdBits = "Wireless Lan.Control Traffic Rcvd (bits/sec)";
inline constexpr std::string_view kControlTrafficRcvdPackets = "Wireless Lan.Control Traffic Rcvd (packets/sec)";
inline constexpr std::string_view kMgmtTrafficSentBits = "Wireless Lan.Management Traffic Sent (bits/sec)";
inline constexpr std::string_view kMgmtTrafficSentPackets = "Wireless Lan.Management Traffic Sent (packets/sec)";
inline constexpr std::string_view kMgmtTrafficRcvdBits = "Wireless Lan.Management Traffic Rcvd (bits/sec)";
inline constexpr std::string_view kMgmtTrafficRcvdPackets = "Wireless Lan.Management Traffic Rcvd (packets/sec)";
inline constexpr std::string_view kDroppedRetryBits = "Wireless Lan.Data Dropped (Retry Threshold Exceeded) (bits/sec)";
inline constexpr std::string_view kDroppedRetryPackets = "Wireless Lan.Data Dropped (Retry Threshold Exceeded) (packets/sec)";
inline constexpr std::string_view kDroppedOverflowBits = "Wireless Lan.Data Dropped (Buffer Overflow) (bits/sec)";
inline constexpr std::string_view kDroppedOverflowPackets = "Wireless Lan.Data Dropped (Buffer Overflow) (packets/sec)";
inline constexpr std::string_view kApConnectivity = "Wireless Lan.AP Connectivity";

inline constexpr std::string_view kGlobalThroughput = "Wireless LAN.Throughput (bits/sec)";
inline constexpr std::string_view kGlobalDelay = "Wireless LAN.Delay (sec)";
inline constexpr std::string_view kGlobalLoad = "Wireless LAN.Load (bits/sec)";
inline constexpr std::string_view kGlobalMediaAccessDelay = "Wireless LAN.Media Access Delay (sec)";
inline constexpr std::string_view kGlobalRetransmissionAttempts = "Wireless LAN.Retransmission Attempts (packets)";
inline constexpr std::string_view kGlobalDroppedRetryBits = "Wireless LAN.Data Dropped (Retry Threshold Exceeded) (bits/sec)";
inline constexpr std::string_view kGlobalDroppedOverflowBits = "Wireless LAN.Data Dropped (Buffer Overflow) (bits/sec)";

// The radio transceiver statistics. netmodel already fixed these names for its own radio
// pipeline; this module's transmitter and receiver register the same ones, so a MAC written
// against either medium reads the same statistic wire.
inline constexpr std::string_view kRadioTxBusy = "radio transmitter.busy";
inline constexpr std::string_view kRadioRxPower = "radio receiver.received power (W)";
inline constexpr std::string_view kRadioRxBusy = "radio receiver.busy";
inline constexpr std::string_view kRadioRxSnr = "radio receiver.signal/noise ratio (dB)";
}  // namespace stat

// ---- attribute names -------------------------------------------------------------------------
// MEASURED: every one of these is read by the reference's MAC process model under exactly this
// spelling, "Rts Threshold" included.
namespace attr {
inline constexpr std::string_view kParameters = "Wireless LAN Parameters";
inline constexpr std::string_view kAddress = "Address";
inline constexpr std::string_view kBssIdentifier = "BSS Identifier";
inline constexpr std::string_view kAccessPointFunctionality = "Access Point Functionality";
inline constexpr std::string_view kPhysicalCharacteristics = "Physical Characteristics";
inline constexpr std::string_view kDataRate = "Data Rate";
inline constexpr std::string_view kChannelSettings = "Channel Settings";
inline constexpr std::string_view kBandwidth = "Bandwidth";
inline constexpr std::string_view kMinFrequency = "Min Frequency";
inline constexpr std::string_view kChannel = "channel";
inline constexpr std::string_view kTransmitPower = "Transmit Power";
inline constexpr std::string_view kRxPowerThreshold = "Packet Reception-Power Threshold";
inline constexpr std::string_view kRtsThreshold = "Rts Threshold";
inline constexpr std::string_view kFragThreshold = "Fragmentation Threshold";
inline constexpr std::string_view kShortRetryLimit = "Short Retry Limit";
inline constexpr std::string_view kLongRetryLimit = "Long Retry Limit";
inline constexpr std::string_view kMaxReceiveLifetime = "Max Receive Lifetime";
inline constexpr std::string_view kBufferSize = "Buffer Size";
inline constexpr std::string_view kApBeaconInterval = "AP Beacon Interval";
inline constexpr std::string_view kLargePacketProcessing = "Large Packet Processing";
inline constexpr std::string_view kCtsToSelfOption = "CTS-to-self Option";
inline constexpr std::string_view kRoamingCapability = "Roaming Capability";
}  // namespace attr

}  // namespace netlab::wireless
