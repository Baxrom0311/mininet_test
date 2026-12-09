#include "netlab/validate/reference.hpp"

#include "netlab/validate/reduction.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <ios>
#include <sstream>

namespace netlab::validate {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// Reads one token out of `s` (advancing it): either a run of non-space characters, or a
// double-quoted string (which may contain spaces; no escapes, a '"' simply ends it).
std::optional<std::string> next_token(std::string_view& s) {
    s = trim(s);
    if (s.empty()) return std::nullopt;
    if (s.front() == '"') {
        const std::size_t end = s.find('"', 1);
        if (end == std::string_view::npos) return std::nullopt;
        std::string out(s.substr(1, end - 1));
        s.remove_prefix(end + 1);
        return out;
    }
    const std::size_t end = std::min(s.find(' '), s.find('\t'));
    std::string out(s.substr(0, end));
    s.remove_prefix(end == std::string_view::npos ? s.size() : end);
    return out;
}

std::optional<double> to_double(std::string_view s) {
    double v = 0;
    const auto* begin = s.data();
    const auto* end = s.data() + s.size();
    const auto r = std::from_chars(begin, end, v);
    if (r.ec != std::errc{} || r.ptr != end) return std::nullopt;
    if (!std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<std::uint64_t> to_u64(std::string_view s) {
    std::uint64_t v = 0;
    const auto* begin = s.data();
    const auto* end = s.data() + s.size();
    const auto r = std::from_chars(begin, end, v);
    if (r.ec != std::errc{} || r.ptr != end) return std::nullopt;
    return v;
}

std::string exact(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

std::unexpected<Error> perr(std::size_t line, std::string what) {
    return fail(Errc::Parse, "line " + std::to_string(line) + ": " + std::move(what));
}

}  // namespace

const ReferenceEntry* ReferenceSet::find(const std::string& stat) const {
    const auto it = entries.find(stat);
    return it == entries.end() ? nullptr : &it->second;
}

void ReferenceSet::set_value(const std::string& stat, double v) { entries[stat].value = v; }

void ReferenceSet::add_sample(const std::string& stat, std::uint64_t seed, double v) {
    entries[stat].samples.emplace_back(seed, v);
}

std::string ReferenceSet::meta_value(std::string_view key) const {
    for (const auto& [k, v] : meta)
        if (k == key) return v;
    return {};
}

Result<ReferenceSet> parse_reference(std::string_view text) {
    ReferenceSet r;
    bool have_version = false, have_case = false, have_source = false;
    // A repeated (statistic, seed) would silently double a replication: the sample would count
    // twice in the mean and would shrink the standard error by sqrt(2) without any new run behind
    // it. It is always a mistake (a re-parsed staging directory, a hand merge), so refuse it.
    std::set<std::pair<std::string, std::uint64_t>> seen_samples;
    std::set<std::string> seen_values;
    std::size_t lineno = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
        ++lineno;
        line = trim(line);
        if (line.empty() || line.front() == '#') continue;

        std::string_view rest = line;
        const auto kw = next_token(rest);
        if (!kw) return perr(lineno, "unterminated quoted token");
        if (*kw == "version") {
            const auto v = next_token(rest);
            if (!v) return perr(lineno, "version needs a number");
            const auto n = to_u64(*v);
            if (!n) return perr(lineno, "version '" + *v + "' is not a number");
            if (*n != static_cast<std::uint64_t>(kReferenceFormatVersion))
                return perr(lineno, "unsupported reference format version " + *v + " (expected " +
                                        std::to_string(kReferenceFormatVersion) + ")");
            r.version = kReferenceFormatVersion;
            have_version = true;
        } else if (*kw == "case") {
            const auto v = next_token(rest);
            if (!v) return perr(lineno, "case needs an id");
            r.case_id = *v;
            have_case = true;
        } else if (*kw == "source") {
            const auto v = next_token(rest);
            if (!v) return perr(lineno, "source needs a value (analytic|opnet)");
            auto k = reference_kind_from_string(*v);
            if (!k) return perr(lineno, k.error().message);
            r.kind = *k;
            have_source = true;
        } else if (*kw == "meta") {
            const auto k = next_token(rest);
            if (!k) return perr(lineno, "meta needs a key");
            r.meta.emplace_back(*k, std::string(trim(rest)));
        } else if (*kw == "value" || *kw == "sample") {
            if (!have_version) return perr(lineno, "data line before 'version'");
            const auto stat = next_token(rest);
            if (!stat)
                return perr(lineno, rest.starts_with("\"") ? "unterminated quoted token"
                                                           : *kw + " needs a statistic key");
            if (!stat_key_from_string(*stat))
                return perr(lineno, "'" + *stat + "' is not a statistic key (owner|name|reduction)");
            if (*kw == "value") {
                const auto v = next_token(rest);
                if (!v) return perr(lineno, "value needs a number");
                const auto d = to_double(*v);
                if (!d) return perr(lineno, "'" + *v + "' is not a finite number");
                if (!trim(rest).empty()) return perr(lineno, "trailing text after value");
                if (!seen_values.insert(*stat).second)
                    return perr(lineno, "a second 'value' line for statistic '" + *stat + "'");
                r.set_value(*stat, *d);
            } else {
                const auto seed = next_token(rest);
                const auto v = next_token(rest);
                if (!seed || !v) return perr(lineno, "sample needs a seed and a number");
                const auto s = to_u64(*seed);
                const auto d = to_double(*v);
                if (!s) return perr(lineno, "'" + *seed + "' is not a seed");
                if (!d) return perr(lineno, "'" + *v + "' is not a finite number");
                if (!trim(rest).empty()) return perr(lineno, "trailing text after sample");
                if (!seen_samples.insert({*stat, *s}).second)
                    return perr(lineno, "a second sample for statistic '" + *stat + "' and seed " + *seed +
                                            ": every sample must come from its own run");
                r.add_sample(*stat, *s, *d);
            }
        } else {
            return perr(lineno, "unknown keyword '" + *kw + "'");
        }
    }
    if (!have_version) return fail(Errc::Parse, "reference file has no 'version' line");
    if (!have_case) return fail(Errc::Parse, "reference file has no 'case' line");
    if (!have_source) return fail(Errc::Parse, "reference file has no 'source' line");
    return r;
}

Result<ReferenceSet> load_reference(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return fail(Errc::Io, "cannot read reference file " + file.string());
    std::ostringstream buf;
    buf << in.rdbuf();
    auto r = parse_reference(buf.str());
    if (!r) return fail(r.error().code, file.string() + ": " + r.error().message);
    return r;
}

std::string write_reference(const ReferenceSet& r) {
    std::string out;
    out += "# netlab validation reference numbers - see sim/docs/validation.md\n";
    out += "# Numbers only: no model, project or result file of the reference simulator ever enters\n";
    out += "# this repository. The meta lines below are the provenance of these numbers.\n";
    out += "version " + std::to_string(r.version) + "\n";
    out += "case " + r.case_id + "\n";
    out += "source " + std::string(to_string(r.kind)) + "\n";
    for (const auto& [k, v] : r.meta) out += "meta " + k + " " + v + "\n";
    for (const auto& [stat, e] : r.entries) {
        out += "\n";
        if (e.value) out += "value \"" + stat + "\" " + exact(*e.value) + "\n";
        std::vector<std::pair<std::uint64_t, double>> s = e.samples;
        std::stable_sort(s.begin(), s.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [seed, v] : s) out += "sample \"" + stat + "\" " + std::to_string(seed) + " " + exact(v) + "\n";
    }
    return out;
}

Result<void> save_reference(const ReferenceSet& r, const std::filesystem::path& file) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return fail(Errc::Io, "cannot write reference file " + file.string());
    const std::string text = write_reference(r);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) return fail(Errc::Io, "write failed for " + file.string());
    return {};
}

