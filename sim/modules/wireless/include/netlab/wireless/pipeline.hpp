#pragma once
// The radio transceiver pipeline as an ordered sequence of *named, independently replaceable*
// stages, evaluated per (transmitter, receiver, channel) triple.
//
// The stage set, its order and the division of labour between the stages are the reference
// simulator's (MEASURED: the transmitter module of its WLAN station node model carries its
// pipeline stage models in the attribute order rxgroup, txdel, closure, chanmatch, tagain,
// propdel, and the receiver module in the order ragain, power, bkgnoise, inoise, snr, ber,
// error, ecc; see sim/docs/wireless.md section 9, fact 1 and fact 2). The *behaviour* of each
// stage is this module's own, written from the physics and from IEEE 802.11.
//
// The record passed between stages is netmodel::TransmissionData: netmodel owns the vocabulary
// of a radio transmission and its stage signature, this module owns the stage set the 802.11
// MAC runs on and the parts netmodel left open (antenna patterns, a receiver-group selection
// with distance and pathloss thresholds, a reception power threshold).
//
// Contracts of the individual stages are in sim/docs/wireless.md section 3. The invariant every
// stage must keep: a stage reads only the fields the stages before it wrote, writes only its
// own, and is a pure function of them plus the StageContext. No stage may read wall-clock time,
// iterate an unordered container, or hold state across transmissions.
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netmodel/geometry.hpp"
#include "netlab/netmodel/pipeline.hpp"
#include "netlab/wireless/antenna.hpp"

namespace netlab::wireless {

using netmodel::ChannelRef;
using netmodel::MatchStatus;
using netmodel::ModulationCurve;
using netmodel::ModulationTable;
using netmodel::RxChannelAttrs;
using netmodel::Stage;
using netmodel::StageContext;
using netmodel::TransmissionData;
using netmodel::TxChannelAttrs;

// ---- stage identity --------------------------------------------------------------------------

// The fourteen stages in evaluation order. `RxGroup` has a different signature from the other
// thirteen (it answers with a set of receivers rather than updating one record), which is why it
// is held separately in RadioPipeline.
enum class StageId : std::uint8_t {
    RxGroup = 0,
    TxDel,
    Closure,
    ChanMatch,
    TaGain,
    PropDel,
    RaGain,
    Power,
    BkgNoise,
    INoise,
    Snr,
    Ber,
    Error,
    Ecc,
};
inline constexpr std::size_t kStageCount = 14;

// The reference's own stage-model attribute names, which are also the names `replace` accepts.
std::string_view stage_name(StageId s);
std::optional<StageId> stage_from_name(std::string_view name);
// True for the six stages the reference configures on the transmitter module.
bool stage_is_transmitter_side(StageId s);
// Position in the evaluation order, 0..13.
constexpr std::size_t stage_order(StageId s) { return static_cast<std::size_t>(s); }

// ---- per-module antenna mounting -------------------------------------------------------------

struct ModuleRef {
    netmodel::NodeIndex node = netmodel::kNone;
    netmodel::ModuleIndex module = netmodel::kNone;
    constexpr auto operator<=>(const ModuleRef&) const = default;
};
inline ModuleRef module_of(const ChannelRef& c) { return ModuleRef{c.node, c.module}; }

struct AntennaMount {
    AntennaPattern pattern = AntennaPattern::isotropic();
    AntennaOrientation orientation{};
};

// Antennas by module. A module with no entry is isotropic at 0 dB, which is what every 802.11
// station in this module gets unless a scenario says otherwise. Ordered map: the gain stages
// must never depend on insertion or hash order.
class AntennaRegistry {
public:
    void set(ModuleRef m, AntennaMount a) { mounts_[m] = std::move(a); }
    const AntennaMount* find(ModuleRef m) const;
    std::size_t size() const { return mounts_.size(); }

private:
    std::map<ModuleRef, AntennaMount> mounts_;
};

// ---- receiver-group selection ----------------------------------------------------------------

// MEASURED (fact 3): the reference's receiver-group configuration offers a distance threshold, a
// pathloss threshold, a choice of requiring both or either, and an explicit include/exclude for
// the receivers of the transmitting node, whose shipped default is "Consider" (include).
enum class GroupMatch : std::uint8_t { DistanceAndPathloss = 0, DistanceOrPathloss };

struct RxGroupCriteria {
    bool include_same_node = true;
    // Infinity disables the distance test; the pathloss test is disabled by a non-finite value.
    double max_distance_m = std::numeric_limits<double>::infinity();
    double max_pathloss_db = std::numeric_limits<double>::infinity();
    GroupMatch match = GroupMatch::DistanceAndPathloss;
    // Frequency at which the pathloss threshold is evaluated, in Hz. 0 means "take it from the
    // transmitter channel's band centre".
    double pathloss_frequency_hz = 0.0;
    bool operator==(const RxGroupCriteria&) const = default;
};

// What a receiver-group stage is handed: the transmitter channel, its attributes, the positions
// of everything at the evaluation time, and every radio receiver channel of the network sorted
// by ChannelRef.
struct RxGroupQuery {
    ChannelRef tx;
    const TxChannelAttrs* tx_attrs = nullptr;
    Position tx_pos;
    SimTime now;
    std::span<const ChannelRef> all_rx;
    // Position of a receiver channel's node at `now`.
    std::function<Position(const ChannelRef&)> position_of;
    // Attributes of a receiver channel.
    std::function<const RxChannelAttrs*(const ChannelRef&)> attrs_of;
};

// Answers with the candidate receiver channels, sorted by ChannelRef (the order the medium then
// evaluates them in, so it is part of the determinism contract).
using RxGroupStage = std::function<std::vector<ChannelRef>(const RxGroupQuery&)>;

// ---- the pipeline ----------------------------------------------------------------------------

struct PipelineDefaults {
    RxGroupCriteria group{};
    const AntennaRegistry* antennas = nullptr;
    // Receptions whose received power never reaches this are not accepted by `ecc`, whatever
    // their bit-error ratio. MEASURED (fact 7): the reference reads it from the MAC attribute
    // "Packet Reception-Power Threshold" in dBm, converts with 10^(dBm/10)/1000, and copies it
    // into the RECEIVER CHANNEL's own state, so it is per receiver rather than per network.
    // `rx_power_threshold_of` is that per-receiver lookup; this value is the fallback for a
    // receiver it does not know. WirelessShared installs a lookup over its radio registry, so a
    // station built by WlanBuilder gets the threshold of its own attribute.
    double rx_power_threshold_w = 0.0;
    std::function<double(const ChannelRef&)> rx_power_threshold_of;
    // Closure: a hard range beyond which two radios do not interact at all.
    double max_range_m = std::numeric_limits<double>::infinity();
    // Spherical-Earth horizon test when both altitudes are above 0.
    bool earth_line_of_sight = false;
};

// Thirteen Stage slots plus the receiver-group stage. Copyable, so a scenario can take the
// standard pipeline and replace one stage.
class RadioPipeline {
public:
    // The default stage set of this module.
    static RadioPipeline standard(const PipelineDefaults& d = {});

