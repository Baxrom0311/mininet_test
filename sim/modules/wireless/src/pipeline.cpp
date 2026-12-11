#include "netlab/wireless/pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace netlab::wireless {
namespace {

struct NameRow {
    StageId id;
    std::string_view name;
    bool tx_side;
};

// The reference's own stage-model attribute names, in its own order (MEASURED, fact 1/fact 2).
constexpr NameRow kNames[kStageCount] = {
    {StageId::RxGroup, "rxgroup", true},   {StageId::TxDel, "txdel", true},
    {StageId::Closure, "closure", true},   {StageId::ChanMatch, "chanmatch", true},
    {StageId::TaGain, "tagain", true},     {StageId::PropDel, "propdel", true},
    {StageId::RaGain, "ragain", false},    {StageId::Power, "power", false},
    {StageId::BkgNoise, "bkgnoise", false},{StageId::INoise, "inoise", false},
    {StageId::Snr, "snr", false},          {StageId::Ber, "ber", false},
    {StageId::Error, "error", false},      {StageId::Ecc, "ecc", false},
};

const Stage& empty_stage() {
    static const Stage s{};
    return s;
}

}  // namespace

std::string_view stage_name(StageId s) { return kNames[static_cast<std::size_t>(s)].name; }

std::optional<StageId> stage_from_name(std::string_view name) {
    for (const auto& r : kNames)
        if (r.name == name) return r.id;
    return std::nullopt;
}

bool stage_is_transmitter_side(StageId s) { return kNames[static_cast<std::size_t>(s)].tx_side; }

const AntennaMount* AntennaRegistry::find(ModuleRef m) const {
    const auto it = mounts_.find(m);
    return it == mounts_.end() ? nullptr : &it->second;
}

// ---- RadioPipeline ---------------------------------------------------------------------------

RadioPipeline RadioPipeline::standard(const PipelineDefaults& d) {
    RadioPipeline p;
    p.rxgroup_ = stages::rxgroup(d.group);
    // The stages whose behaviour netmodel already implements and tests are taken from there
    // rather than written a second time; the four this module changes or adds are its own.
    p.stages_[stage_order(StageId::TxDel)] = netmodel::stages::radio_txdel();
    p.stages_[stage_order(StageId::Closure)] = stages::closure(d.max_range_m, d.earth_line_of_sight);
    p.stages_[stage_order(StageId::ChanMatch)] = stages::chanmatch();
    p.stages_[stage_order(StageId::TaGain)] = stages::tagain(d.antennas);
    p.stages_[stage_order(StageId::PropDel)] = netmodel::stages::radio_propdel();
    p.stages_[stage_order(StageId::RaGain)] = stages::ragain(d.antennas);
    p.stages_[stage_order(StageId::Power)] = netmodel::stages::radio_power();
    p.stages_[stage_order(StageId::BkgNoise)] = netmodel::stages::radio_bkgnoise();
    p.stages_[stage_order(StageId::INoise)] = stages::inoise();
    p.stages_[stage_order(StageId::Snr)] = netmodel::stages::radio_snr();
    p.stages_[stage_order(StageId::Ber)] = netmodel::stages::radio_ber();
    p.stages_[stage_order(StageId::Error)] = netmodel::stages::radio_error();
    p.stages_[stage_order(StageId::Ecc)] = stages::ecc(d.rx_power_threshold_w, d.rx_power_threshold_of);
    return p;
}

std::expected<void, std::string> RadioPipeline::replace(StageId s, Stage fn) {
    if (s == StageId::RxGroup)
        return std::unexpected("the rxgroup stage has its own signature: use set_rxgroup");
    if (!fn) return std::unexpected(std::string("stage ") + std::string(stage_name(s)) + " must not be empty");
    stages_[stage_order(s)] = std::move(fn);
    return {};
}

std::expected<void, std::string> RadioPipeline::replace(std::string_view name, Stage fn) {
    const auto id = stage_from_name(name);
    if (!id) return std::unexpected("unknown radio pipeline stage '" + std::string(name) + "'");
    return replace(*id, std::move(fn));
}

const Stage& RadioPipeline::stage(StageId s) const {
    if (s == StageId::RxGroup) return empty_stage();
    return stages_[stage_order(s)];
}

bool RadioPipeline::complete() const {
    if (!rxgroup_) return false;
    for (std::size_t i = 1; i < kStageCount; ++i)
        if (!stages_[i]) return false;
    return true;
}

void RadioPipeline::run_txdel(TransmissionData& td, const StageContext& c) const {
    if (const auto& s = stage(StageId::TxDel)) s(td, c);
}

void RadioPipeline::run_tx_side(TransmissionData& td, const StageContext& c) const {
    if (const auto& s = stage(StageId::Closure)) s(td, c);
    if (!td.closure) return;
    if (const auto& s = stage(StageId::ChanMatch)) s(td, c);
    if (td.match == MatchStatus::Ignore) return;
    if (const auto& s = stage(StageId::TaGain)) s(td, c);
    if (const auto& s = stage(StageId::PropDel)) s(td, c);
}

void RadioPipeline::run_rx_prologue(TransmissionData& td, const StageContext& c) const {
    if (const auto& s = stage(StageId::RaGain)) s(td, c);
    if (const auto& s = stage(StageId::Power)) s(td, c);
    if (const auto& s = stage(StageId::BkgNoise)) s(td, c);
}

