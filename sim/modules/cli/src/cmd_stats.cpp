// `netlab stats`: print and aggregate the contents of results run directories.
//
// Every listing is sorted by (owner, name) and, across several run directories, by the order the
// directories were given on the command line (--aggregate sorts them by their *resolved* path
// instead, so that the floating-point sum order cannot depend on how the command spelled them,
// and refuses two spellings of one run). Nothing here looks at the file system order, so the
// output of one invocation is reproducible byte for byte.
#include <algorithm>
#include <array>
#include <filesystem>
#include <ostream>
#include <string>
#include <vector>

#include "netlab/cli/commands.hpp"
#include "netlab/cli/format.hpp"
#include "netlab/cli/json.hpp"
#include "netlab/cli/run.hpp"
#include "netlab/results/aggregate.hpp"
#include "netlab/results/reader.hpp"

namespace netlab::cli {
namespace {

constexpr std::array<OptionSpec, 10> kStatsOptions{{
    {"filter", ArgType::Value, "PAT", "only statistics matching OWNER:NAME (globs, repeatable)"},
    {"vectors", ArgType::Flag, "", "list the sample series (vectors) instead of the scalars"},
    {"samples", ArgType::Value, "OWNER:NAME", "print every sample of one vector (exact names)"},
    {"aggregate", ArgType::Flag, "", "mean/stddev/confidence interval per scalar across the runs"},
    {"level", ArgType::Value, "L", "confidence level for --aggregate (default 0.95)"},
    {"allow-incomplete", ArgType::Flag, "", "tolerate a damaged tail in scalars.bin"},
    {"verify", ArgType::Flag, "", "check the CRC of every vector chunk that is read"},
    {"meta", ArgType::Flag, "", "print the run metadata (run id, seed, configuration hash)"},
    {"format", ArgType::Value, "F", "output format: text (default), csv or json"},
    {"help", ArgType::Flag, "", "show this help"},
}};

std::string stats_help() {
    std::string out =
        "usage: netlab stats <run_dir>... [options]\n"
        "\n"
        "Prints the scalars of one or more results run directories (as written by 'netlab run'),\n"
        "their sample series, or an aggregation across runs. Rows are sorted by (owner, name).\n"
        "\n"
        "options:\n";
    out += format_options(kStatsOptions);
    out +=
        "\n"
        "exit codes: 0 ok, 2 usage, 5 a run directory could not be read.\n";
    return out;
}

std::string_view kind_name(results::fmt::ScalarKind k) {
    switch (k) {
        case results::fmt::ScalarKind::f64: return "f64";
        case results::fmt::ScalarKind::i64: return "i64";
        case results::fmt::ScalarKind::summary: return "summary";
        case results::fmt::ScalarKind::histogram: return "histogram";
    }
    return "?";
}

struct Selection {
    std::vector<StatPattern> filters;
    bool matches(std::string_view owner, std::string_view name) const {
        if (filters.empty()) return true;
        // stat_matches, not StatPattern::matches: the same selection syntax as `run --stats`.
        return std::any_of(filters.begin(), filters.end(),
                           [&](const StatPattern& p) { return stat_matches(p, owner, name); });
    }
};

double scalar_value(const results::ScalarRecord& r) {
    if (r.kind == results::fmt::ScalarKind::i64) return static_cast<double>(r.int_value);
    if (r.kind == results::fmt::ScalarKind::summary && r.stat) return r.stat->mean();
    return r.value;
}

// A column of the output table. `numeric` decides how JSON renders it: a numeric column becomes
// a JSON number (or null when the cell is empty, or a string for nan/inf, which JSON cannot
// express), a text column always becomes a string - so a statistic owner called "42" stays a
// string while a count stays a number.
struct Column {
    std::string name;
    bool numeric = false;
};

std::vector<std::string> column_names(std::span<const Column> cols) {
    std::vector<std::string> out;
    out.reserve(cols.size());
    for (const auto& c : cols) out.push_back(c.name);
    return out;
}

void emit_rows(OutputFormat format, std::span<const Column> cols,
               std::span<const std::vector<std::string>> rows, Streams& io) {
    const auto header = column_names(cols);
    switch (format) {
        case OutputFormat::Csv:
            io.out << csv_row(header);
            for (const auto& r : rows) io.out << csv_row(r);
            break;
        case OutputFormat::Text:
            io.out << text_table(header, rows);
            break;
        case OutputFormat::Json: {
            JsonWriter j;
            j.begin_array();
            for (const auto& r : rows) {
                j.begin_object();
                for (std::size_t c = 0; c < cols.size(); ++c) {
                    const std::string cell = c < r.size() ? r[c] : std::string();
                    j.key(cols[c].name);
                    if (!cols[c].numeric) {
                        j.value(cell);
                    } else if (cell.empty()) {
                        j.null();
                    } else if (cell == "nan" || cell == "inf" || cell == "-inf") {
                        j.value(cell);
                    } else {
                        j.raw_number(cell);
                    }
                }
                j.end_object();
            }
            j.end_array();
            io.out << j.str();
            break;
        }
    }
}

// --- the four modes ----------------------------------------------------------------------------

Result<void> print_meta(std::span<const std::string> dirs, OutputFormat format, Streams& io) {
    const std::vector<Column> header{{"run", false}, {"run_id", true}, {"seed", true},
                                     {"config_hash", true}, {"schema_version", true}};
    std::vector<std::vector<std::string>> rows;
    for (const auto& d : dirs) {
        auto meta = results::read_meta(std::filesystem::path(d) / "meta.bin");
        if (!meta) return fail(ExitCode::ResultsError, d + ": " + meta.error().message);
        rows.push_back({d, fmt_u64(meta->run_id), fmt_u64(meta->seed), fmt_u64(meta->config_hash),
                        fmt_u64(meta->schema_version)});
    }
    emit_rows(format, header, rows, io);
    return {};
}

Result<void> print_scalars(std::span<const std::string> dirs, const Selection& sel, bool allow_incomplete,
                           OutputFormat format, Streams& io) {
    const bool many = dirs.size() > 1;
    std::vector<Column> header;
    if (many) header.push_back({"run", false});
    header.push_back({"owner", false});
    header.push_back({"name", false});
    header.push_back({"kind", false});
    for (const char* h : {"value", "count", "min", "max", "mean", "stddev"}) header.push_back({h, true});
    std::vector<std::vector<std::string>> rows;
    for (const auto& d : dirs) {
        auto reader = results::ScalarReader::open(std::filesystem::path(d) / "scalars.bin");
        if (!reader) return fail(ExitCode::ResultsError, d + ": " + reader.error().message);
        if (!reader->complete() && !allow_incomplete)
            return fail(ExitCode::ResultsError,
                        d + "/scalars.bin: " + reader->problem() + " (use --allow-incomplete to read it anyway)");
        std::vector<const results::ScalarRecord*> recs;
        for (const auto& r : reader->records())
            if (sel.matches(r.owner, r.name)) recs.push_back(&r);
        std::stable_sort(recs.begin(), recs.end(), [](const auto* a, const auto* b) {
            return a->owner != b->owner ? a->owner < b->owner : a->name < b->name;
        });
        for (const auto* r : recs) {
            std::vector<std::string> row;
            if (many) row.push_back(d);
            row.emplace_back(r->owner);
            row.emplace_back(r->name);
            row.emplace_back(kind_name(r->kind));
            row.push_back(fmt_double(scalar_value(*r)));
            if (r->stat) {
                row.push_back(fmt_u64(r->stat->count()));
                row.push_back(fmt_double(r->stat->min()));
                row.push_back(fmt_double(r->stat->max()));
                row.push_back(fmt_double(r->stat->mean()));
                row.push_back(fmt_double(r->stat->stddev()));
            } else if (r->histogram) {
                row.push_back(fmt_u64(r->histogram->total()));
                row.push_back(fmt_double(r->histogram->edges().front()));
                row.push_back(fmt_double(r->histogram->edges().back()));
                row.emplace_back("");
                row.emplace_back("");
            } else {
                row.insert(row.end(), 5, std::string());
            }
            rows.push_back(std::move(row));
        }
    }
    emit_rows(format, header, rows, io);
    return {};
}

Result<void> print_vectors(std::span<const std::string> dirs, const Selection& sel, bool verify,
                           OutputFormat format, Streams& io) {
    const bool many = dirs.size() > 1;
    std::vector<Column> header;
    if (many) header.push_back({"run", false});
    header.push_back({"owner", false});
    header.push_back({"name", false});
    for (const char* h : {"samples", "t_first", "t_last", "min", "max", "mean", "stddev"})
        header.push_back({h, true});
    header.push_back({"complete", false});
    std::vector<std::vector<std::string>> rows;
    for (const auto& d : dirs) {
        auto run = results::RunReader::open(d);
        if (!run) return fail(ExitCode::ResultsError, d + ": " + run.error().message);
        for (const auto& info : run->vectors()) {  // already sorted by (owner, name)
            if (!sel.matches(info.owner, info.name)) continue;
            results::OpenOptions oo;
            oo.verify_crc = verify;
            auto vec = run->open_vector(info.owner, info.name, oo);
            if (!vec) return fail(ExitCode::ResultsError, d + ": " + info.owner + ":" + info.name + ": " + vec.error().message);
            const auto s = vec->summary();
            std::vector<std::string> row;
            if (many) row.push_back(d);
            row.emplace_back(info.owner);
            row.emplace_back(info.name);
            row.push_back(fmt_u64(s.count));
            row.push_back(fmt_double(SimTime::from_ps(s.t_min_ps).seconds()));
            row.push_back(fmt_double(SimTime::from_ps(s.t_max_ps).seconds()));
            row.push_back(fmt_double(s.v_min));
            row.push_back(fmt_double(s.v_max));
            row.push_back(fmt_double(s.mean));
            row.push_back(fmt_double(s.stddev));
            row.emplace_back(vec->complete() ? "yes" : "no");
            rows.push_back(std::move(row));
        }
    }
    emit_rows(format, header, rows, io);
    return {};
}

Result<void> print_samples(std::span<const std::string> dirs, std::string_view selector, bool verify,
                           OutputFormat format, Streams& io) {
    const auto colon = selector.find(':');
    if (colon == std::string_view::npos)
        return fail(ExitCode::Usage, "--samples needs OWNER:NAME (the exact statistic owner and name)");
    const std::string owner(selector.substr(0, colon));
    const std::string name(selector.substr(colon + 1));
    const bool many = dirs.size() > 1;
    std::vector<Column> header;
    if (many) header.push_back({"run", false});
    header.push_back({"time_s", true});
    header.push_back({"value", true});
    std::vector<std::vector<std::string>> rows;
    for (const auto& d : dirs) {
        auto run = results::RunReader::open(d);
        if (!run) return fail(ExitCode::ResultsError, d + ": " + run.error().message);
        results::OpenOptions oo;
        oo.verify_crc = verify;
        auto vec = run->open_vector(owner, name, oo);
        if (!vec) return fail(ExitCode::ResultsError, d + ": " + owner + ":" + name + ": " + vec.error().message);
        vec->for_each([&](std::int64_t t_ps, double v) {
            std::vector<std::string> row;
            if (many) row.push_back(d);
            row.push_back(fmt_double(SimTime::from_ps(t_ps).seconds()));
            row.push_back(fmt_double(v));
            rows.push_back(std::move(row));
        });
    }
    emit_rows(format, header, rows, io);
    return {};
}

Result<void> print_aggregate(std::span<const std::string> dirs, const Selection& sel, double level,
                             bool allow_incomplete, OutputFormat format, Streams& io) {
    // Sorted, not in command-line order: the aggregation sums the per-run values into a running
    // mean, so the order of the inputs shows up in the last bits of every number it prints.
    // Sorting the *spellings* was not enough - `out/seed-4` and `./out/seed-4` are the same run
    // and sort differently - so the key is the resolved path, and two spellings of one run
    // directory are refused rather than counted as two independent observations (which would
    // report a confidence interval of width zero from a single run).
    struct Input {
        std::string canonical;
        std::string given;
    };
    std::vector<Input> inputs;
    inputs.reserve(dirs.size());
    for (const auto& d : dirs) {
        std::error_code ec;
        const auto resolved = std::filesystem::weakly_canonical(std::filesystem::path(d), ec);
        inputs.push_back({ec ? d : resolved.string(), d});
    }
    std::sort(inputs.begin(), inputs.end(), [](const Input& a, const Input& b) {
        return a.canonical != b.canonical ? a.canonical < b.canonical : a.given < b.given;
    });
    for (std::size_t i = 1; i < inputs.size(); ++i)
        if (inputs[i].canonical == inputs[i - 1].canonical)
            return fail(ExitCode::Usage, "--aggregate: run directory '" + inputs[i].given +
                                             "' was given more than once (as '" + inputs[i - 1].given +
                                             "'); each run may contribute only one observation");
    std::vector<std::filesystem::path> paths;
    paths.reserve(inputs.size());
    for (const auto& in : inputs) paths.emplace_back(in.given);
    results::AggregateOptions ao;
    ao.level = level;
    ao.allow_incomplete = allow_incomplete;
    auto rowsv = results::aggregate_scalars(paths, ao);
    if (!rowsv) return fail(ExitCode::ResultsError, std::string("aggregate: ") + rowsv.error().message);

    const std::vector<Column> header{{"owner", false},     {"name", false},  {"runs", true},
                                     {"mean", true},       {"stddev", true}, {"ci_lo", true},
                                     {"ci_hi", true},      {"half_width", true}, {"min", true},
                                     {"max", true}};
    std::vector<std::vector<std::string>> rows;
    for (const auto& r : *rowsv) {
        if (!sel.matches(r.owner, r.name)) continue;
        rows.push_back({r.owner, r.name, fmt_u64(r.runs), fmt_double(r.ci.mean), fmt_double(r.ci.stddev),
                        fmt_double(r.ci.lo), fmt_double(r.ci.hi), fmt_double(r.ci.half_width), fmt_double(r.min),
                        fmt_double(r.max)});
    }
    emit_rows(format, header, rows, io);
    return {};
}

}  // namespace

ExitCode cmd_stats(std::span<const std::string_view> argv, const Registry&, Streams& io) {
    auto args = parse_args(argv, kStatsOptions);
    if (!args) {
        io.err << "netlab stats: " << args.error().message << "\nTry 'netlab stats --help'.\n";
        return ExitCode::Usage;
    }
    if (args->has("help")) {
        io.out << stats_help();
        return ExitCode::Ok;
    }
    if (args->positionals().empty()) {
        io.err << "netlab stats: expected at least one run directory\nTry 'netlab stats --help'.\n";
        return ExitCode::Usage;
    }
    // An empty argument would resolve against the working directory ("" / "scalars.bin" is the
    // relative path "scalars.bin"), i.e. it would read a run directory nobody named. The tool
    // takes no implicit input, and such a row could not be attributed in the `run` column either.
    for (const auto& d : args->positionals())
        if (d.empty()) {
            io.err << "netlab stats: empty run directory argument\nTry 'netlab stats --help'.\n";
            return ExitCode::Usage;
        }
    OutputFormat format = OutputFormat::Text;
    if (auto v = args->value("format"); v && !parse_output_format(*v, format)) {
        io.err << "netlab stats: --format must be text, csv or json\n";
        return ExitCode::Usage;
    }
    double level = 0.95;
    if (auto v = args->value("level")) {
        auto l = parse_double(*v);
        if (!l) {
            io.err << "netlab stats: --level: " << l.error().message << '\n';
            return ExitCode::Usage;
        }
        if (!(*l > 0.0 && *l < 1.0)) {
            io.err << "netlab stats: --level must be strictly between 0 and 1\n";
            return ExitCode::Usage;
        }
        level = *l;
    }
    Selection sel;
    for (const auto& f : args->values("filter")) sel.filters.push_back(StatPattern::parse(f));

    const auto& dirs = args->positionals();
    const bool verify = args->has("verify");
    const bool allow_incomplete = args->has("allow-incomplete");

    const int modes = static_cast<int>(args->has("meta")) + static_cast<int>(args->has("vectors")) +
                      static_cast<int>(args->value("samples").has_value()) + static_cast<int>(args->has("aggregate"));
    if (modes > 1) {
        io.err << "netlab stats: --meta, --vectors, --samples and --aggregate are mutually exclusive\n";
        return ExitCode::Usage;
    }

    Result<void> r = {};
    if (args->has("meta")) {
        r = print_meta(dirs, format, io);
    } else if (args->has("vectors")) {
        r = print_vectors(dirs, sel, verify, format, io);
    } else if (auto s = args->value("samples")) {
        r = print_samples(dirs, *s, verify, format, io);
    } else if (args->has("aggregate")) {
        r = print_aggregate(dirs, sel, level, allow_incomplete, format, io);
    } else {
        r = print_scalars(dirs, sel, allow_incomplete, format, io);
    }
    if (!r) {
        io.err << "netlab stats: " << r.error().message << '\n';
        return r.error().code;
    }
    return ExitCode::Ok;
}

}  // namespace netlab::cli
