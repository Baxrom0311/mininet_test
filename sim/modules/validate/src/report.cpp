#include "netlab/validate/report.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string>

namespace netlab::validate {
namespace {

// Left-aligned in `width`, always followed by at least one space so an overlong name cannot run
// into the next column.
std::string pad(std::string s, std::size_t width) {
    s.append(s.size() < width ? width - s.size() : 1u, ' ');
    return s;
}

// Right-aligned in `width`, always preceded by at least one space.
std::string lpad(std::string s, std::size_t width) {
    s.insert(0, s.size() < width ? width - s.size() : 1u, ' ');
    return s;
}

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return out;
}

std::string json_string(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    out += '"';
    return out;
}

// The JSON rendering is the archival one: a tool reading it must get the double the harness
// compared, not a rounded picture of it, so every number in it round-trips.
std::string json_number(double v) {
    if (!std::isfinite(v)) return "null";
    return format_exact(v);
}

void json_series(std::string& out, const char* name, const SeriesSummary& s, const std::string& indent) {
    out += indent + json_string(name) + ": {";
    out += "\"n\": " + std::to_string(s.n);
    out += ", \"mean\": " + json_number(s.mean);
    out += ", \"stddev\": " + json_number(s.stddev);
    out += ", \"stderr\": " + json_number(s.stderr_mean);
    out += ", \"min\": " + json_number(s.min);
    out += ", \"q1\": " + json_number(s.q1);
    out += ", \"median\": " + json_number(s.median);
    out += ", \"q3\": " + json_number(s.q3);
    out += ", \"max\": " + json_number(s.max);
    out += ", \"ci_level\": " + json_number(s.level);
    out += ", \"ci_lo\": " + json_number(s.ci_lo);
    out += ", \"ci_hi\": " + json_number(s.ci_hi);
    out += ", \"values\": [";
    for (std::size_t i = 0; i < s.values.size(); ++i) {
        if (i) out += ", ";
        out += json_number(s.values[i]);
    }
    out += "]}";
}

}  // namespace

std::string format_number(double v, int precision) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*g", precision, v);
    return buf;
}

std::string format_exact(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char buf[48];
    const auto r = std::to_chars(buf, buf + sizeof buf, v);
    return std::string(buf, r.ptr);
}

bool band_below_print_resolution(double value, double band) {
    if (!std::isfinite(value) || !std::isfinite(band)) return false;
    if (!(band > 0) || value == 0) return false;
    // Place value of the last digit "%.<kReportPrecision>g" prints at this magnitude. If the band
    // is finer than that, the band - and so the difference the verdict turned on - is invisible
    // between the printed reference and the printed mean.
    const double step = std::pow(10.0, std::floor(std::log10(std::abs(value))) - (kReportPrecision - 1));
    return band < step;
}