Result<SeriesSummary> reference_summary(const ReferenceEntry& e, double level) {
    if (e.samples.empty()) return fail(Errc::NotFound, "reference entry has no per-seed samples");
    std::vector<std::pair<std::uint64_t, double>> s = e.samples;
    std::stable_sort(s.begin(), s.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<double> v;
    v.reserve(s.size());
    for (const auto& [seed, x] : s) v.push_back(x);
    return summarize(v, level);
}

std::filesystem::path reference_file(const std::filesystem::path& root, const std::string& case_id, ReferenceKind kind) {
    return root / case_id / (std::string(to_string(kind)) + ".ref");
}

const ReferenceSet* ReferenceBundle::best_for(const std::string& stat) const {
    if (opnet && opnet->find(stat)) return &*opnet;
    if (analytic && analytic->find(stat)) return &*analytic;
    return nullptr;
}

Result<ReferenceBundle> load_reference_bundle(const std::filesystem::path& root, const std::string& case_id) {
    ReferenceBundle b;
    for (const ReferenceKind k : {ReferenceKind::Opnet, ReferenceKind::Analytic}) {
        const std::filesystem::path f = reference_file(root, case_id, k);
        std::error_code ec;
        if (!std::filesystem::exists(f, ec)) continue;
        auto r = load_reference(f);
        if (!r) return std::unexpected(r.error());
        if (r->case_id != case_id)
            return fail(Errc::Parse, f.string() + ": declares case '" + r->case_id + "', expected '" + case_id + "'");
        if (r->kind != k)
            return fail(Errc::Parse, f.string() + ": declares source '" + std::string(to_string(r->kind)) +
                                         "', expected '" + std::string(to_string(k)) + "'");
        for (const auto& [stat, e] : r->entries) {
            // Belt and braces around the rule in sim/docs/validation.md section 1: comparing one
            // run of theirs with a sample of ours measures the generators, not the models. The
            // verdict rule refuses it too (a single replication is inconclusive), but a reference
            // file that cannot produce a verdict is a defect in the file, so say so where it is
            // cheap to see.
            if (e.samples.size() == 1)
                return fail(Errc::Parse, f.string() + ": statistic '" + stat +
                                             "' carries a single sample; a reference sample needs at least two "
                                             "independent runs (or a 'value' line for a closed form)");
            // An analytic reference is a closed form: per-seed samples alone cannot stand in for
            // it, and the comparison path would silently ignore them (it only uses samples from a
            // captured reference), so refuse instead of comparing nothing.
            if (k == ReferenceKind::Analytic && !e.value && !e.samples.empty())
                return fail(Errc::Parse, f.string() + ": statistic '" + stat +
                                             "' has per-seed samples but no 'value' line; an analytic reference is a "
                                             "closed form and must state its value");
        }
        if (k == ReferenceKind::Opnet)
            b.opnet = std::move(*r);
        else
            b.analytic = std::move(*r);
    }
    return b;
}

}  // namespace netlab::validate
