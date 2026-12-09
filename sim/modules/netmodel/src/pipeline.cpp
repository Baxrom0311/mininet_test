#include "netlab/netmodel/pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "netlab/rng/distributions.hpp"

namespace netlab::netmodel {

std::string_view to_string(LinkKind k) {
    switch (k) {
        case LinkKind::PointToPoint: return "point-to-point";
        case LinkKind::Bus: return "bus";
        case LinkKind::Radio: return "radio";
    }
    return "?";
}

std::string_view to_string(MatchStatus s) {
    switch (s) {
        case MatchStatus::Valid: return "valid";
        case MatchStatus::Noise: return "noise";
        case MatchStatus::Ignore: return "ignore";
    }
    return "?";
}

// ---- modulation curves ------------------------------------------------------------------------

std::expected<ModulationCurve, std::string> ModulationCurve::from_points(std::vector<std::pair<double, double>> pts) {
    if (pts.empty()) return std::unexpected("modulation curve needs at least one point");
    std::sort(pts.begin(), pts.end());
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (!std::isfinite(pts[i].first) || !std::isfinite(pts[i].second) || pts[i].second < 0.0 || pts[i].second > 1.0)
            return std::unexpected("modulation curve points must be finite with BER in [0,1]");
        if (i > 0 && pts[i].first == pts[i - 1].first) return std::unexpected("duplicate SNR point in modulation curve");
    }
    ModulationCurve c;
    c.pts_ = std::move(pts);
    return c;
}

double ModulationCurve::ber(double snr_db) const {
    if (pts_.empty()) return 0.0;
    if (snr_db <= pts_.front().first) return pts_.front().second;
    if (snr_db >= pts_.back().first) return pts_.back().second;
    auto hi = std::upper_bound(pts_.begin(), pts_.end(), snr_db,
                               [](double v, const std::pair<double, double>& p) { return v < p.first; });
    auto lo = hi - 1;
    const double f = (snr_db - lo->first) / (hi->first - lo->first);
    constexpr double floor_ber = 1e-300;
    const double a = std::max(lo->second, floor_ber), b = std::max(hi->second, floor_ber);
    const double v = std::exp(std::log(a) + (std::log(b) - std::log(a)) * f);
    // A segment ending at exactly 0 stays 0 only at its end point.
    return (hi->second == 0.0 && f >= 1.0) ? 0.0 : v;
}

namespace {
// Textbook bit error probabilities as a function of Eb/N0 (linear).
double ber_formula(std::string_view name, double g) {
    constexpr double pi = std::numbers::pi;
    auto q = [](double x) { return 0.5 * std::erfc(x / std::numbers::sqrt2); };
    if (name == "bpsk" || name == "qpsk" || name == "msk") return 0.5 * std::erfc(std::sqrt(g));
    if (name == "dpsk") return 0.5 * std::exp(-g);
    if (name == "fsk") return 0.5 * std::exp(-g / 2.0);  // non-coherent binary FSK
    if (name == "qam16") {
        // Gray-coded square 16-QAM, k = 4 bits/symbol: Pb ~ (3/4) Q(sqrt(4 g / 5)) (upper bound form)
        return 0.75 * q(std::sqrt(4.0 * g / 5.0));
    }
    if (name == "qam64") {
        // Gray-coded square 64-QAM, k = 6: Pb ~ (7/12) Q(sqrt(6 g / 21))
        return (7.0 / 12.0) * q(std::sqrt(6.0 * g / 21.0));
    }
    (void)pi;
    return -1.0;
}
}  // namespace

std::optional<ModulationCurve> ModulationCurve::theoretical(std::string_view name) {
    if (ber_formula(name, 1.0) < 0.0) return std::nullopt;
    std::vector<std::pair<double, double>> pts;
    for (int db10 = -200; db10 <= 400; db10 += 5) {  // -20 dB .. 40 dB in 0.5 dB steps
        const double snr_db = db10 / 10.0;
        const double g = std::pow(10.0, snr_db / 10.0);
        double b = ber_formula(name, g);
        b = std::clamp(b, 0.0, 0.5);
        pts.emplace_back(snr_db, b);
    }
    auto c = from_points(std::move(pts));
    if (!c) return std::nullopt;
    return *c;
}

ModulationTable ModulationTable::standard() {
    ModulationTable t;
    for (const char* n : {"bpsk", "qpsk", "msk", "dpsk", "fsk", "qam16", "qam64"})
        if (auto c = ModulationCurve::theoretical(n)) t.add(n, *c);
    return t;
}