std::string render_text(const SuiteResult& s) {
    std::string out;
    out += "netlab validation report\n";
    out += "========================\n\n";
    out += "method: per-seed replications, Welch/one-sample t-test for a difference plus TOST for\n";
    out += "        equivalence inside the declared band (see sim/docs/validation.md)\n\n";
    for (const auto& c : s.cases) {
        out += "case " + c.case_id + "  [" + upper(to_string(c.verdict)) + "]\n";
        out += "  " + c.title + "\n";
        if (c.state == CaseState::Pending) {
            out += "  pending: " + c.blocked_by + "\n";
        } else {
            out += "  seeds " + std::to_string(c.seeds.size()) + "   window " + format_number(c.warmup_s) + " .. " +
                   format_number(c.duration_s) + " s   partitions " + std::to_string(c.partitions) + "   threads " +
                   std::to_string(c.threads) + "   level " + format_number(c.level) + "\n";
        }
        out += "\n";
        out += "  " + pad("statistic", 56) + pad("source", 10) + lpad("reference", 14) + lpad("ours", 14) +
               lpad("rel.diff", 12) + lpad("band", 10) + "  verdict\n";
        for (const auto& cmp : c.comparisons) {
            out += "  " + pad(cmp.stat, 56) + pad(std::string(to_string(cmp.kind)), 10);
            if (cmp.verdict == Verdict::NoReference && cmp.ours.n == 0) {
                out += lpad("-", 14) + lpad("-", 14) + lpad("-", 12) + lpad("-", 10);
            } else if (cmp.verdict == Verdict::NoReference) {
                out += lpad("-", 14) + lpad(format_number(cmp.ours.mean), 14) + lpad("-", 12) + lpad("-", 10);
            } else {
                out += lpad(format_number(cmp.reference_value), 14) + lpad(format_number(cmp.ours.mean), 14) +
                       lpad(format_number(100.0 * cmp.relative_difference) + "%", 12) +
                       lpad(format_number(cmp.band), 10);
            }
            out += "  " + std::string(to_string(cmp.verdict)) + "\n";
            // The six-digit columns above cannot show a band this fine, so the four numbers the
            // verdict was taken on are repeated in a form that reads back exactly. Without this
            // line a sub-ulp verdict is not auditable from the report at all.
            if (cmp.verdict != Verdict::NoReference && band_below_print_resolution(cmp.reference_value, cmp.band))
                out += "      exact: reference " + format_exact(cmp.reference_value) + "  ours " +
                       format_exact(cmp.ours.mean) + "  difference " + format_exact(cmp.difference) + "  band " +
                       format_exact(cmp.band) + "\n";
            if (!cmp.note.empty()) out += "      note: " + cmp.note + "\n";
            if (cmp.ours.n >= 2)
                out += "      ours: n=" + std::to_string(cmp.ours.n) + " sd=" + format_number(cmp.ours.stddev) +
                       " ci=[" + format_number(cmp.ours.ci_lo) + ", " + format_number(cmp.ours.ci_hi) + "]" +
                       " min/median/max=" + format_number(cmp.ours.min) + "/" + format_number(cmp.ours.median) + "/" +
                       format_number(cmp.ours.max) + "\n";
            if (cmp.reference && cmp.reference->n >= 2)
                out += "      ref:  n=" + std::to_string(cmp.reference->n) + " sd=" +
                       format_number(cmp.reference->stddev) + " ci=[" + format_number(cmp.reference->ci_lo) + ", " +
                       format_number(cmp.reference->ci_hi) + "]\n";
            if (cmp.difference_test.defined || cmp.equivalence_test.defined)
                out += "      tests: difference p=" +
                       (cmp.difference_test.defined ? format_number(cmp.difference_test.p_two_sided) : std::string("n/a")) +
                       "  equivalence p=" +
                       (cmp.equivalence_test.defined ? format_number(cmp.equivalence_test.p) : std::string("n/a")) +
                       "  alpha=" + format_number(cmp.alpha) + "\n";
        }
        for (const auto& w : c.warnings) out += "  ! " + w + "\n";
        out += "\n";
    }
    out += "summary: " + std::to_string(s.passed) + " pass, " + std::to_string(s.failed) + " fail, " +
           std::to_string(s.inconclusive) + " inconclusive, " + std::to_string(s.no_reference) + " without reference, " +
           std::to_string(s.errored) + " error\n";
    out += "verdict: " + upper(to_string(s.verdict)) + "\n";
    return out;
}

std::string render_json(const SuiteResult& s) {
    std::string out;
    out += "{\n";
    out += "  \"schema\": \"netlab-validation-report/1\",\n";
    out += "  \"verdict\": " + json_string(to_string(s.verdict)) + ",\n";
    out += "  \"counts\": {\"pass\": " + std::to_string(s.passed) + ", \"fail\": " + std::to_string(s.failed) +
           ", \"inconclusive\": " + std::to_string(s.inconclusive) + ", \"no_reference\": " +
           std::to_string(s.no_reference) + ", \"error\": " + std::to_string(s.errored) + "},\n";
    out += "  \"cases\": [\n";
    for (std::size_t i = 0; i < s.cases.size(); ++i) {
        const auto& c = s.cases[i];
        out += "    {\n";
        out += "      \"id\": " + json_string(c.case_id) + ",\n";
        out += "      \"title\": " + json_string(c.title) + ",\n";
        out += "      \"state\": " + json_string(to_string(c.state)) + ",\n";
        if (!c.blocked_by.empty()) out += "      \"blocked_by\": " + json_string(c.blocked_by) + ",\n";
        out += "      \"verdict\": " + json_string(to_string(c.verdict)) + ",\n";
        out += "      \"duration_s\": " + json_number(c.duration_s) + ",\n";
        out += "      \"warmup_s\": " + json_number(c.warmup_s) + ",\n";
        out += "      \"partitions\": " + std::to_string(c.partitions) + ",\n";
        out += "      \"threads\": " + std::to_string(c.threads) + ",\n";
        out += "      \"level\": " + json_number(c.level) + ",\n";
        out += "      \"seeds\": [";
        for (std::size_t k = 0; k < c.seeds.size(); ++k) {
            if (k) out += ", ";
            out += std::to_string(c.seeds[k]);
        }
        out += "],\n";
        out += "      \"warnings\": [";
        for (std::size_t k = 0; k < c.warnings.size(); ++k) {
            if (k) out += ", ";
            out += json_string(c.warnings[k]);
        }
        out += "],\n";
        out += "      \"comparisons\": [\n";
        for (std::size_t j = 0; j < c.comparisons.size(); ++j) {
            const auto& cmp = c.comparisons[j];
            out += "        {\n";
            out += "          \"statistic\": " + json_string(cmp.stat) + ",\n";
            out += "          \"reference_source\": " + json_string(to_string(cmp.kind)) + ",\n";
            out += "          \"verdict\": " + json_string(to_string(cmp.verdict)) + ",\n";
            out += "          \"note\": " + json_string(cmp.note) + ",\n";
            out += "          \"reference_value\": " + json_number(cmp.reference_value) + ",\n";
            out += "          \"band\": " + json_number(cmp.band) + ",\n";
            out += "          \"difference\": " + json_number(cmp.difference) + ",\n";
            out += "          \"relative_difference\": " + json_number(cmp.relative_difference) + ",\n";
            out += "          \"alpha\": " + json_number(cmp.alpha) + ",\n";
            out += "          \"difference_test\": {\"defined\": " +
                   std::string(cmp.difference_test.defined ? "true" : "false") + ", \"t\": " +
                   json_number(cmp.difference_test.t) + ", \"df\": " + json_number(cmp.difference_test.df) +
                   ", \"p\": " + json_number(cmp.difference_test.p_two_sided) + "},\n";
            out += "          \"equivalence_test\": {\"defined\": " +
                   std::string(cmp.equivalence_test.defined ? "true" : "false") + ", \"t_lower\": " +
                   json_number(cmp.equivalence_test.t_lower) + ", \"t_upper\": " +
                   json_number(cmp.equivalence_test.t_upper) + ", \"df\": " + json_number(cmp.equivalence_test.df) +
                   ", \"p\": " + json_number(cmp.equivalence_test.p) + "},\n";
            json_series(out, "ours", cmp.ours, "          ");
            if (cmp.reference) {
                out += ",\n";
                json_series(out, "reference", *cmp.reference, "          ");
            }
            out += "\n        }";
            if (j + 1 < c.comparisons.size()) out += ",";
            out += "\n";
        }
        out += "      ]\n";
        out += "    }";
        if (i + 1 < s.cases.size()) out += ",";
        out += "\n";
    }
    out += "  ]\n";
    out += "}\n";
    return out;
}

