#pragma once
// Transceiver pipeline: the per-transmission record (TransmissionData), stage function objects,
// the three standard pipelines and their default stages. See sim/docs/netmodel.md.
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netmodel/common.hpp"
#include "netlab/netmodel/geometry.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::netmodel {

enum class LinkKind : std::uint8_t { PointToPoint = 0, Bus, Radio };
enum class MatchStatus : std::uint8_t { Valid = 0, Noise, Ignore };

std::string_view to_string(LinkKind k);
std::string_view to_string(MatchStatus s);

inline constexpr std::int64_t kNoSpreadingCode = -1;

// ---- attributes -------------------------------------------------------------------------------

struct TxChannelAttrs {
    double data_rate_bps = 0.0;  // 0 => use the link's data rate (ptp / bus)
    std::vector<std::string> packet_formats;  // empty => any format accepted
    // radio only
    double bandwidth_hz = 0.0;
    double min_frequency_hz = 0.0;
    std::int64_t spreading_code = kNoSpreadingCode;
    double power_w = 0.0;
    std::string modulation = "bpsk";  // curve name; the kernel's built-in default is bpsk
    bool operator==(const TxChannelAttrs&) const = default;
};

struct RxChannelAttrs {
    double data_rate_bps = 0.0;
    std::vector<std::string> packet_formats;
    double ecc_threshold = 0.0;  // highest tolerated fraction of bit errors
    // radio only
    double bandwidth_hz = 0.0;
    double min_frequency_hz = 0.0;
    std::int64_t spreading_code = kNoSpreadingCode;
    double processing_gain_db = 0.0;
    std::string modulation = "bpsk";  // must name a curve of the network's ModulationTable (checked at attach)
    double noise_figure = 1.0;        // linear ratio, >= 1 (1 = ideal receiver: thermal floor only)
    bool operator==(const RxChannelAttrs&) const = default;
};

struct LinkAttrs {
    double data_rate_bps = 0.0;        // 0 => channels decide
    bool distance_based = false;       // ptp: delay = distance / propagation_speed
    SimTime delay;                     // ptp fixed propagation delay
    double bus_delay_s_per_m = 0.0;    // bus: propagation delay per metre of tap distance
    double ber = 0.0;                  // bit error probability
    double propagation_speed_mps = kSpeedOfLight;
    std::vector<std::string> packet_formats;  // empty => any
    bool operator==(const LinkAttrs&) const = default;
};

// ---- the per-transmission record ------------------------------------------------------------

struct ChannelRef {
    NodeIndex node = kNone;
    ModuleIndex module = kNone;
    std::uint32_t channel = 0;
    constexpr auto operator<=>(const ChannelRef&) const = default;
};

struct TransmissionData {
    LinkKind kind = LinkKind::PointToPoint;
    LinkIndex link = kNone;  // ptp / bus link
    ChannelRef tx;
    ChannelRef rx;
    std::uint64_t size_bits = 0;

    SimTime start_tx, end_tx, start_rx, end_rx;
    SimTime tx_delay, prop_delay;

    // Attribute views for the stages (valid during a stage call).
    const LinkAttrs* link_attrs = nullptr;
    const TxChannelAttrs* tx_attrs = nullptr;
    const RxChannelAttrs* rx_attrs = nullptr;
    Position tx_pos, rx_pos;          // at start_tx
    Position tx_pos_end, rx_pos_end;  // at end_tx (radio)

    double distance_m = 0.0;  // bus: tap-to-tap distance; radio: distance at start_tx
    bool closure = true;
    int num_colls = 0;
    std::int64_t num_errors = 0;
    bool accept = false;
    bool node_failed = false;

    // radio
    MatchStatus match = MatchStatus::Valid;
    double end_distance_m = 0.0;
    SimTime end_prop_delay;
    double tx_gain_db = 0.0;
    double rx_gain_db = 0.0;
    double rcvd_power_w = 0.0;
    double bkg_noise_w = 0.0;
    double noise_accum_w = 0.0;
    double snr_db = 0.0;
    double ber = 0.0;
    double actual_ber = 0.0;      // num_errors / size at the end
    std::uint64_t segment_bits = 0;  // bits covered by the current error-stage call (radio)
};

// ---- modulation curves ------------------------------------------------------------------------

