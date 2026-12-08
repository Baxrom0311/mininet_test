// Default pipeline stages, written from the behaviour spec (sim/docs/netmodel.md sections 4-5).
#include "netlab/netmodel/pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "netlab/rng/distributions.hpp"

namespace netlab::netmodel {

SimTime transmission_delay(std::uint64_t bits, double rate_bps) noexcept {
    if (!(rate_bps > 0.0) || bits == 0) return SimTime{};
    return SimTime::from_seconds(static_cast<double>(bits) / rate_bps);
}

std::int64_t sample_bit_errors(rng::Rng& r, std::uint64_t bits, double ber) noexcept {
    if (ber <= 0.0 || bits == 0) return 0;
    if (ber >= 1.0) return static_cast<std::int64_t>(bits);
    return rng::binomial(r, static_cast<std::int64_t>(bits), ber);
}

namespace stages {

// ---- ptp ----
void ptp_txdel(PtpRecord& r) { r.tx_delay = transmission_delay(r.size_bits, r.tx_data_rate); }
void ptp_propdel(PtpRecord& r) { r.prop_delay = r.link_delay; }
void ptp_error(PtpRecord& r, rng::Rng& g) { r.num_errors = sample_bit_errors(g, r.size_bits, r.ber); }
void ptp_ecc(PtpRecord& r) {
    if (r.node_failed) {
        r.accept = false;
        return;
    }
    if (r.size_bits == 0) {
        r.accept = true;
        return;
    }
    r.accept = static_cast<double>(r.num_errors) / static_cast<double>(r.size_bits) <= r.ecc_threshold;
}

// ---- bus ----
void bus_txdel(BusRecord& r) { r.tx_delay = transmission_delay(r.size_bits, r.tx_data_rate); }
void bus_closure(BusRecord& r) { r.closure = true; }
void bus_propdel(BusRecord& r) { r.prop_delay = SimTime::from_seconds(r.unit_delay_s_per_m * r.distance_m); }
void bus_coll(BusRecord& earlier, BusRecord& later, SimTime now) {
    // Back-to-back packets (the earlier one ends exactly now) do not collide.
    if (earlier.end_rx == now) return;
    ++earlier.num_colls;
    ++later.num_colls;
}
void bus_error(BusRecord& r, rng::Rng& g) { r.num_errors = sample_bit_errors(g, r.size_bits, r.ber); }
void bus_ecc(BusRecord& r) {
    if (r.num_colls != 0 || r.node_failed) {
        r.accept = false;
        return;
    }
    if (r.size_bits == 0) {
        r.accept = true;
        return;
    }
    r.accept = static_cast<double>(r.num_errors) / static_cast<double>(r.size_bits) <= r.ecc_threshold;
}

// ---- radio ----
double free_space_path_loss(double centre_freq_hz, double distance_m) noexcept {
    if (!(distance_m > 0.0) || !(centre_freq_hz > 0.0)) return 1.0;
    const double lambda = kRadioPropagationSpeed / centre_freq_hz;
    return (lambda * lambda) / (16.0 * std::numbers::pi * std::numbers::pi * distance_m * distance_m);
}

bool radio_rxgroup(const RadioChannelAttrs&, NodeId, const RadioChannelAttrs&, NodeId) { return true; }
void radio_txdel(RadioRecord& r) { r.tx_delay = transmission_delay(r.size_bits, r.tx.data_rate_bps); }
void radio_closure(RadioRecord& r) {
    // Flat frame: line of sight is never occluded unless an endpoint is below ground.
    r.closure = !(r.tx_pos_start.altitude < 0.0 || r.rx_pos_start.altitude < 0.0);
}
void radio_chanmatch(RadioRecord& r) {
    const auto& t = r.tx;
    const auto& x = r.rx;
    if (t.min_frequency_hz > x.min_frequency_hz + x.bandwidth_hz || t.min_frequency_hz + t.bandwidth_hz < x.min_frequency_hz) {
        r.match = MatchStatus::Ignore;
        return;
    }
    const bool mismatch = t.min_frequency_hz != x.min_frequency_hz || t.bandwidth_hz != x.bandwidth_hz ||
                          t.data_rate_bps != x.data_rate_bps || t.spreading_code != x.spreading_code ||
                          r.tx_table != r.rx_table;
    r.match = mismatch ? MatchStatus::Noise : MatchStatus::Valid;
}
void radio_tagain(RadioRecord& r) { r.tx_gain_db = 0.0; }
void radio_propdel(RadioRecord& r) {
    r.start_propdel = SimTime::from_seconds(r.start_dist / kRadioPropagationSpeed);
    r.end_propdel = SimTime::from_seconds(r.end_dist / kRadioPropagationSpeed);
}
void radio_ragain(RadioRecord& r) { r.rx_gain_db = 0.0; }
void radio_power(RadioRecord& r, RadioRxState& st) {
    if (r.match == MatchStatus::Valid) {
        if (r.node_failed)
            r.match = MatchStatus::Noise;
        else if (st.signal_lock)
            r.match = MatchStatus::Noise;
        else
            st.signal_lock = true;
    }
    const double centre = r.tx.min_frequency_hz + r.tx.bandwidth_hz / 2.0;
    const double path_loss = free_space_path_loss(centre, r.start_dist);
    const double band_min = std::max(r.tx.min_frequency_hz, r.rx.min_frequency_hz);
    const double band_max = std::min(r.tx.min_frequency_hz + r.tx.bandwidth_hz, r.rx.min_frequency_hz + r.rx.bandwidth_hz);
    const double in_band = r.tx.bandwidth_hz > 0.0 ? r.tx.power_w * (band_max - band_min) / r.tx.bandwidth_hz : 0.0;
    const double gt = std::pow(10.0, r.tx_gain_db / 10.0);
    const double gr = std::pow(10.0, r.rx_gain_db / 10.0);
    r.rcvd_power_w = in_band * gt * path_loss * gr;
}
void radio_inoise(RadioRecord& earlier, RadioRecord& later, SimTime now) {
    if (earlier.end_rx == now) return;
    ++earlier.num_colls;
    ++later.num_colls;
    if (later.match == MatchStatus::Valid) later.noise_accum_w += earlier.rcvd_power_w;
    if (earlier.match == MatchStatus::Valid) earlier.noise_accum_w += later.rcvd_power_w;
}
void radio_bkgnoise(RadioRecord& r) {
    constexpr double kBoltzmann = 1.379e-23;
    constexpr double kBkgTemp = 290.0;
    constexpr double kAmbient = 1.0e-26;
    const double rx_temp = (r.rx.noise_figure - 1.0) * 290.0;
    r.bkgnoise_w = (rx_temp + kBkgTemp) * r.rx.bandwidth_hz * kBoltzmann + r.rx.bandwidth_hz * kAmbient;
}
void radio_snr(RadioRecord& r, SimTime now) {
    const double noise = r.noise_accum_w + r.bkgnoise_w;
    r.snr_db = noise > 0.0 ? 10.0 * std::log10(r.rcvd_power_w / noise) : 1000.0;
    r.snr_calc_time = now;
}
void radio_ber(RadioRecord& r) {
    const double eff = r.snr_db + r.processing_gain_db;
    r.ber = r.rx_table ? r.rx_table->lookup(eff) : 0.0;
}
void radio_error(RadioRecord& r, rng::Rng& g, SimTime now) {
    const double pklen = static_cast<double>(r.size_bits);
    if (r.num_errors > 0 && pklen > 0.0 && static_cast<double>(r.num_errors) / pklen > r.rx.ecc_threshold)
        return;
    const double elapsed = (now - r.snr_calc_time).seconds();
    const double raw = std::floor(elapsed * r.rx.data_rate_bps + 0.5);
    const std::uint64_t seg = raw > 0.0 ? static_cast<std::uint64_t>(raw) : 0u;
    std::int64_t errs = 0;
    if (r.ber <= 0.0 || seg == 0) {
        errs = 0;
    } else if (r.ber >= 1.0) {
        errs = static_cast<std::int64_t>(seg);
    } else {
        errs = rng::binomial(g, static_cast<std::int64_t>(seg), r.ber);
        // Short-circuit as the reference does: once the threshold is exceeded the exact count is moot.
        if (pklen > 0.0) {
            const double thresh = r.rx.ecc_threshold;
            const double limit = std::floor(thresh * pklen);  // largest error count still accepted
            const double total = static_cast<double>(r.num_errors + errs);
            if (total > limit + 1.0) errs = static_cast<std::int64_t>(limit + 1.0) - r.num_errors;
        }
    }
    r.num_errors += errs;
    r.actual_ber = seg != 0 ? static_cast<double>(errs) / static_cast<double>(seg) : r.ber;
}
void radio_ecc(RadioRecord& r, RadioRxState& st) {
    if (r.node_failed) {
        r.accept = false;
    } else if (r.size_bits == 0) {
        r.accept = true;
    } else {
        r.accept = static_cast<double>(r.num_errors) / static_cast<double>(r.size_bits) <= r.rx.ecc_threshold;
    }
    st.signal_lock = false;
}

}  // namespace stages

PtpPipeline default_ptp_pipeline() {
    return PtpPipeline{stages::ptp_txdel, stages::ptp_propdel, stages::ptp_error, stages::ptp_ecc};
}
BusPipeline default_bus_pipeline() {
    return BusPipeline{stages::bus_txdel,  stages::bus_closure, stages::bus_propdel,
                       stages::bus_coll,   stages::bus_error,   stages::bus_ecc};
}
RadioTxPipeline default_radio_tx_pipeline() {
    return RadioTxPipeline{stages::radio_rxgroup,   stages::radio_txdel,  stages::radio_closure,
                           stages::radio_chanmatch, stages::radio_tagain, stages::radio_propdel};
}
RadioRxPipeline default_radio_rx_pipeline() {
    return RadioRxPipeline{stages::radio_ragain, stages::radio_power, stages::radio_inoise, stages::radio_bkgnoise,
                           stages::radio_snr,    stages::radio_ber,   stages::radio_error,  stages::radio_ecc};
}

// ---- modulation tables ----
double ModulationTable::lookup(double ebno_db) const noexcept {
    if (ber.empty()) return 0.0;
    if (ber.size() == 1 || !(spacing_db > 0.0)) return ber.front();
    const double top = ebno_min_db + spacing_db * static_cast<double>(ber.size() - 1);
    const double x = std::clamp(ebno_db, ebno_min_db, top);
    const double pos = (x - ebno_min_db) / spacing_db;
    const double fl = std::floor(pos);
    std::size_t i = static_cast<std::size_t>(fl);
    if (i >= ber.size() - 1) return ber.back();
    const double f = pos - fl;
    return ber[i] + (ber[i + 1] - ber[i]) * f;
}

namespace {
double qfunc(double x) { return 0.5 * std::erfc(x / std::numbers::sqrt2); }

ModulationTable make_curve(const std::string& name, double (*f)(double)) {
    ModulationTable t;
    t.name = name;
    t.ebno_min_db = -10.0;
    t.spacing_db = 0.38;  // the reference tables sample -10 dB .. 27.62 dB in 0.38 dB steps
    t.ber.resize(100);
    for (std::size_t i = 0; i < t.ber.size(); ++i) {
        const double ebno = std::pow(10.0, (t.ebno_min_db + t.spacing_db * static_cast<double>(i)) / 10.0);
        t.ber[i] = std::clamp(f(ebno), 0.0, 0.5);
    }
    return t;
}
double ber_bpsk(double g) { return qfunc(std::sqrt(2.0 * g)); }
double ber_dpsk(double g) { return 0.5 * std::exp(-g); }
double ber_fsk2(double g) { return qfunc(std::sqrt(g)); }
double ber_fsk2_ncoh(double g) { return 0.5 * std::exp(-g / 2.0); }
double ber_psk8(double g) { return (2.0 / 3.0) * qfunc(std::sqrt(6.0 * g) * std::sin(std::numbers::pi / 8.0)); }
double ber_qam16(double g) { return 0.75 * qfunc(std::sqrt(0.8 * g)); }
double ber_qam64(double g) { return (7.0 / 12.0) * qfunc(std::sqrt(2.0 * g / 7.0)); }
}  // namespace

ModulationRegistry ModulationRegistry::builtin() {
    ModulationRegistry r;
    r.add(make_curve("bpsk", ber_bpsk));
    r.add(make_curve("qpsk", ber_bpsk));
    r.add(make_curve("msk", ber_bpsk));
    r.add(make_curve("dpsk", ber_dpsk));
    r.add(make_curve("fsk2", ber_fsk2));
    r.add(make_curve("fsk2_ncoh", ber_fsk2_ncoh));
    r.add(make_curve("psk8", ber_psk8));
    r.add(make_curve("qam16", ber_qam16));
    r.add(make_curve("qam64", ber_qam64));
    return r;
}
void ModulationRegistry::add(ModulationTable t) {
    const std::string key = t.name;
    tables_.insert_or_assign(key, std::move(t));
}
const ModulationTable* ModulationRegistry::find(std::string_view name) const noexcept {
    auto it = tables_.find(name);
    return it == tables_.end() ? nullptr : &it->second;
}
std::vector<std::string> ModulationRegistry::names() const {
    std::vector<std::string> out;
    for (const auto& [k, v] : tables_) out.push_back(k);
    return out;
}

}  // namespace netlab::netmodel