std::string render_ci(const SuiteResult& s) {
    std::string out;
    out += "#schema\tnetlab-validation-ci/1\n";
    out += "#columns\tcase\tstatistic\tsource\tn\tmean\tstddev\treference\tdifference\trel_diff\tband\tp_diff\tp_equiv\tverdict\n";
    for (const auto& c : s.cases)
        for (const auto& cmp : c.comparisons) {
            out += c.case_id;
            out += '\t';
            out += cmp.stat;
            out += '\t';
            out += to_string(cmp.kind);
            // A CI summary is diffed and awk'd, not read in a column layout, so the four numbers
            // that carry the verdict are printed exactly whenever six digits cannot resolve the
            // band - the same rule the text rendering's `exact:` line follows.
            const bool exact = band_below_print_resolution(cmp.reference_value, cmp.band);
            const auto num = [exact](double v) { return exact ? format_exact(v) : format_number(v); };
            out += '\t' + std::to_string(cmp.ours.n);
            out += '\t' + num(cmp.ours.mean);
            out += '\t' + format_number(cmp.ours.stddev);
            out += '\t' + num(cmp.reference_value);
            out += '\t' + num(cmp.difference);
            out += '\t' + format_number(cmp.relative_difference);
            out += '\t' + num(cmp.band);
            out += '\t' + (cmp.difference_test.defined ? format_number(cmp.difference_test.p_two_sided) : std::string("na"));
            out += '\t' + (cmp.equivalence_test.defined ? format_number(cmp.equivalence_test.p) : std::string("na"));
            out += '\t';
            out += to_string(cmp.verdict);
            out += '\n';
        }
    out += "#counts\tpass=" + std::to_string(s.passed) + "\tfail=" + std::to_string(s.failed) + "\tinconclusive=" +
           std::to_string(s.inconclusive) + "\tno_reference=" + std::to_string(s.no_reference) + "\terror=" +
           std::to_string(s.errored) + "\n";
    out += "#verdict\t";
    out += to_string(s.verdict);
    out += '\n';
    return out;
}

namespace {

std::size_t ready_no_reference(const SuiteResult& s) {
    std::size_t n = 0;
    for (const auto& c : s.cases) {
        if (c.state != CaseState::Ready) continue;
        for (const auto& cmp : c.comparisons)
            if (cmp.verdict == Verdict::NoReference) ++n;
    }
    return n;
}

}  // namespace

std::string gate_failure(const SuiteResult& s, const SuiteGate& gate) {
    if (gate.require_pass > 0 && s.passed < gate.require_pass)
        return "expected at least " + std::to_string(gate.require_pass) + " passing comparisons, got " +
               std::to_string(s.passed) +
               " (a reference file that was renamed, deleted or not found turns every comparison into "
               "'no-reference', which on its own is not a failure)";
    if (gate.no_reference_is_failure) {
        if (const std::size_t n = ready_no_reference(s); n > 0)
            return std::to_string(n) + " comparison(s) of ready cases have no reference number";
    }
    return {};
}

int suite_exit_code(const SuiteResult& s, const SuiteGate& gate) {
    if (s.failed > 0 || s.errored > 0) return 1;
    if (!gate_failure(s, gate).empty()) return 1;
    if (s.inconclusive > 0) return 2;
    return 0;
}

}  // namespace netlab::validate