// BER as a function of SNR (dB). Points sorted by snr; log-linear interpolation inside, clamped
// outside (BER of the first point below, of the last point above).
class ModulationCurve {
public:
    ModulationCurve() = default;
    static std::expected<ModulationCurve, std::string> from_points(std::vector<std::pair<double, double>> pts);
    // Textbook curves sampled on a grid: bpsk, qpsk, dpsk, fsk, msk, qam16, qam64.
    static std::optional<ModulationCurve> theoretical(std::string_view name);
    double ber(double snr_db) const;
    const std::vector<std::pair<double, double>>& points() const { return pts_; }

private:
    std::vector<std::pair<double, double>> pts_;
};

class ModulationTable {
public:
    static ModulationTable standard();  // all theoretical curves
    void add(std::string name, ModulationCurve c) { curves_[std::move(name)] = std::move(c); }
    const ModulationCurve* find(std::string_view name) const;

private:
    std::map<std::string, ModulationCurve, std::less<>> curves_;
};

// ---- stages ------------------------------------------------------------------------------------

struct StageContext {
    SimTime now;
    rng::Rng* rng = nullptr;                      // receiver-channel stream (error stages)
    const packet::Packet* packet = nullptr;
    const ModulationTable* modulations = nullptr;
};

using Stage = std::function<void(TransmissionData&, const StageContext&)>;
using CollisionStage = std::function<void(TransmissionData& previous, TransmissionData& arriving, const StageContext&)>;
// Chooses the candidate receiver channels of a radio transmitter channel out of all radio
// receiver channels of the network (sorted by ChannelRef).
using RxGroupStage = std::function<std::vector<ChannelRef>(const ChannelRef& tx, std::span<const ChannelRef> all_radio_rx)>;

struct PtpPipeline {
    Stage txdel, propdel, error, ecc;
};
struct BusPipeline {
    Stage txdel, closure, propdel;
    CollisionStage coll;
    Stage error, ecc;
};
struct RadioPipeline {
    RxGroupStage rxgroup;
    Stage txdel, closure, chanmatch, tagain, propdel, ragain, power, bkgnoise, inoise, snr, ber, error, ecc;
};

struct RadioDefaults {
    bool include_same_node = true;  // rxgroup: receivers of the transmitting node are candidates
    double max_range_m = std::numeric_limits<double>::infinity();  // closure
    bool earth_line_of_sight = false;  // closure: spherical-Earth horizon test when both altitudes > 0
};

PtpPipeline default_ptp_pipeline();
BusPipeline default_bus_pipeline();
RadioPipeline default_radio_pipeline(const RadioDefaults& d = {});

namespace stages {
// size / rate in picoseconds; exact 128-bit integer arithmetic (round half up) for integral rates.
SimTime transmission_delay(std::uint64_t size_bits, double rate_bps);
// Binomial number of bit errors (0 for ber <= 0, all bits for ber >= 1).
std::int64_t sample_bit_errors(rng::Rng& r, std::uint64_t bits, double ber);
// Background noise in W: noise_figure * k_B * 290 K * B (thermal floor k T0 B scaled by the
// receiver's noise figure, i.e. (NF - 1) T0 of receiver noise plus T0 of background) + 1e-26 W/Hz * B ambient.
double background_noise_w(double noise_figure, double bandwidth_hz);
// Fraction of [tx_min, tx_min+tx_bw) lying inside [rx_min, rx_min+rx_bw); 1 when tx_bw == 0 and inside.
double band_overlap(double tx_min, double tx_bw, double rx_min, double rx_bw);
// Free-space received power (Friis) with isotropic gains expressed in dB.
double friis_power_w(double tx_power_w, double tx_gain_db, double rx_gain_db, double frequency_hz, double distance_m);

Stage ptp_txdel();
Stage ptp_propdel();
Stage ptp_error();
Stage ptp_ecc();
Stage bus_txdel();
Stage bus_closure();
Stage bus_propdel();
CollisionStage bus_coll();
Stage bus_error();
Stage bus_ecc();
RxGroupStage radio_rxgroup(bool include_same_node);
Stage radio_txdel();
Stage radio_closure(double max_range_m, bool earth_line_of_sight);
Stage radio_chanmatch();
Stage radio_tagain();
Stage radio_propdel();
Stage radio_ragain();
Stage radio_power();
Stage radio_bkgnoise();
Stage radio_inoise();
Stage radio_snr();
Stage radio_ber();
Stage radio_error();
Stage radio_ecc();
}  // namespace stages

}  // namespace netlab::netmodel