    // Replace one stage. Refuses StageId::RxGroup (use set_rxgroup), an empty stage, and an
    // unknown name.
    std::expected<void, std::string> replace(StageId s, Stage fn);
    std::expected<void, std::string> replace(std::string_view name, Stage fn);
    void set_rxgroup(RxGroupStage fn) { rxgroup_ = std::move(fn); }

    // A stage is always present in a pipeline built by `standard`; a default-constructed
    // RadioPipeline has none and `complete()` is false.
    const Stage& stage(StageId s) const;
    const RxGroupStage& rxgroup() const { return rxgroup_; }
    bool complete() const;

    // ---- the phases the medium drives --------------------------------------------------------
    // Each phase runs its stages strictly in StageId order. They are separate calls because the
    // reference evaluates them at different *times*: the transmitter-side chain when the
    // transmission starts, the receiver prologue when the first bit arrives, the segment chain
    // every time the interference set at the receiver changes, and `ecc` when the last bit
    // arrives.

    // txdel. Writes tx_delay (and the caller derives end_tx).
    void run_txdel(TransmissionData& td, const StageContext& c) const;
    // closure, chanmatch, tagain, propdel. Stops early when closure fails or the channel match
    // is Ignore, exactly as the reference's per-stage statistics imply (fact 2): only the
    // channels that pass closure reach chanmatch.
    void run_tx_side(TransmissionData& td, const StageContext& c) const;
    // ragain, power, bkgnoise: once per reception, when its first bit arrives.
    void run_rx_prologue(TransmissionData& td, const StageContext& c) const;
    // inoise, snr, ber, error: once per segment. `segment_bits` must already hold the bits this
    // segment covers.
    void run_segment(TransmissionData& td, const StageContext& c) const;
    // ecc: once, when the last bit arrives.
    void run_ecc(TransmissionData& td, const StageContext& c) const;

private:
    std::vector<Stage> stages_{kStageCount};  // index 0 (RxGroup) unused
    RxGroupStage rxgroup_;
};

// ---- the default stage implementations -------------------------------------------------------
// Each is public so a test can exercise one stage in isolation and a scenario can keep twelve
// stages and swap the thirteenth.
namespace stages {

// Every radio receiver channel of the network, filtered by `crit`: same-node exclusion, a
// distance threshold and a free-space pathloss threshold combined with AND or OR. Sorted by
// ChannelRef.
RxGroupStage rxgroup(RxGroupCriteria crit);

// size / transmitter data rate, in exact picoseconds (netmodel's 128-bit integer arithmetic for
// integral rates). Writes tx_delay.
Stage txdel();

// closure == distance <= max_range, and when `earth_line_of_sight` and both altitudes are above
// zero, the spherical-Earth horizon test d <= sqrt(2 R h1) + sqrt(2 R h2).
Stage closure(double max_range_m, bool earth_line_of_sight);

// Ignore when the bands do not overlap at all; Valid when they overlap and the data rate,
// spreading code and modulation agree and the receiver accepts the packet's format; Noise when
// they overlap but something else does not match. Writes match.
//
// A receiver of the TRANSMITTING node is always Noise, never Valid: a half-duplex radio cannot
// decode while its own transmitter is driving the antenna. It still sees the power, which is
// what makes a station's own transmission show up in its carrier sense, and that is why the
// receiver group includes same-node receivers at all. [INFERRED, not measured: the reference's
// `wlan_chanmatch` is compiled into its kernel, so only the consequence could be observed -
// that its stations do not set their own NAV from their own frames. See wireless.md 8.]
Stage chanmatch();

// Gain of the transmitter's antenna towards the receiver's position at start_tx. 0 dB when the
// transmitter has no pattern or `antennas` is null. Writes tx_gain_db.
Stage tagain(const AntennaRegistry* antennas);

// distance / c at start_tx and at end_tx, so a moving pair gets both. Writes distance_m,
// end_distance_m, prop_delay, end_prop_delay.
Stage propdel();

// Gain of the receiver's antenna towards the transmitter's position at start_tx. Writes
// rx_gain_db.
Stage ragain(const AntennaRegistry* antennas);

// Friis free-space received power at the transmitter band's centre frequency, scaled by the
// fraction of the transmitter band that lies inside the receiver band. Writes rcvd_power_w.
Stage power();

// noise_figure * k_B * 290 K * B + 1e-26 W/Hz * B. Writes bkg_noise_w.
Stage bkgnoise();

// The medium fills noise_accum_w before calling the segment chain (it is the only party that
// knows the other receptions in progress); this stage is the documented hook that may rescale
// or floor it. The default leaves it untouched.
Stage inoise();

// 10 log10(rcvd_power / (bkg_noise + noise_accum)). Writes snr_db.
Stage snr();

// Modulation curve lookup at snr_db + the receiver's processing gain. Writes ber.
Stage ber();

// Binomial(segment_bits, ber) drawn from the receiver channel's own RNG stream, accumulated
// into num_errors; actual_ber is num_errors / size_bits.
Stage error();

// accept = match == Valid && !node_failed && received power >= the reception power threshold &&
// num_errors / size_bits <= the receiver's ecc threshold. The threshold is the receiver's own
// when `threshold_of` answers for it, and `rx_power_threshold_w` otherwise.
Stage ecc(double rx_power_threshold_w,
          std::function<double(const ChannelRef&)> threshold_of = {});

// ---- helpers the stages and the tests share --------------------------------------------------

// Free-space pathloss in dB at `distance_m` and `frequency_hz`: 20 log10(4 pi d / lambda).
// 0 dB at distance 0 (the Friis formula has no near field).
double free_space_pathloss_db(double distance_m, double frequency_hz);
// Centre frequency of a band given as (min frequency, bandwidth), both in Hz.
double band_centre_hz(double min_frequency_hz, double bandwidth_hz);
// The modulation table every wireless scenario starts from: netmodel's seven textbook curves.
// MEASURED (fact 4): the reference's WLAN station uses `dpsk` on both its transmitter and its
// receiver channel, not the kernel's `bpsk` default, so that is this module's default too.
inline constexpr std::string_view kDefaultModulation = "dpsk";
ModulationTable standard_modulations();

}  // namespace stages
}  // namespace netlab::wireless