void RadioPipeline::run_segment(TransmissionData& td, const StageContext& c) const {
    if (const auto& s = stage(StageId::INoise)) s(td, c);
    if (const auto& s = stage(StageId::Snr)) s(td, c);
    if (const auto& s = stage(StageId::Ber)) s(td, c);
    if (const auto& s = stage(StageId::Error)) s(td, c);
}

void RadioPipeline::run_ecc(TransmissionData& td, const StageContext& c) const {
    if (const auto& s = stage(StageId::Ecc)) s(td, c);
}

// ---- the default stages ----------------------------------------------------------------------

namespace stages {

double band_centre_hz(double min_frequency_hz, double bandwidth_hz) {
    return min_frequency_hz + bandwidth_hz / 2.0;
}

double free_space_pathloss_db(double distance_m, double frequency_hz) {
    if (!(distance_m > 0.0) || !(frequency_hz > 0.0)) return 0.0;
    const double lambda = netmodel::kSpeedOfLight / frequency_hz;
    return 20.0 * std::log10(4.0 * std::numbers::pi * distance_m / lambda);
}

ModulationTable standard_modulations() { return ModulationTable::standard(); }

RxGroupStage rxgroup(RxGroupCriteria crit) {
    return [crit](const RxGroupQuery& q) {
        std::vector<ChannelRef> out;
        const bool test_distance = std::isfinite(crit.max_distance_m);
        const bool test_pathloss = std::isfinite(crit.max_pathloss_db);
        double freq = crit.pathloss_frequency_hz;
        if (!(freq > 0.0) && q.tx_attrs)
            freq = band_centre_hz(q.tx_attrs->min_frequency_hz, q.tx_attrs->bandwidth_hz);
        for (const ChannelRef& rx : q.all_rx) {
            if (!crit.include_same_node && rx.node == q.tx.node) continue;
            if (rx.node == q.tx.node && rx.module == q.tx.module && rx.channel == q.tx.channel) continue;
            if (test_distance || test_pathloss) {
                const Position rp = q.position_of ? q.position_of(rx) : Position{};
                const double d = netmodel::distance(q.tx_pos, rp);
                const bool d_ok = !test_distance || d <= crit.max_distance_m;
                const bool l_ok = !test_pathloss || free_space_pathloss_db(d, freq) <= crit.max_pathloss_db;
                const bool ok = (crit.match == GroupMatch::DistanceAndPathloss) ? (d_ok && l_ok) : (d_ok || l_ok);
                if (!ok) continue;
            }
            out.push_back(rx);
        }
        // `all_rx` is already sorted by ChannelRef and the filter preserves order, but the
        // determinism contract is stated here rather than assumed.
        std::sort(out.begin(), out.end());
        return out;
    };
}

Stage txdel() { return netmodel::stages::radio_txdel(); }

Stage closure(double max_range_m, bool earth_line_of_sight) {
    return netmodel::stages::radio_closure(max_range_m, earth_line_of_sight);
}

Stage chanmatch() {
    const Stage base = netmodel::stages::radio_chanmatch();
    return [base](TransmissionData& td, const StageContext& c) {
        base(td, c);
        // A half-duplex radio cannot decode its own transmitter. The reception is kept as Noise
        // so its power still reaches the carrier sense, but it is never delivered.
        if (td.match == MatchStatus::Valid && td.rx.node == td.tx.node) td.match = MatchStatus::Noise;
    };
}

Stage tagain(const AntennaRegistry* antennas) {
    return [antennas](TransmissionData& td, const StageContext&) {
        td.tx_gain_db = 0.0;
        if (!antennas) return;
        if (const AntennaMount* m = antennas->find(ModuleRef{td.tx.node, td.tx.module}))
            td.tx_gain_db = antenna_gain_db(m->pattern, m->orientation, td.tx_pos, td.rx_pos);
    };
}

Stage propdel() { return netmodel::stages::radio_propdel(); }

Stage ragain(const AntennaRegistry* antennas) {
    return [antennas](TransmissionData& td, const StageContext&) {
        td.rx_gain_db = 0.0;
        if (!antennas) return;
        if (const AntennaMount* m = antennas->find(ModuleRef{td.rx.node, td.rx.module}))
            td.rx_gain_db = antenna_gain_db(m->pattern, m->orientation, td.rx_pos, td.tx_pos);
    };
}

Stage power() { return netmodel::stages::radio_power(); }
Stage bkgnoise() { return netmodel::stages::radio_bkgnoise(); }
Stage inoise() { return netmodel::stages::radio_inoise(); }
Stage snr() { return netmodel::stages::radio_snr(); }
Stage ber() { return netmodel::stages::radio_ber(); }
Stage error() { return netmodel::stages::radio_error(); }

Stage ecc(double rx_power_threshold_w, std::function<double(const ChannelRef&)> threshold_of) {
    return [rx_power_threshold_w, threshold_of = std::move(threshold_of)](
               TransmissionData& td, const StageContext&) {
        td.actual_ber = td.size_bits ? static_cast<double>(td.num_errors) / static_cast<double>(td.size_bits) : 0.0;
        const double thresh = td.rx_attrs ? td.rx_attrs->ecc_threshold : 0.0;
        const bool errors_ok = td.size_bits == 0 || td.actual_ber <= thresh;
        const double power_thresh = threshold_of ? threshold_of(td.rx) : rx_power_threshold_w;
        const bool power_ok = td.rcvd_power_w >= power_thresh;
        td.accept = td.match == MatchStatus::Valid && !td.node_failed && power_ok && errors_ok;
    };
}

}  // namespace stages
}  // namespace netlab::wireless