const ModulationCurve* ModulationTable::find(std::string_view name) const {
    auto it = curves_.find(name);
    return it == curves_.end() ? nullptr : &it->second;
}

// ---- helpers --------------------------------------------------------------------------------------

namespace stages {

SimTime transmission_delay(std::uint64_t size_bits, double rate_bps) {
    if (!(rate_bps > 0.0) || size_bits == 0) return SimTime{};
    const double r_int = std::floor(rate_bps);
    if (r_int == rate_bps && r_int < 1.8e19) {
        __extension__ typedef unsigned __int128 u128;
        const u128 num = static_cast<u128>(size_bits) * static_cast<u128>(1'000'000'000'000ull);
        const auto rate = static_cast<std::uint64_t>(r_int);
        const u128 ps = (num + rate / 2) / rate;
        if (ps > static_cast<u128>(INT64_MAX)) return SimTime::max();
        return SimTime::from_ps(static_cast<std::int64_t>(ps));
    }
    const double s = static_cast<double>(size_bits) / rate_bps;
    return SimTime::from_seconds(s);
}

std::int64_t sample_bit_errors(rng::Rng& r, std::uint64_t bits, double ber) {
    if (bits == 0 || !(ber > 0.0)) return 0;
    if (ber >= 1.0) return static_cast<std::int64_t>(bits);
    return rng::binomial(r, static_cast<std::int64_t>(bits), ber);
}

double background_noise_w(double noise_figure, double bandwidth_hz) {
    constexpr double k_boltzmann = 1.379e-23;  // J/K (value used by the reference models)
    constexpr double bkg_temp_k = 290.0;
    constexpr double ambient_w_per_hz = 1.0e-26;
    const double nf = std::max(noise_figure, 1.0);
    // Receiver noise (nf - 1) * T0 plus the background itself at T0: the thermal floor k T0 B is
    // always present (an ideal receiver with nf == 1 still sees k T0 B), then the ambient term.
    return nf * bkg_temp_k * k_boltzmann * bandwidth_hz + ambient_w_per_hz * bandwidth_hz;
}

double band_overlap(double tx_min, double tx_bw, double rx_min, double rx_bw) {
    const double tx_max = tx_min + tx_bw, rx_max = rx_min + rx_bw;
    if (tx_bw <= 0.0) return (tx_min >= rx_min && tx_min <= rx_max) ? 1.0 : 0.0;
    const double lo = std::max(tx_min, rx_min), hi = std::min(tx_max, rx_max);
    if (hi <= lo) return 0.0;
    return (hi - lo) / tx_bw;
}

double friis_power_w(double tx_power_w, double tx_gain_db, double rx_gain_db, double frequency_hz, double distance_m) {
    const double gains = std::pow(10.0, (tx_gain_db + rx_gain_db) / 10.0);
    if (distance_m <= 0.0 || frequency_hz <= 0.0) return tx_power_w * gains;
    const double lambda = kSpeedOfLight / frequency_hz;
    const double ratio = lambda / (4.0 * std::numbers::pi * distance_m);
    return tx_power_w * gains * ratio * ratio;
}

namespace {
double effective_rate(const TransmissionData& td) {
    if (td.tx_attrs && td.tx_attrs->data_rate_bps > 0.0) return td.tx_attrs->data_rate_bps;
    if (td.link_attrs && td.link_attrs->data_rate_bps > 0.0) return td.link_attrs->data_rate_bps;
    return 0.0;
}

void generic_txdel(TransmissionData& td, const StageContext&) {
    td.tx_delay = transmission_delay(td.size_bits, effective_rate(td));
}

void generic_error(TransmissionData& td, const StageContext& c) {
    const double ber = td.link_attrs ? td.link_attrs->ber : 0.0;
    td.num_errors = c.rng ? sample_bit_errors(*c.rng, td.size_bits, ber) : 0;
}

bool error_ratio_ok(const TransmissionData& td) {
    if (td.size_bits == 0) return true;
    const double thresh = td.rx_attrs ? td.rx_attrs->ecc_threshold : 0.0;
    return static_cast<double>(td.num_errors) / static_cast<double>(td.size_bits) <= thresh;
}
}  // namespace

Stage ptp_txdel() { return generic_txdel; }

Stage ptp_propdel() {
    return [](TransmissionData& td, const StageContext&) {
        if (!td.link_attrs) return;
        if (td.link_attrs->distance_based) {
            const double d = distance(td.tx_pos, td.rx_pos);
            const double speed = td.link_attrs->propagation_speed_mps > 0.0 ? td.link_attrs->propagation_speed_mps : kSpeedOfLight;
            td.prop_delay = SimTime::from_seconds(d / speed);
        } else {
            td.prop_delay = td.link_attrs->delay;
        }
    };
}

Stage ptp_error() { return generic_error; }

Stage ptp_ecc() {
    return [](TransmissionData& td, const StageContext&) { td.accept = !td.node_failed && error_ratio_ok(td); };
}

Stage bus_txdel() { return generic_txdel; }

Stage bus_closure() {
    return [](TransmissionData& td, const StageContext&) { td.closure = true; };
}

Stage bus_propdel() {
    return [](TransmissionData& td, const StageContext&) {
        const double per_m = td.link_attrs ? td.link_attrs->bus_delay_s_per_m : 0.0;
        td.prop_delay = SimTime::from_seconds(per_m * td.distance_m);
    };
}

CollisionStage bus_coll() {
    return [](TransmissionData& prev, TransmissionData& arriving, const StageContext& c) {
        if (prev.end_rx == c.now) return;  // back-to-back: no collision
        ++prev.num_colls;
        ++arriving.num_colls;
    };
}

Stage bus_error() { return generic_error; }

Stage bus_ecc() {
    return [](TransmissionData& td, const StageContext&) {
        td.accept = td.num_colls == 0 && !td.node_failed && error_ratio_ok(td);
    };
}

RxGroupStage radio_rxgroup(bool include_same_node) {
    return [include_same_node](const ChannelRef& tx, std::span<const ChannelRef> all) {
        std::vector<ChannelRef> out;
        out.reserve(all.size());
        for (const auto& r : all)
            if (include_same_node || r.node != tx.node) out.push_back(r);
        return out;
    };
}

Stage radio_txdel() {
    return [](TransmissionData& td, const StageContext&) {
        td.tx_delay = transmission_delay(td.size_bits, td.tx_attrs ? td.tx_attrs->data_rate_bps : 0.0);
    };
}

Stage radio_closure(double max_range_m, bool earth_line_of_sight) {
    return [max_range_m, earth_line_of_sight](TransmissionData& td, const StageContext&) {
        const double d = distance(td.tx_pos, td.rx_pos);
        td.distance_m = d;
        td.closure = d <= max_range_m;
        if (td.closure && earth_line_of_sight && td.tx_pos.altitude > 0.0 && td.rx_pos.altitude > 0.0) {
            constexpr double earth_radius_m = 6'371'000.0;
            const double horizon = std::sqrt(2.0 * earth_radius_m * td.tx_pos.altitude) +
                                   std::sqrt(2.0 * earth_radius_m * td.rx_pos.altitude);
            const double dx = td.tx_pos.x - td.rx_pos.x, dy = td.tx_pos.y - td.rx_pos.y;
            td.closure = std::sqrt(dx * dx + dy * dy) <= horizon;
        }
    };
}

Stage radio_chanmatch() {
    return [](TransmissionData& td, const StageContext& c) {
        const auto* tx = td.tx_attrs;
        const auto* rx = td.rx_attrs;
        if (!tx || !rx) {
            td.match = MatchStatus::Ignore;
            return;
        }
        if (band_overlap(tx->min_frequency_hz, tx->bandwidth_hz, rx->min_frequency_hz, rx->bandwidth_hz) <= 0.0) {
            td.match = MatchStatus::Ignore;
            return;
        }
        bool valid = tx->data_rate_bps == rx->data_rate_bps && tx->spreading_code == rx->spreading_code &&
                     tx->modulation == rx->modulation;
        if (valid && !rx->packet_formats.empty() && c.packet && c.packet->valid()) {
            const std::string fmt = c.packet->format() ? c.packet->format()->name() : std::string("unformatted");
            valid = std::find(rx->packet_formats.begin(), rx->packet_formats.end(), fmt) != rx->packet_formats.end();
        }
        td.match = valid ? MatchStatus::Valid : MatchStatus::Noise;
    };
}

Stage radio_tagain() {
    return [](TransmissionData& td, const StageContext&) { td.tx_gain_db = 0.0; };
}

Stage radio_propdel() {
    return [](TransmissionData& td, const StageContext&) {
        td.distance_m = distance(td.tx_pos, td.rx_pos);
        td.end_distance_m = distance(td.tx_pos_end, td.rx_pos_end);
        td.prop_delay = SimTime::from_seconds(td.distance_m / kSpeedOfLight);
        td.end_prop_delay = SimTime::from_seconds(td.end_distance_m / kSpeedOfLight);
    };
}

Stage radio_ragain() {
    return [](TransmissionData& td, const StageContext&) { td.rx_gain_db = 0.0; };
}

Stage radio_power() {
    return [](TransmissionData& td, const StageContext&) {
        const auto* tx = td.tx_attrs;
        const auto* rx = td.rx_attrs;
        if (!tx || !rx) {
            td.rcvd_power_w = 0.0;
            return;
        }
        const double centre = tx->min_frequency_hz + tx->bandwidth_hz / 2.0;
        const double overlap = band_overlap(tx->min_frequency_hz, tx->bandwidth_hz, rx->min_frequency_hz, rx->bandwidth_hz);
        td.rcvd_power_w = friis_power_w(tx->power_w, td.tx_gain_db, td.rx_gain_db, centre, td.distance_m) * overlap;
    };
}

Stage radio_bkgnoise() {
    return [](TransmissionData& td, const StageContext&) {
        const auto* rx = td.rx_attrs;
        td.bkg_noise_w = rx ? background_noise_w(rx->noise_figure, rx->bandwidth_hz) : 0.0;
    };
}

Stage radio_inoise() {
    // The receiver maintains noise_accum_w from concurrent arrivals; the default stage leaves it.
    return [](TransmissionData&, const StageContext&) {};
}

Stage radio_snr() {
    return [](TransmissionData& td, const StageContext&) {
        const double noise = td.bkg_noise_w + td.noise_accum_w;
        if (td.rcvd_power_w <= 0.0) {
            td.snr_db = -std::numeric_limits<double>::infinity();
        } else if (noise <= 0.0) {
            td.snr_db = std::numeric_limits<double>::infinity();
        } else {
            td.snr_db = 10.0 * std::log10(td.rcvd_power_w / noise);
        }
    };
}

Stage radio_ber() {
    return [](TransmissionData& td, const StageContext& c) {
        const double eff = td.snr_db + (td.rx_attrs ? td.rx_attrs->processing_gain_db : 0.0);
        const ModulationCurve* curve = nullptr;
        if (c.modulations && td.rx_attrs) curve = c.modulations->find(td.rx_attrs->modulation);
        if (!curve) {
            td.ber = 0.0;  // Network::attach refuses receivers whose modulation names no curve; defensive only
            return;
        }
        td.ber = curve->ber(eff);
    };
}

Stage radio_error() {
    return [](TransmissionData& td, const StageContext& c) {
        if (c.rng) td.num_errors += sample_bit_errors(*c.rng, td.segment_bits, td.ber);
    };
}

Stage radio_ecc() {
    return [](TransmissionData& td, const StageContext&) {
        td.actual_ber = td.size_bits ? static_cast<double>(td.num_errors) / static_cast<double>(td.size_bits) : 0.0;
        td.accept = td.match == MatchStatus::Valid && !td.node_failed && error_ratio_ok(td);
    };
}

}  // namespace stages

