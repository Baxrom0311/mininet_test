#pragma once
// Transceiver pipeline API: per-transmission records (our equivalent of the reserved transmission
// data attributes), stage function types, pipeline structs and the default stages.
// Behaviour spec: sim/docs/netmodel.md sections 3-5.
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/netmodel/geometry.hpp"
#include "netlab/rng/generator.hpp"

namespace netlab::netmodel {

using NodeId = std::uint32_t;
using ModuleIndex = std::uint32_t;
using ChannelIndex = std::uint32_t;
using LinkId = std::uint32_t;

// Transmission delay = round_to_ps(bits / rate). rate <= 0 yields 0.
SimTime transmission_delay(std::uint64_t bits, double rate_bps) noexcept;

// Binomial bit-error sampling shared by the error stages: 0 if ber==0 or bits==0, bits if ber>=1.
std::int64_t sample_bit_errors(rng::Rng& r, std::uint64_t bits, double ber) noexcept;

// ---- point-to-point -------------------------------------------------------------------------
struct PtpRecord {
    // kernel-provided
    NodeId tx_node = 0, rx_node = 0;
    ModuleIndex tx_module = 0, rx_module = 0;
    ChannelIndex channel = 0;
    LinkId link = 0;
    std::uint64_t packet_id = 0;
    std::uint64_t size_bits = 0;
    SimTime start_tx, end_tx, start_rx, end_rx;
    bool node_failed = false;  // receiving node disabled during reception
    // attributes (copied for the stages)
    double tx_data_rate = 1024.0;
    SimTime link_delay;            // resolved link "delay" (distance based already applied)
    double ber = 0.0;
    double ecc_threshold = 0.0;
    // stage outputs
    SimTime tx_delay;      // stage 0
    SimTime prop_delay;    // stage 1
    std::int64_t num_errors = 0;  // stage 2
    bool accept = true;           // stage 3
};

using PtpStage = std::function<void(PtpRecord&)>;
using PtpErrorStage = std::function<void(PtpRecord&, rng::Rng&)>;

struct PtpPipeline {
    PtpStage txdel;        // NONE: tx_delay = 0
    PtpStage propdel;      // NONE: prop_delay = 0
    PtpErrorStage error;   // NONE: num_errors = 0
    PtpStage ecc;          // NONE: accept = true
};
PtpPipeline default_ptp_pipeline();

// ---- bus ------------------------------------------------------------------------------------
struct BusRecord {
    NodeId tx_node = 0, rx_node = 0;
    ModuleIndex tx_module = 0, rx_module = 0;
    ChannelIndex channel = 0;
    LinkId link = 0;
    std::uint64_t packet_id = 0;
    std::uint64_t size_bits = 0;
    double distance_m = 0.0;  // between the two taps
    SimTime start_tx, end_tx, start_rx, end_rx;
    bool node_failed = false;
    double tx_data_rate = 1024.0;
    double unit_delay_s_per_m = 0.0;  // bus "delay"
    double ber = 0.0;
    double ecc_threshold = 0.0;
    // outputs
    SimTime tx_delay;             // 0
    bool closure = true;          // 1
    SimTime prop_delay;           // 2
    std::int64_t num_colls = 0;   // 3
    std::int64_t num_errors = 0;  // 4
    bool accept = true;           // 5
};

using BusStage = std::function<void(BusRecord&)>;
using BusCollStage = std::function<void(BusRecord& earlier, BusRecord& later, SimTime now)>;
using BusErrorStage = std::function<void(BusRecord&, rng::Rng&)>;

struct BusPipeline {
    BusStage txdel;
    BusStage closure;
    BusStage propdel;
    BusCollStage coll;
    BusErrorStage error;
    BusStage ecc;
};
BusPipeline default_bus_pipeline();

// ---- radio ----------------------------------------------------------------------------------
enum class MatchStatus : std::uint8_t { Valid = 0, Noise = 1, Ignore = 2 };

// One sampled BER-vs-Eb/N0 curve. ber[i] is the BER at ebno_min_db + i * spacing_db.
struct ModulationTable {
    std::string name;
    double ebno_min_db = -10.0;
    double spacing_db = 0.38;
    std::vector<double> ber;
    // Clamps to the table range, then interpolates linearly. Empty table -> 0.
    double lookup(double ebno_db) const noexcept;
};

// Built-in curves generated from AWGN closed forms: bpsk, qpsk, dpsk, fsk2, fsk2_ncoh, msk, psk8,
// qam16, qam64 (-10 dB, 0.38 dB spacing, 100 points: the reference grid). Iteration order is name
// order (deterministic).
class ModulationRegistry {
public:
    static ModulationRegistry builtin();
    void add(ModulationTable t);
    const ModulationTable* find(std::string_view name) const noexcept;
    std::vector<std::string> names() const;

private:
    std::map<std::string, ModulationTable, std::less<>> tables_;
};

struct RadioChannelAttrs {
    double data_rate_bps = 1024.0;
    double bandwidth_hz = 10'000.0;      // attribute "bandwidth" is given in kHz
    double min_frequency_hz = 30.0e6;    // attribute "min frequency" is given in MHz
    double power_w = 100.0;              // transmitter only
    std::optional<double> spreading_code;
    std::optional<double> processing_gain_db;  // receiver only; disabled = 10 log10(bw / rate)
    std::string modulation = "bpsk";
    double noise_figure = 1.0;           // receiver only
    double ecc_threshold = 0.0;          // receiver only
};

struct RadioRecord {
    // kernel-provided identities and times
    NodeId tx_node = 0, rx_node = 0;
    ModuleIndex tx_module = 0, rx_module = 0;
    ChannelIndex tx_channel = 0, rx_channel = 0;
    std::uint64_t packet_id = 0;
    std::uint64_t size_bits = 0;
    SimTime start_tx, end_tx, start_rx, end_rx;
    bool node_failed = false;
    // geometry (metres)
    Position tx_pos_start, tx_pos_end, rx_pos_start, rx_pos_end;
    double start_dist = 0.0, end_dist = 0.0;
    // channel attributes
    RadioChannelAttrs tx, rx;
    const ModulationTable* tx_table = nullptr;
    const ModulationTable* rx_table = nullptr;
    double processing_gain_db = 0.0;  // resolved (rx.processing_gain_db or bw/rate)
    // stage outputs
    SimTime tx_delay;                    // 1
    bool closure = true;                 // 2
    MatchStatus match = MatchStatus::Valid;  // 3
    double tx_gain_db = 0.0;             // 4
    SimTime start_propdel, end_propdel;  // 5
    double rx_gain_db = 0.0;             // 6
    double rcvd_power_w = 0.0;           // 7
    std::int64_t num_colls = 0;          // 8
    double noise_accum_w = 0.0;          // 8 (and kernel subtraction)
    double bkgnoise_w = 0.0;             // 9
    double snr_db = 0.0;                 // 10
    SimTime snr_calc_time;               // 10
    double ber = 0.0;                    // 11
    std::int64_t num_errors = 0;         // 12
    double actual_ber = 0.0;             // 12
    bool accept = true;                  // 13
};

// Per receiver channel state visible to the power/ecc stages.
struct RadioRxState {
    bool signal_lock = false;
};

using RxGroupStage = std::function<bool(const RadioChannelAttrs& tx, NodeId tx_node, const RadioChannelAttrs& rx,
                                        NodeId rx_node)>;
using RadioStage = std::function<void(RadioRecord&)>;
using RadioRxStateStage = std::function<void(RadioRecord&, RadioRxState&)>;
using RadioInoiseStage = std::function<void(RadioRecord& earlier, RadioRecord& later, SimTime now)>;
using RadioTimeStage = std::function<void(RadioRecord&, SimTime now)>;
using RadioErrorStage = std::function<void(RadioRecord&, rng::Rng&, SimTime now)>;

struct RadioTxPipeline {
    RxGroupStage rxgroup;   // NONE: empty receiver groups
    RadioStage txdel;       // NONE: 0 s
    RadioStage closure;     // NONE: true
    RadioStage chanmatch;   // NONE: valid
    RadioStage tagain;      // NONE: 0 dB
    RadioStage propdel;     // NONE: 0 s / 0 s
};
struct RadioRxPipeline {
    RadioStage ragain;          // NONE: 0 dB
    RadioRxStateStage power;    // NONE: P_tx * 10^(Gtx/10) * 10^(Grx/10)
    RadioInoiseStage inoise;    // NONE: no interference
    RadioStage bkgnoise;        // NONE: 0 W
    RadioTimeStage snr;         // NONE: 1000 dB
    RadioStage ber;             // NONE: 0
    RadioErrorStage error;      // NONE: 0 errors, actual_ber = ber
    RadioRxStateStage ecc;      // NONE: accept
};
RadioTxPipeline default_radio_tx_pipeline();
RadioRxPipeline default_radio_rx_pipeline();

// Individual default stages (usable when composing custom pipelines).
namespace stages {
void ptp_txdel(PtpRecord&);
void ptp_propdel(PtpRecord&);
void ptp_error(PtpRecord&, rng::Rng&);
void ptp_ecc(PtpRecord&);
void bus_txdel(BusRecord&);
void bus_closure(BusRecord&);
void bus_propdel(BusRecord&);
void bus_coll(BusRecord& earlier, BusRecord& later, SimTime now);
void bus_error(BusRecord&, rng::Rng&);
void bus_ecc(BusRecord&);
bool radio_rxgroup(const RadioChannelAttrs&, NodeId, const RadioChannelAttrs&, NodeId);
void radio_txdel(RadioRecord&);
void radio_closure(RadioRecord&);
void radio_chanmatch(RadioRecord&);
void radio_tagain(RadioRecord&);
void radio_propdel(RadioRecord&);
void radio_ragain(RadioRecord&);
void radio_power(RadioRecord&, RadioRxState&);
void radio_inoise(RadioRecord& earlier, RadioRecord& later, SimTime now);
void radio_bkgnoise(RadioRecord&);
void radio_snr(RadioRecord&, SimTime now);
void radio_ber(RadioRecord&);
void radio_error(RadioRecord&, rng::Rng&, SimTime now);
void radio_ecc(RadioRecord&, RadioRxState&);
// Free-space path loss factor lambda^2 / (16 pi^2 d^2) at centre frequency f (Hz); 1 for d <= 0.
double free_space_path_loss(double centre_freq_hz, double distance_m) noexcept;
}  // namespace stages

}  // namespace netlab::netmodel
