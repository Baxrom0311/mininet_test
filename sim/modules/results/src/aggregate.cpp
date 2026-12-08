#include "netlab/results/aggregate.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "netlab/results/reader.hpp"

namespace netlab::results {

Result<std::vector<AggregateRow>> aggregate_scalars(std::span<const std::filesystem::path> run_dirs,
                                                    AggregateOptions opt) {
    if (run_dirs.empty()) return std::unexpected(Error{Errc::invalid_argument, "no run directories"});
    std::map<std::pair<std::string, std::string>, SampleStat> acc;
    for (const auto& d : run_dirs) {
        if (auto m = read_meta(d / "meta.bin"); !m) return std::unexpected(m.error());
        auto sr = ScalarReader::open(d / "scalars.bin");
        if (!sr) return std::unexpected(sr.error());
        if (!sr->complete() && !opt.allow_incomplete)
            return std::unexpected(Error{Errc::truncated, d.string() + ": scalars.bin " + sr->problem()});
        // last write per key wins within a run
        std::map<std::pair<std::string, std::string>, double> last;
        for (const auto& r : sr->records()) {
            if (r.kind == fmt::ScalarKind::histogram) continue;
            if (std::isnan(r.value)) continue;  // e.g. empty summary: no observation for this run
            last[{r.owner, r.name}] = r.value;
        }
        for (const auto& [k, v] : last) acc[k].add(v);
    }
    std::vector<AggregateRow> rows;
    rows.reserve(acc.size());
    for (const auto& [k, s] : acc) {
        AggregateRow row;
        row.owner = k.first;
        row.name = k.second;
        row.runs = static_cast<std::size_t>(s.count());
        row.min = s.min();
        row.max = s.max();
        row.ci = confidence_interval(s, opt.level);
        rows.push_back(std::move(row));
    }
    return rows;
}

}  // namespace netlab::results
