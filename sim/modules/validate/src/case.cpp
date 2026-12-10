#include "netlab/validate/case.hpp"

#include "netlab/validate/opnet_export.hpp"

#include <algorithm>
#include <set>

namespace netlab::validate {

double param_or(const Params& p, const std::string& key, double fallback) {
    const auto it = p.find(key);
    return it == p.end() ? fallback : it->second;
}

Result<double> param(const Params& p, const std::string& key) {
    const auto it = p.find(key);
    if (it == p.end()) return fail(Errc::InvalidArgument, "missing case parameter '" + key + "'");
    return it->second;
}

std::size_t longest_arithmetic_run(const std::vector<std::uint64_t>& seeds) {
    if (seeds.size() < 3) return seeds.size() < 2 ? 0 : 1;
    // Unsigned wrap-around arithmetic on purpose: the differences are taken in the list's own
    // order, and a descending ladder is as much a ladder as an ascending one.
    std::size_t run = 1, best = 1;
    for (std::size_t i = 2; i < seeds.size(); ++i) {
        run = (seeds[i] - seeds[i - 1]) == (seeds[i - 1] - seeds[i - 2]) ? run + 1 : 1;
        best = std::max(best, run);
    }
    return best;
}

bool seeds_contain_arithmetic_run(const std::vector<std::uint64_t>& seeds, std::size_t min_run) {
    return longest_arithmetic_run(seeds) >= min_run;
}

std::string_view to_string(CaseState s) {
    switch (s) {
        case CaseState::Ready: return "ready";
        case CaseState::Pending: return "pending";
    }
    return "pending";
}

Window ValidationCase::window() const {
    return Window{SimTime::from_seconds(warmup_s), SimTime::from_seconds(duration_s)};
}

const StatTarget* ValidationCase::find_stat(const std::string& key) const {
    for (const auto& s : stats)
        if (s.key.to_string() == key) return &s;
    return nullptr;
}

Result<void> ValidationCase::validate() const {
    if (id.empty()) return fail(Errc::InvalidArgument, "case has no id");
    for (char ch : id)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-'))
            return fail(Errc::InvalidArgument, "case id '" + id + "' must match [a-z0-9-]+");
    if (title.empty()) return fail(Errc::InvalidArgument, "case '" + id + "' has no title");
    if (stats.empty()) return fail(Errc::InvalidArgument, "case '" + id + "' compares no statistic");
    if (!(level > 0 && level < 1)) return fail(Errc::InvalidArgument, "case '" + id + "': confidence level must be in (0,1)");
    if (state == CaseState::Pending) {
        if (blocked_by.empty())
            return fail(Errc::InvalidArgument, "pending case '" + id + "' must say what blocks it");
    } else {
        if (seeds.size() < 2)
            return fail(Errc::InvalidArgument, "case '" + id + "' needs at least two seeds (a single run proves nothing)");
        std::set<std::uint64_t> uniq(seeds.begin(), seeds.end());
        if (uniq.size() != seeds.size()) return fail(Errc::InvalidArgument, "case '" + id + "' repeats a seed");
        // The lattice gate. It binds only a case with a reference scenario, and the reason it
        // binds there and not everywhere is itself measured: our own generator is xoshiro256**
        // seeded through splitmix64, whose first draw over an arithmetic seed list shows no
        // lattice at all (checked by tests/test_cases.cpp over the very list that latticed the
        // reference side), while the reference simulator's first draw is affine in the seed.
        if (!opnet_scenario.empty() && seeds_arithmetic_ok.empty() && seeds_contain_arithmetic_run(seeds))
            return fail(Errc::InvalidArgument,
                        "case '" + id + "' has a reference scenario and " +
                            std::to_string(longest_arithmetic_run(seeds) + 1) +
                            " of its seeds on one arithmetic ladder: the "
                            "reference simulator's first draw is affine in the seed, so such a list gives a "
                            "lattice of draws instead of independent replications (sim/docs/validation.md "
                            "section 12.1). Use a list with no arithmetic structure, or set "
                            "seeds_arithmetic_ok to the reason it cannot matter for this case");
        if (!(duration_s > warmup_s))
            return fail(Errc::InvalidArgument, "case '" + id + "': duration must exceed the warm-up");
        if (warmup_s < 0) return fail(Errc::InvalidArgument, "case '" + id + "': negative warm-up");
        if (partitions == 0 || threads == 0)
            return fail(Errc::InvalidArgument, "case '" + id + "': partitions and threads must be >= 1");
        if (model.kind == ModelKind::Builtin && model.builder.empty())
            return fail(Errc::InvalidArgument, "case '" + id + "' names no builder");
        if (model.kind == ModelKind::Nlm && model.nlm_path.empty())
            return fail(Errc::InvalidArgument, "case '" + id + "' names no .nlm file");
    }
    // A simulation attribute goes onto the batch runner's command line as -"name" "value", and
    // that text is handed to cmd.exe, so every character that could end the argument or start a
    // second command is refused outright. '=' and ';' additionally separate the items on the way
    // to fetch_reference.sh.
    std::set<std::string> attr_names;
    for (const auto& [attr_name, attr_value] : opnet_sim_attrs) {
        if (attr_name.empty())
            return fail(Errc::InvalidArgument, "case '" + id + "': a simulation attribute with an empty name");
        if (!attr_names.insert(attr_name).second)
            return fail(Errc::InvalidArgument, "case '" + id + "': simulation attribute '" + attr_name +
                                                   "' is set twice (the runner would keep only the last)");
        static constexpr std::string_view kBadChars = "\"\\&|<>^%;=\r\n\t";
        for (const std::string* part : {&attr_name, &attr_value}) {
            if (part->find_first_of(kBadChars) != std::string::npos)
                return fail(Errc::InvalidArgument,
                            "case '" + id + "': simulation attribute '" + attr_name +
                                "' contains a character that cannot survive the batch runner's command line");
        }
    }
    std::set<std::string> keys;
    for (const auto& s : stats) {
        const std::string k = s.key.to_string();
        if (!keys.insert(k).second) return fail(Errc::InvalidArgument, "case '" + id + "' lists '" + k + "' twice");
        if (s.key.owner.empty() || s.key.name.empty())
            return fail(Errc::InvalidArgument, "case '" + id + "': statistic with an empty owner or name");
        // The statistic key is a single '|'-separated token in reference files and reports, and a
        // quoted token in reference files, so these three characters would make a case's own data
        // unparseable.
        if (s.key.owner.find('|') != std::string::npos || s.key.name.find('|') != std::string::npos)
            return fail(Errc::InvalidArgument, "case '" + id + "': statistic owner/name must not contain '|'");
        if (s.key.owner.find('"') != std::string::npos || s.key.name.find('"') != std::string::npos)
            return fail(Errc::InvalidArgument, "case '" + id + "': statistic owner/name must not contain '\"'");
        if (s.key.owner.find_first_of("\r\n") != std::string::npos ||
            s.key.name.find_first_of("\r\n") != std::string::npos)
            return fail(Errc::InvalidArgument, "case '" + id + "': statistic owner/name must be one line");
        if (!s.band.declared())
            return fail(Errc::InvalidArgument, "case '" + id + "': statistic '" + k + "' has no equivalence band");
        if (s.band.absolute < 0 || s.band.relative < 0)
            return fail(Errc::InvalidArgument, "case '" + id + "': negative equivalence band for '" + k + "'");
        // A reference-side pattern that selects everything cannot be captured: the converter was
        // measured to abort when asked for every vector, and a pattern matching more than one
        // statistic is refused by build_reference() anyway. Catching it here means a case can
        // never be written that way, instead of failing after a run has been paid for.
        if (s.opnet_unreachable) {
            if (!s.opnet_pattern.empty())
                return fail(Errc::InvalidArgument, "case '" + id + "': statistic '" + k +
                                                       "' is marked unreachable on the reference side but still "
                                                       "declares a pattern");
            if (s.comment.empty())
                return fail(Errc::InvalidArgument, "case '" + id + "': statistic '" + k +
                                                       "' is marked unreachable on the reference side without saying "
                                                       "why");
            if (s.derived)
                return fail(Errc::InvalidArgument, "case '" + id + "': statistic '" + k +
                                                       "' cannot be both harness-derived and unreachable");
        }
        // A statistic with no closed form has to say why, and it has to be comparable against the
        // reference simulator - otherwise it could never reach a verdict at all.
        if (s.no_closed_form) {
            if (s.comment.empty())
                return fail(Errc::InvalidArgument, "case '" + id + "': statistic '" + k +
                                                       "' says it has no closed form without saying why");
            if (s.derived || s.opnet_unreachable || s.opnet_pattern.empty())
                return fail(Errc::InvalidArgument,
                            "case '" + id + "': statistic '" + k +
                                "' has neither a closed form nor a reachable counterpart on the reference side, "
                                "so nothing could ever compare it");
        }
        if (!s.opnet_pattern.empty() && pattern_selects_everything(s.opnet_pattern))
            return fail(Errc::InvalidArgument,
                        "case '" + id + "': the reference-side pattern '" + s.opnet_pattern + "' for '" + k +
                            "' selects every statistic; name the statistic (the converter aborts on a "
                            "match-everything selection)");
    }
    return {};
}

Result<void> CaseCatalogue::add(ValidationCase c) {
    if (auto r = c.validate(); !r) return r;
    if (find(c.id)) return fail(Errc::InvalidArgument, "duplicate case id '" + c.id + "'");
    const auto at = std::lower_bound(cases_.begin(), cases_.end(), c.id,
                                     [](const ValidationCase& a, const std::string& id) { return a.id < id; });
    cases_.insert(at, std::move(c));
    return {};
}

const ValidationCase* CaseCatalogue::find(const std::string& id) const {
    const auto at = std::lower_bound(cases_.begin(), cases_.end(), id,
                                     [](const ValidationCase& a, const std::string& want) { return a.id < want; });
    if (at == cases_.end() || at->id != id) return nullptr;
    return &*at;
}

}  // namespace netlab::validate