PtpPipeline default_ptp_pipeline() {
    return PtpPipeline{stages::ptp_txdel(), stages::ptp_propdel(), stages::ptp_error(), stages::ptp_ecc()};
}

BusPipeline default_bus_pipeline() {
    return BusPipeline{stages::bus_txdel(), stages::bus_closure(), stages::bus_propdel(), stages::bus_coll(),
                       stages::bus_error(), stages::bus_ecc()};
}

RadioPipeline default_radio_pipeline(const RadioDefaults& d) {
    RadioPipeline p;
    p.rxgroup = stages::radio_rxgroup(d.include_same_node);
    p.txdel = stages::radio_txdel();
    p.closure = stages::radio_closure(d.max_range_m, d.earth_line_of_sight);
    p.chanmatch = stages::radio_chanmatch();
    p.tagain = stages::radio_tagain();
    p.propdel = stages::radio_propdel();
    p.ragain = stages::radio_ragain();
    p.power = stages::radio_power();
    p.bkgnoise = stages::radio_bkgnoise();
    p.inoise = stages::radio_inoise();
    p.snr = stages::radio_snr();
    p.ber = stages::radio_ber();
    p.error = stages::radio_error();
    p.ecc = stages::radio_ecc();
    return p;
}

}  // namespace netlab::netmodel
