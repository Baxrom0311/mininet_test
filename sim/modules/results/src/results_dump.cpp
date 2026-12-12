// results_dump: inspect run directories written by netlab::results.
//   results_dump [--json] [--verify] [--samples N] <run_dir>          meta + scalars + vector summaries
//   results_dump [--json] --aggregate [--level L] <run_dir> <run_dir>...   mean/stddev/CI per scalar
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "netlab/core/time.hpp"
#include "netlab/results/aggregate.hpp"
#include "netlab/results/reader.hpp"

using namespace netlab::results;

namespace {
std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (char ch : s) {
        auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') { o += '\\'; o += static_cast<char>(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
    return o + "\"";
}
std::string jnum(double v) {
    if (!std::isfinite(v)) return "null";
    char b[40];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
std::string tnum(double v) {
    char b[40];
    std::snprintf(b, sizeof b, "%.10g", v);
    return b;
}
const char* kind_name(fmt::ScalarKind k) {
    switch (k) {
        case fmt::ScalarKind::f64: return "f64";
        case fmt::ScalarKind::i64: return "i64";
        case fmt::ScalarKind::summary: return "summary";
        case fmt::ScalarKind::histogram: return "histogram";
    }
    return "?";
}

int usage() {
    std::fprintf(stderr,
                 "usage: results_dump [--json] [--verify] [--samples N] <run_dir>\n"
                 "       results_dump [--json] --aggregate [--level L] <run_dir>...\n");
    return 2;
}

int dump_aggregate(const std::vector<std::filesystem::path>& dirs, double level, bool json) {
    AggregateOptions opt;
    opt.level = level;
    auto rows = aggregate_scalars(dirs, opt);
    if (!rows) { std::fprintf(stderr, "error: %s\n", rows.error().message.c_str()); return 1; }
    if (json) {
        std::printf("{\"runs\":%zu,\"level\":%s,\"scalars\":[", dirs.size(), jnum(level).c_str());
        bool first = true;
        for (const auto& r : *rows) {
            std::printf("%s{\"owner\":%s,\"name\":%s,\"n\":%zu,\"mean\":%s,\"stddev\":%s,\"ci_half_width\":%s,\"ci_lo\":%s,\"ci_hi\":%s,\"min\":%s,\"max\":%s}",
                        first ? "" : ",", jstr(r.owner).c_str(), jstr(r.name).c_str(), r.runs, jnum(r.ci.mean).c_str(),
                        jnum(r.ci.stddev).c_str(), jnum(r.ci.half_width).c_str(), jnum(r.ci.lo).c_str(),
                        jnum(r.ci.hi).c_str(), jnum(r.min).c_str(), jnum(r.max).c_str());
            first = false;
        }
        std::printf("]}\n");
    } else {
        std::printf("# %zu runs, %.0f%% confidence\n", dirs.size(), level * 100);
        std::printf("%-24s %-32s %4s %14s %14s %14s\n", "owner", "name", "n", "mean", "stddev", "ci_half");
        for (const auto& r : *rows)
            std::printf("%-24s %-32s %4zu %14s %14s %14s\n", r.owner.c_str(), r.name.c_str(), r.runs,
                        tnum(r.ci.mean).c_str(), tnum(r.ci.stddev).c_str(), tnum(r.ci.half_width).c_str());
    }
    return 0;
}

int dump_run(const std::filesystem::path& dir, bool json, bool verify, std::uint64_t samples) {
    auto run = RunReader::open(dir);
    if (!run) { std::fprintf(stderr, "error: %s\n", run.error().message.c_str()); return 1; }
    int rc = 0;
    const auto& m = run->meta();
    const auto& sc = run->scalars();
    if (!sc.complete()) std::fprintf(stderr, "warning: scalars.bin damaged tail: %s\n", sc.problem().c_str());

    if (json) std::printf("{\"meta\":{\"run_id\":%llu,\"seed\":%llu,\"config_hash\":%llu,\"schema_version\":%u},\"scalars\":[",
                          static_cast<unsigned long long>(m.run_id), static_cast<unsigned long long>(m.seed),
                          static_cast<unsigned long long>(m.config_hash), m.schema_version);
    else std::printf("run_id=%llu seed=%llu config_hash=0x%016llx schema=%u\n[scalars]\n",
                     static_cast<unsigned long long>(m.run_id), static_cast<unsigned long long>(m.seed),
                     static_cast<unsigned long long>(m.config_hash), m.schema_version);

    bool first = true;
    for (const auto& r : sc.records()) {
        if (json) {
            std::printf("%s{\"owner\":%s,\"name\":%s,\"kind\":\"%s\"", first ? "" : ",", jstr(r.owner).c_str(),
                        jstr(r.name).c_str(), kind_name(r.kind));
            if (r.kind == fmt::ScalarKind::i64) std::printf(",\"value\":%lld", static_cast<long long>(r.int_value));
            else if (r.kind == fmt::ScalarKind::f64) std::printf(",\"value\":%s", jnum(r.value).c_str());
            else if (r.stat)
                std::printf(",\"count\":%llu,\"sum\":%s,\"min\":%s,\"max\":%s,\"mean\":%s,\"stddev\":%s",
                            static_cast<unsigned long long>(r.stat->count()), jnum(r.stat->sum()).c_str(),
                            jnum(r.stat->min()).c_str(), jnum(r.stat->max()).c_str(), jnum(r.stat->mean()).c_str(),
                            jnum(r.stat->stddev()).c_str());
            else if (r.histogram)
                std::printf(",\"bins\":%zu,\"total\":%llu,\"underflow\":%llu,\"overflow\":%llu", r.histogram->bins(),
                            static_cast<unsigned long long>(r.histogram->total()),
                            static_cast<unsigned long long>(r.histogram->underflow()),
                            static_cast<unsigned long long>(r.histogram->overflow()));
            std::printf("}");
        } else {
            std::printf("  %s :: %s [%s] ", r.owner.c_str(), r.name.c_str(), kind_name(r.kind));
            if (r.kind == fmt::ScalarKind::i64) std::printf("%lld\n", static_cast<long long>(r.int_value));
            else if (r.kind == fmt::ScalarKind::f64) std::printf("%s\n", tnum(r.value).c_str());
            else if (r.stat)
                std::printf("n=%llu mean=%s min=%s max=%s sd=%s\n", static_cast<unsigned long long>(r.stat->count()),
                            tnum(r.stat->mean()).c_str(), tnum(r.stat->min()).c_str(), tnum(r.stat->max()).c_str(),
                            tnum(r.stat->stddev()).c_str());
            else if (r.histogram)
                std::printf("bins=%zu total=%llu under=%llu over=%llu\n", r.histogram->bins(),
                            static_cast<unsigned long long>(r.histogram->total()),
                            static_cast<unsigned long long>(r.histogram->underflow()),
                            static_cast<unsigned long long>(r.histogram->overflow()));
        }
        first = false;
    }
    if (json) std::printf("],\"vectors\":["); else std::printf("[vectors]\n");

    first = true;
    for (const auto& vi : run->vectors()) {
        auto v = VectorReader::open(vi.path, OpenOptions{verify});
        if (!v) { std::fprintf(stderr, "error: %s\n", v.error().message.c_str()); rc = 1; continue; }
        if (verify) if (auto ok = v->verify(); !ok) { std::fprintf(stderr, "verify failed: %s: %s\n", vi.path.c_str(), ok.error().message.c_str()); rc = 1; }
        auto s = v->summary();
        if (json) {
            // `no_value` is the rows that carry no value (the opening row of an object-attached
            // statistic with none at the run's start); min/max/mean/stddev are over the rest.
            std::printf("%s{\"owner\":%s,\"name\":%s,\"count\":%llu,\"no_value\":%llu,\"complete\":%s,\"t_min_s\":%s,\"t_max_s\":%s,\"min\":%s,\"max\":%s,\"mean\":%s,\"stddev\":%s",
                        first ? "" : ",", jstr(v->owner()).c_str(), jstr(v->name()).c_str(),
                        static_cast<unsigned long long>(s.count),
                        static_cast<unsigned long long>(s.no_value), v->complete() ? "true" : "false",
                        jnum(netlab::SimTime::from_ps(s.t_min_ps).seconds()).c_str(),
                        jnum(netlab::SimTime::from_ps(s.t_max_ps).seconds()).c_str(), jnum(s.v_min).c_str(),
                        jnum(s.v_max).c_str(), jnum(s.mean).c_str(), jnum(s.stddev).c_str());
            if (samples) {
                std::printf(",\"samples\":[");
                for (std::uint64_t i = 0; i < std::min<std::uint64_t>(samples, v->size()); ++i) {
                    auto [t, x] = v->at(i);
                    std::printf("%s[%s,%s]", i ? "," : "", jnum(netlab::SimTime::from_ps(t).seconds()).c_str(), jnum(x).c_str());
                }
                std::printf("]");
            }
            std::printf("}");
        } else {
            char nv[48] = "";
            if (s.no_value)
                std::snprintf(nv, sizeof(nv), " (%llu without a value)", static_cast<unsigned long long>(s.no_value));
            std::printf("  %s :: %s n=%llu%s%s t=[%s,%s]s min=%s max=%s mean=%s sd=%s\n", v->owner().c_str(),
                        v->name().c_str(), static_cast<unsigned long long>(s.count), nv,
                        v->complete() ? "" : " (TRUNCATED)",
                        tnum(netlab::SimTime::from_ps(s.t_min_ps).seconds()).c_str(),
                        tnum(netlab::SimTime::from_ps(s.t_max_ps).seconds()).c_str(), tnum(s.v_min).c_str(),
                        tnum(s.v_max).c_str(), tnum(s.mean).c_str(), tnum(s.stddev).c_str());
            for (std::uint64_t i = 0; i < std::min<std::uint64_t>(samples, v->size()); ++i) {
                auto [t, x] = v->at(i);
                std::printf("    %s %s\n", tnum(netlab::SimTime::from_ps(t).seconds()).c_str(), tnum(x).c_str());
            }
        }
        first = false;
    }
    if (json) std::printf("]}\n");
    return rc;
}
}  // namespace

int main(int argc, char** argv) {
    bool json = false, verify = false, aggregate = false;
    double level = 0.95;
    std::uint64_t samples = 0;
    std::vector<std::filesystem::path> dirs;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--json") json = true;
        else if (a == "--verify") verify = true;
        else if (a == "--aggregate") aggregate = true;
        else if (a == "--samples" && i + 1 < argc) samples = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--level" && i + 1 < argc) level = std::strtod(argv[++i], nullptr);
        else if (!a.empty() && a[0] == '-') return usage();
        else dirs.emplace_back(a);
    }
    if (dirs.empty()) return usage();
    if (aggregate) return dump_aggregate(dirs, level, json);
    if (dirs.size() != 1) return usage();
    return dump_run(dirs[0], json, verify, samples);
}
