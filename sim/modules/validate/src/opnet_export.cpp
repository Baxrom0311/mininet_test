#include "netlab/validate/opnet_export.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <ios>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <cstdio>
#include <sstream>

namespace netlab::validate {
namespace {

constexpr std::string_view kMagic = "#!netlab-opnet-export";

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::optional<double> to_double(std::string_view s) {
    s = trim(s);
    if (s.empty()) return std::nullopt;
    double v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return std::nullopt;
    if (!std::isfinite(v)) return std::nullopt;
    return v;
}

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        out.push_back(text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return out;
}

std::vector<std::string_view> split_tabs(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    for (;;) {
        const std::size_t tab = line.find('\t', pos);
        if (tab == std::string_view::npos) {
            out.push_back(line.substr(pos));
            break;
        }
        out.push_back(line.substr(pos, tab - pos));
        pos = tab + 1;
    }
    return out;
}

std::unexpected<Error> perr(std::size_t line, std::string what) {
    return fail(Errc::Parse, "line " + std::to_string(line) + ": " + std::move(what));
}

// The two format strings have different vocabularies and the converter rejects a letter that does
// not belong to the one it is reading. `vector_data_format` names the per-statistic preamble lines
// and accepts nine letters; everything numeric (and the space filler) belongs to
// `vector_header_format` alone. Accepting the union would let us parse a staging file the
// converter could never have produced, and silently ignore the letters it would not have printed.
constexpr std::string_view kDataFormatLetters = "HOSRFdha#";
constexpr std::string_view kHeaderFormatLetters = "HOSRFdha#tTmnM[]e-vs ";

bool is_known_format_letter(char c, ExportMode mode) {
    const std::string_view letters = mode == ExportMode::VectorData ? kDataFormatLetters : kHeaderFormatLetters;
    return letters.find(c) != std::string_view::npos;
}

// The converter labels every column of a summary export and every preamble line of a series
// export in its own words. The labels below were read off real exports (sim/docs/validation.md
// section 12, measured 2026-12-09) and the parsers check them, so a staging file whose body does
// not match its declared `#@format` is a parse error with a line number instead of a silently
// mis-assigned column. Two attested quirks: the object column of a *summary* export is labelled
// "Annotation", while the same letter in a *series* export is labelled "Object"; and the sample
// count is "# elements" in a summary and "Number of values" in a series.
//
// An empty label means "not attested on a real export": that cell is accepted unchecked rather
// than compared against a guess. Every letter our own export scripts pin (HOS#, HOSF#tT-vsmM) is
// attested, so in practice every column is checked.
struct FormatLabel {
    char letter;
    std::string_view data_label;
    std::string_view header_label;
};
constexpr FormatLabel kFormatLabels[] = {
    {'H', "Hierarchical name", "Hierarchical Name"},
    {'O', "Object", "Annotation"},
    {'S', "Statistic", "Statistic"},
    {'R', "Report", ""},
    {'F', "File", "File"},
    {'d', "Start date", ""},
    {'h', "Start time", ""},
    {'a', "Annotation", ""},
    {'#', "Number of values", "# elements"},
    {'t', "", "Min Time"},
    {'T', "", "Max Time"},
    {'m', "", "Min Val"},
    {'n', "", ""},
    {'M', "", "Max Val"},
    {'[', "", ""},
    {']', "", ""},
    {'e', "", ""},
    {'-', "", "Sample Mean"},
    {'v', "", "Variance"},
    {'s', "", "Standard Deviation"},
    {' ', "", ""},
};

std::string_view label_for(char letter, ExportMode mode) {
    for (const auto& l : kFormatLabels)
        if (l.letter == letter) return mode == ExportMode::VectorData ? l.data_label : l.header_label;
    return {};
}

// The series export writes its own two-column header above the samples.
constexpr std::string_view kSampleTimeLabel = "Sim time";
constexpr std::string_view kSampleValueLabel = "Value";
// MEASURED 2026-12-10: a probe-collected (bucketed) vector is a fixed grid of bucket times, and
// two of its rows carry a word where a number would be. The last grid point prints
// `<time><TAB>Vector end` instead of a value - it is the terminator, not a sample - and a bucket
// that received no data in its interval prints `<time><TAB>Undefined`. Both count towards the
// declared "Number of values", and the converter's own summary columns ignore the undefined
// buckets: the Sample Mean of the measured example equals the mean of its defined buckets alone to
// all 17 printed digits. Treating either word as a sample (or as the start of the next statistic)
// would corrupt every reduction, so they are recognised by name.
constexpr std::string_view kVectorEndValue = "Vector end";
constexpr std::string_view kUndefinedValue = "Undefined";

std::string quoted_text(std::string_view s) { return "'" + std::string(s) + "'"; }

// The help text qualifies F as "file name, required to display the following elements", so a
// header format that asks for numeric columns without F is one the converter would not honour.
bool header_format_has_numbers_without_file(std::string_view format) {
    constexpr std::string_view numeric = "tTmnM[]e-vs";
    return format.find('F') == std::string_view::npos &&
           format.find_first_of(numeric) != std::string_view::npos;
}

// Items of a dot-separated hierarchical name.
std::vector<std::string_view> split_items(std::string_view name) {
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    for (;;) {
        const std::size_t dot = name.find('.', pos);
        if (dot == std::string_view::npos) {
            out.push_back(name.substr(pos));
            break;
        }
        out.push_back(name.substr(pos, dot - pos));
        pos = dot + 1;
    }
    return out;
}

bool items_match(std::span<const std::string_view> pat, std::span<const std::string_view> name) {
    if (pat.size() != name.size()) return false;
    for (std::size_t i = 0; i < pat.size(); ++i)
        if (pat[i] != "*" && pat[i] != name[i]) return false;
    return true;
}

}  // namespace

std::string_view to_string(ExportMode m) {
    switch (m) {
        case ExportMode::VectorHeader: return "vector_header";
        case ExportMode::VectorData: return "vector_data";
        case ExportMode::ScalarText: return "scalar_text";
    }
    return "vector_header";
}

Result<ExportMode> export_mode_from_string(std::string_view s) {
    if (s == "vector_header") return ExportMode::VectorHeader;
    if (s == "vector_data") return ExportMode::VectorData;
    if (s == "scalar_text") return ExportMode::ScalarText;
    return fail(Errc::Parse, "unknown export mode '" + std::string(s) + "'");
}

bool hierarchical_match(std::string_view pattern, std::string_view name) {
    if (pattern.empty()) return false;
    const bool any_prefix = pattern.starts_with("...");
    const bool any_suffix = pattern.ends_with("...");
    std::string_view core = pattern;
    if (any_prefix) core.remove_prefix(3);
    if (any_suffix && core.size() >= 3) core.remove_suffix(3);
    core = trim(core);
    while (!core.empty() && core.front() == '.') core.remove_prefix(1);
    while (!core.empty() && core.back() == '.') core.remove_suffix(1);
    if (core.empty()) return true;  // "..." alone matches everything

    const std::vector<std::string_view> pat = split_items(core);
    const std::vector<std::string_view> nm = split_items(name);
    if (!any_prefix && !any_suffix) return items_match(pat, nm);
    if (pat.size() > nm.size()) return false;
    if (any_prefix && any_suffix) {
        for (std::size_t off = 0; off + pat.size() <= nm.size(); ++off)
            if (items_match(pat, std::span<const std::string_view>(nm).subspan(off, pat.size()))) return true;
        return false;
    }
    if (any_prefix)
        return items_match(pat, std::span<const std::string_view>(nm).subspan(nm.size() - pat.size(), pat.size()));
    return items_match(pat, std::span<const std::string_view>(nm).subspan(0, pat.size()));
}

bool pattern_selects_everything(std::string_view pattern) {
    std::string_view core = trim(pattern);
    if (core.starts_with("...")) core.remove_prefix(3);
    if (core.ends_with("...")) core.remove_suffix(3);
    while (!core.empty() && core.front() == '.') core.remove_prefix(1);
    while (!core.empty() && core.back() == '.') core.remove_suffix(1);
    if (core.empty()) return true;
    for (std::string_view item : split_items(core))
        if (item != "*") return false;
    return true;
}

Result<ExportHeader> parse_export_header(std::string_view text) {
    ExportHeader h;
    const auto lines = split_lines(text);
    bool magic = false, have_tool = false, have_mode = false;
    std::size_t format_line = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        std::string_view line = trim(lines[i]);
        if (line.empty()) continue;
        if (!magic) {
            if (!line.starts_with(kMagic))
                return fail(Errc::Parse, "not a netlab OPNET export staging file (first line must start with '" +
                                             std::string(kMagic) + "')");
            std::string_view v = trim(line.substr(kMagic.size()));
            int ver = 0;
            if (std::from_chars(v.data(), v.data() + v.size(), ver).ec != std::errc{})
                return perr(i + 1, "missing export format version after the magic");
            if (ver != kExportFormatVersion)
                return perr(i + 1, "unsupported export format version " + std::to_string(ver));
            h.version = ver;
            magic = true;
            continue;
        }
        if (!line.starts_with("#@")) {
            if (line.front() == '#') continue;
            break;  // body starts
        }
        std::string_view kv = trim(line.substr(2));
        const std::size_t sp = kv.find_first_of(" \t");
        const std::string key(kv.substr(0, sp));
        const std::string val(sp == std::string_view::npos ? std::string_view{} : trim(kv.substr(sp)));
        if (key == "tool") {
            h.tool = val;
            have_tool = true;
        } else if (key == "mode") {
            auto m = export_mode_from_string(val);
            if (!m) return perr(i + 1, m.error().message);
            h.mode = *m;
            have_mode = true;
        } else if (key == "format") {
            h.format = val;
            format_line = i + 1;
        } else if (key == "selection") {
            h.selection = val;
        } else if (key == "window") {
            const std::size_t sp2 = val.find_first_of(" \t");
            const auto a = to_double(val.substr(0, sp2));
            const auto b = sp2 == std::string::npos ? std::nullopt : to_double(trim(std::string_view(val).substr(sp2)));
            if (!a || !b) return perr(i + 1, "window needs two numbers (start and end, in seconds), got '" + val + "'");
            if (!(*b > *a)) return perr(i + 1, "window ends before it starts: '" + val + "'");
            h.window_start = *a;
            h.window_end = *b;
            h.has_window = true;
        } else if (key == "duration") {
            const auto d = to_double(val);
            if (!d) return perr(i + 1, "duration '" + val + "' is not a number of seconds");
            if (!(*d > 0.0)) return perr(i + 1, "duration must be positive, got '" + val + "'");
            h.duration = *d;
            h.has_duration = true;
        } else if (key == "net_name") {
            h.net_name = val;
        } else if (key == "command") {
            h.command = val;
        } else if (key == "date") {
            h.date = val;
        } else if (key == "seed") {
            std::uint64_t s = 0;
            if (std::from_chars(val.data(), val.data() + val.size(), s).ec != std::errc{})
                return perr(i + 1, "seed '" + val + "' is not a number");
            h.seed = s;
            h.has_seed = true;
        } else {
            h.extra.emplace_back(key, val);
        }
    }
    if (!magic) return fail(Errc::Parse, "empty export staging file");
    if (!have_tool) return fail(Errc::Parse, "export staging file has no '#@tool' line");
    if (!have_mode) return fail(Errc::Parse, "export staging file has no '#@mode' line");
    if (h.mode != ExportMode::ScalarText && h.format.empty())
        return fail(Errc::Parse, "export staging file has no '#@format' line (the column layout must be declared)");
    // The format can only be checked once the mode is known, so it happens here and not where the
    // line was read.
    for (char c : h.format)
        if (!is_known_format_letter(c, h.mode))
            return perr(format_line, std::string("column-format letter '") + c + "' does not belong to a " +
                                         std::string(to_string(h.mode)) + " export");
    if (h.mode == ExportMode::VectorHeader && header_format_has_numbers_without_file(h.format))
        return perr(format_line, "a header format that asks for numeric columns must also ask for 'F': the converter "
                                 "prints the numbers only after the file name");
    return h;
}

namespace {

// Assigns one column of a summary row according to a format letter.
Result<void> assign_header_column(VectorHeaderRow& row, char letter, std::string_view cell, std::size_t lineno) {
    const auto num = [&](std::optional<double>& dst) -> Result<void> {
        if (trim(cell).empty()) return Result<void>{};
        const auto v = to_double(cell);
        if (!v) return perr(lineno, std::string("column '") + letter + "': '" + std::string(cell) + "' is not a number");
        dst = *v;
        return Result<void>{};
    };
    switch (letter) {
        case ' ': return Result<void>{};  // filler column
        case 'H': row.hierarchical = std::string(trim(cell)); return Result<void>{};
        case 'O': row.object = std::string(trim(cell)); return Result<void>{};
        case 'S': row.statistic = std::string(trim(cell)); return Result<void>{};
        case 'R': row.report = std::string(trim(cell)); return Result<void>{};
        case 'F': row.file = std::string(trim(cell)); return Result<void>{};
        case 'd': row.date = std::string(trim(cell)); return Result<void>{};
        case 'h': row.time_of_day = std::string(trim(cell)); return Result<void>{};
        case 'a': row.annotation = std::string(trim(cell)); return Result<void>{};
        case '#': return num(row.count);
        case 't': return num(row.t_min);
        case 'T': return num(row.t_max);
        case 'm':
        case 'n': return num(row.v_min);  // the tool's help prints both letters for "min value"
        case 'M': return num(row.v_max);
        case '[': return num(row.first);
        case ']': return num(row.last);
        case 'e': return num(row.expected);
        case '-': return num(row.mean);
        case 'v': return num(row.variance);
        case 's': return num(row.stddev);
        default: return perr(lineno, std::string("unknown column-format letter '") + letter + "'");
    }
}

Result<void> parse_vector_header_body(const ExportHeader& h, const std::vector<std::string_view>& lines,
                                      std::size_t body_start, ExportDocument& doc) {
    // The real layout (measured, section 12 of sim/docs/validation.md): one row naming the
    // columns, then one row per statistic, separated and followed by empty lines. H, O and S are
    // only printed for the first file of a multi-file export, so an empty cell repeats the
    // previous row's value.
    std::string last_h, last_o, last_s;
    bool seen_columns = false;
    for (std::size_t i = body_start; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (trim(line).empty()) continue;
        if (trim(line).front() == '#' && !seen_columns) continue;
        const auto cells = split_tabs(line);
        if (cells.size() != h.format.size())
            return perr(i + 1, "row has " + std::to_string(cells.size()) + " columns, the declared format '" + h.format +
                                   "' describes " + std::to_string(h.format.size()));
        if (!seen_columns) {
            // The converter names its columns. Checking that row against the declared format is
            // what turns a format/layout mismatch into a named error at line 1 of the body rather
            // than into numbers read out of the wrong columns.
            for (std::size_t c = 0; c < cells.size(); ++c) {
                const std::string_view want = label_for(h.format[c], ExportMode::VectorHeader);
                if (want.empty()) continue;
                if (trim(cells[c]) != want)
                    return perr(i + 1, "column " + std::to_string(c + 1) + " of the column-header row is " +
                                           quoted_text(trim(cells[c])) + ", but letter '" + h.format[c] +
                                           "' of the declared format '" + h.format + "' labels it " + quoted_text(want));
            }
            seen_columns = true;
            continue;
        }
        VectorHeaderRow row;
        for (std::size_t c = 0; c < cells.size(); ++c)
            if (auto r = assign_header_column(row, h.format[c], cells[c], i + 1); !r) return r;
        if (row.hierarchical.empty()) row.hierarchical = last_h;
        if (row.object.empty()) row.object = last_o;
        if (row.statistic.empty()) row.statistic = last_s;
        last_h = row.hierarchical;
        last_o = row.object;
        last_s = row.statistic;
        if (row.hierarchical.empty()) return perr(i + 1, "row has no hierarchical statistic name");
        doc.rows.push_back(std::move(row));
    }
    if (!seen_columns)
        return fail(Errc::Parse,
                    "summary export has no column-header row: the converter always names its columns first, so "
                    "either the export is empty (the run recorded nothing - pass -record_gstats TRUE) or this is "
                    "not a -vector_header export");
    return {};
}

Result<void> parse_vector_data_body(const ExportHeader& h, const std::vector<std::string_view>& lines,
                                    std::size_t body_start, ExportDocument& doc) {
    // The real layout (measured, section 12 of sim/docs/validation.md), per statistic: one empty
    // line, then exactly one "<label><TAB><value>" line per letter of the declared format in that
    // order, then the sample column header "Sim time<TAB>Value", then one "<time><TAB><value>" row
    // per sample. The block is self-delimiting, so a statistic with no samples parses as one with
    // no samples instead of swallowing the next statistic's preamble.
    std::size_t i = body_start;
    const auto skip_blank = [&]() {
        while (i < lines.size() && trim(lines[i]).empty()) ++i;
        return i < lines.size();
    };
    while (skip_blank()) {
        if (trim(lines[i]).front() == '#') {
            ++i;
            continue;
        }
        VectorSeries cur;
        std::optional<double> declared_count;
        for (std::size_t c = 0; c < h.format.size(); ++c) {
            if (!skip_blank())
                return fail(Errc::Parse, "the export ends inside a statistic's preamble: the declared format '" +
                                             h.format + "' describes " + std::to_string(h.format.size()) + " lines");
            const std::size_t lineno = i + 1;
            const auto cells = split_tabs(lines[i]);
            ++i;
            const std::string_view got = trim(cells.front());
            const std::string_view want = label_for(h.format[c], ExportMode::VectorData);
            if (!want.empty() && got != want)
                return perr(lineno, "preamble line " + std::to_string(c + 1) + " is labelled " + quoted_text(got) +
                                        ", but letter '" + h.format[c] + "' of the declared format '" + h.format +
                                        "' labels it " + quoted_text(want));
            if (cells.size() < 2)
                return perr(lineno, "preamble line " + quoted_text(got) + " carries no tab-separated value");
            const std::string value(trim(cells.back()));
            switch (h.format[c]) {
                case 'H': cur.hierarchical = value; break;
                case 'O': cur.object = value; break;
                case 'S': cur.statistic = value; break;
                case '#': {
                    const auto v = to_double(value);
                    if (!v || *v < 0) return perr(lineno, "element count " + quoted_text(value) + " is not a count");
                    declared_count = *v;
                    break;
                }
                default: break;  // report, file, date, time of day, annotation: recorded, not used
            }
        }
        if (cur.hierarchical.empty())
            return perr(i, "statistic preamble has no hierarchical name (the declared format '" + h.format +
                               "' does not ask for 'H')");
        if (!skip_blank())
            return fail(Errc::Parse, "statistic '" + cur.hierarchical +
                                         "': the export ends before the sample column header");
        {
            const std::size_t lineno = i + 1;
            const auto cells = split_tabs(lines[i]);
            if (cells.size() != 2 || trim(cells[0]) != kSampleTimeLabel || trim(cells[1]) != kSampleValueLabel)
                return perr(lineno, "statistic '" + cur.hierarchical + "': expected the sample column header '" +
                                        std::string(kSampleTimeLabel) + "<TAB>" + std::string(kSampleValueLabel) +
                                        "', got " + quoted_text(trim(lines[i])));
            ++i;
        }
        std::size_t undefined = 0;
        std::optional<SimTime> last_time;
        while (i < lines.size()) {
            const std::string_view line = lines[i];
            if (trim(line).empty()) break;  // the empty line that separates two statistics
            const auto cells = split_tabs(line);
            const auto t = cells.size() == 2 ? to_double(cells[0]) : std::nullopt;
            const std::string_view word = cells.size() == 2 ? trim(cells[1]) : std::string_view{};
            if (t && (word == kVectorEndValue || word == kUndefinedValue)) {
                const SimTime when = SimTime::from_seconds(*t);
                if (last_time && when < *last_time)
                    return perr(i + 1, "statistic '" + cur.hierarchical + "': samples are not in time order");
                last_time = when;
                ++i;
                if (word == kUndefinedValue) {
                    ++undefined;
                    continue;
                }
                // The terminator closes the block: anything after it belongs to no sample series.
                cur.end_time = when;
                if (i < lines.size() && !trim(lines[i]).empty()) {
                    const auto next = split_tabs(lines[i]);
                    const bool starts_next =
                        !h.format.empty() && trim(next.front()) == label_for(h.format[0], ExportMode::VectorData);
                    if (!starts_next)
                        return perr(i + 1, "statistic '" + cur.hierarchical + "': " + quoted_text(trim(lines[i])) +
                                               " follows the '" + std::string(kVectorEndValue) +
                                               "' terminator, which ends the series");
                }
                break;
            }
            const auto v = cells.size() == 2 ? to_double(cells[1]) : std::nullopt;
            if (!t || !v) {
                // The layout is declared, so a line that is neither a sample nor a separator is an
                // error. Treating it as the start of the next statistic - which the first version
                // of this parser did - turns a mis-declared format into silently missing samples.
                if (!h.format.empty() && trim(cells.front()) == label_for(h.format[0], ExportMode::VectorData)) break;
                return perr(i + 1, "statistic '" + cur.hierarchical + "': " + quoted_text(trim(line)) +
                                       " is neither a '<time><TAB><value>' sample row nor the start of the next "
                                       "statistic");
            }
            const SimTime when = SimTime::from_seconds(*t);
            if (last_time && when < *last_time)
                return perr(i + 1, "statistic '" + cur.hierarchical + "': samples are not in time order");
            last_time = when;
            cur.samples.push_back(Sample{when, *v});
            ++i;
        }
        cur.undefined = undefined;
        // The declared count is the number of rows the converter wrote, which for a bucketed
        // vector is the grid size: defined buckets, undefined ones and the terminator together.
        const std::size_t rows = cur.samples.size() + undefined + (cur.end_time ? 1u : 0u);
        if (declared_count && static_cast<std::size_t>(*declared_count) != rows) {
            std::string detail = std::to_string(cur.samples.size()) + " were parsed";
            if (undefined || cur.end_time)
                detail += " (" + std::to_string(cur.samples.size()) + " samples + " + std::to_string(undefined) +
                          " undefined bucket(s)" + (cur.end_time ? " + the 'Vector end' terminator" : "") + ")";
            return fail(Errc::Parse, "statistic '" + cur.hierarchical + "': the export declares " +
                                         std::to_string(static_cast<std::uint64_t>(*declared_count)) +
                                         " elements but " + detail);
        }
        doc.series.push_back(std::move(cur));
    }
    if (doc.series.empty())
        return fail(Errc::Parse,
                    "series export holds no statistic: either the run recorded nothing (pass -record_gstats TRUE) "
                    "or -vector_patterns matched nothing");
    return {};
}

Result<void> parse_scalar_body(const std::vector<std::string_view>& lines, std::size_t body_start, ExportDocument& doc) {
    for (std::size_t i = body_start; i < lines.size(); ++i) {
        std::string_view line = trim(lines[i]);
        if (line.empty() || line.front() == '#') continue;
        const auto cells = split_tabs(line);
        if (cells.size() >= 2) {
            const auto v = to_double(cells.back());
            if (!v) continue;  // a header or section line: skipped on purpose, the format is loose
            std::string name;
            for (std::size_t c = 0; c + 1 < cells.size(); ++c) {
                if (!name.empty()) name += '\t';
                name += std::string(trim(cells[c]));
            }
            doc.scalars.push_back(ScalarRow{name, *v});
            continue;
        }
        const std::size_t sp = line.find_last_of(" \t");
        if (sp == std::string_view::npos) continue;
        const auto v = to_double(line.substr(sp + 1));
        if (!v) continue;
        doc.scalars.push_back(ScalarRow{std::string(trim(line.substr(0, sp))), *v});
    }
    if (doc.scalars.empty()) return fail(Errc::Parse, "scalar export holds no 'name value' line");
    return {};
}

}  // namespace

Result<ExportDocument> parse_export(std::string_view text) {
    auto h = parse_export_header(text);
    if (!h) return std::unexpected(h.error());
    ExportDocument doc;
    doc.header = *h;
    const auto lines = split_lines(text);
    // Body starts at the first line that is neither the magic nor a comment.
    std::size_t body = 0;
    bool seen_magic = false;
    for (; body < lines.size(); ++body) {
        const std::string_view line = trim(lines[body]);
        if (line.empty()) continue;
        if (!seen_magic) {
            seen_magic = true;
            continue;
        }
        if (line.front() != '#') break;
    }
    switch (doc.header.mode) {
        case ExportMode::VectorHeader:
            if (auto r = parse_vector_header_body(doc.header, lines, body, doc); !r) return std::unexpected(r.error());
            break;
        case ExportMode::VectorData:
            if (auto r = parse_vector_data_body(doc.header, lines, body, doc); !r) return std::unexpected(r.error());
            break;
        case ExportMode::ScalarText:
            if (auto r = parse_scalar_body(lines, body, doc); !r) return std::unexpected(r.error());
            break;
    }
    return doc;
}

Result<ExportDocument> load_export(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return fail(Errc::Io, "cannot read export staging file " + file.string());
    std::ostringstream buf;
    buf << in.rdbuf();
    auto d = parse_export(buf.str());
    if (!d) return fail(d.error().code, file.string() + ": " + d.error().message);
    return d;
}

namespace {

std::string seconds(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.9g", v);
    return buf;
}

// A summary export (one row per statistic) and a scalar export carry numbers that describe the
// whole file, not a measurement window. They can therefore stand for a window only if the export
// itself was clipped to it - which the converter can do (-vector_min_time/-vector_max_time) and
// which the staging header records as `#@window`. Without that line a case with a warm-up would
// quietly compare its windowed numbers against whole-run numbers that still contain the transient
// the case deliberately discards (for the M/M/1 case, 10% of the run).
Result<void> check_export_window(const ExportHeader& h, const Window& w) {
    constexpr double kTol = 1e-9;
    const double ws = w.start.seconds(), we = w.end.seconds();
    // A run that ended before the window closes left the rest of the window empty, and nothing in
    // the numbers says so: the samples that should be there are simply absent, so every reduction
    // happily reduces a truncated series. The declared run duration is the only witness.
    if (h.has_duration && h.duration < we - kTol)
        return fail(Errc::InvalidArgument, "the run was given -duration " + seconds(h.duration) +
                                               " s, which ends before the measurement window closes at " +
                                               seconds(we) + " s: the window would be reduced over a run that "
                                               "never reached its end");
    if (h.mode == ExportMode::VectorData) {
        // The series is reduced over the window here, so an unclipped export is fine; an export
        // clipped to *less* than the window is not.
        if (h.has_window && (h.window_start > ws + kTol || h.window_end < we - kTol))
            return fail(Errc::InvalidArgument, "the export was clipped to [" + seconds(h.window_start) + ", " +
                                                   seconds(h.window_end) + "] s, which does not cover the measurement "
                                                   "window [" + seconds(ws) + ", " + seconds(we) + ") s");
        return {};
    }
    if (!h.has_window) {
        if (ws > 0)
            return fail(Errc::InvalidArgument,
                        "a " + std::string(to_string(h.mode)) + " export summarises the whole file, but this case "
                        "discards a warm-up of " + seconds(ws) + " s: re-export it clipped to the measurement window "
                        "(-vector_min_time/-vector_max_time, recorded as '#@window') or export the sample series "
                        "instead (mode vector_data)");
        return {};
    }
    if (std::fabs(h.window_start - ws) > kTol || std::fabs(h.window_end - we) > kTol)
        return fail(Errc::InvalidArgument, "the export declares the window [" + seconds(h.window_start) + ", " +
                                               seconds(h.window_end) + "] s, the case measures [" + seconds(ws) +
                                               ", " + seconds(we) + ") s");
    return {};
}

// A summary export has a row for every statistic the model *registered*, including the ones the
// run never wrote. MEASURED on real exports, such a row comes in three shapes, and `# elements` is
// the only column that may carry anything:
//   * `# elements` = the number of objects that registered the statistic, 0 in every other column
//     (seen with 11 objects in a `-record_gstats TRUE` export);
//   * `# elements` = 1 and every other column EMPTY (seen in the same export);
//   * every column empty, the count included (seen in a probe-collected export, 60 of its 315
//     rows).
// Reducing any of them would hand the comparison a confident 0 for a quantity that was never
// measured, so all three are refused by name. The count itself is deliberately not part of the test: a single
// object is the common case (one server, one router), and a summary export cannot distinguish
// "never written" from "one sample of value 0 at t = 0" - only the series export can, where no
// samples and one sample are different documents.
//
// A bucketed vector whose every bucket really is 0 is NOT caught by this, because its Max Time is
// the end of the grid and not 0 (measured: `# elements` 101, Min Time 0, Max Time 300, zeros in
// the value columns).
bool row_is_unwritten(const VectorHeaderRow& row) {
    const auto zero = [](const std::optional<double>& v) { return !v.has_value() || *v == 0.0; };
    return zero(row.t_min) && zero(row.t_max) && zero(row.mean) && zero(row.variance) &&
           zero(row.stddev) && zero(row.v_min) && zero(row.v_max) && zero(row.first) && zero(row.last) &&
           zero(row.expected);
}

// `sum` and `count` from a summary row have to subtract the converter's own end-of-vector marker
// when the export window reached the end of the run, and must NOT subtract it when the window
// stopped short - because the marker sits at the vector's last grid point, inside the window in
// the first case and outside it in the second. MEASURED on this project's own staging files
// (sim/docs/validation.md section 6): every export whose window stops short carries a fractional
// `Max Time` one sample past the bound (10.0055, 20.0044, 40.0027 s), while every export that
// runs to the end carries a `Max Time` exactly equal to the run's `-duration` - and the audit of
// `eth-coax-collisions` confirmed the consequence directly, re-exporting seed 1 as a raw series
// beside its summary: 2958 counted elements against 2957 values plus one `Vector end` row.
//
// The run length comes from the staging header's own `-duration` record, so the decision is made
// from what the file says rather than from a guess. A staging file written before that record
// existed has `has_duration == false`; there the marker cannot be detected and the old arithmetic
// stands, which is the conservative choice - it reproduces what the checked-in reference numbers
// were derived with.
Result<double> header_value(const VectorHeaderRow& row, Reduction r, const std::string& pattern,
                            const ExportHeader& h) {
    // True when the converter's terminator is one of the elements this row counted.
    const bool counts_terminator = h.has_duration && row.t_max && *row.t_max >= h.duration - 1e-9;
    const auto elements = [&]() -> std::optional<double> {
        if (!row.count) return std::nullopt;
        return counts_terminator ? *row.count - 1.0 : *row.count;
    };
    const auto need = [&](const std::optional<double>& v, const char* column) -> Result<double> {
        if (!v) return fail(Errc::Parse, "statistic '" + pattern + "': the export has no " + column + " column");
        return *v;
    };
    switch (r) {
        case Reduction::Mean: return need(row.mean, "sample-mean");
        case Reduction::Count: return need(elements(), "element-count");
        case Reduction::Min: return need(row.v_min, "min-value");
        case Reduction::Max: return need(row.v_max, "max-value");
        case Reduction::Last: return need(row.last, "last-value");
        case Reduction::Sum: {
            if (!row.mean || !row.count)
                return fail(Errc::Parse, "statistic '" + pattern + "': sum needs the sample-mean and element-count columns");
            // The Sample Mean is the mean of the real samples - the terminator is not one of
            // them - so the sum is that mean times the real count, not the counted one.
            return *row.mean * *elements();
        }
        case Reduction::TimeAverage:
        case Reduction::SumPerTime:
        case Reduction::CountPerTime:
            return fail(Errc::InvalidArgument,
                        "statistic '" + pattern + "': the reduction '" + std::string(to_string(r)) +
                            "' cannot be taken from a summary export (its columns cover the whole file, not the "
                            "measurement window) - export the sample series instead (mode vector_data)");
    }
    return fail(Errc::InvalidArgument, "unknown reduction");
}

}  // namespace

// Is this sequence of per-seed numbers, in seed order, a sweep rather than a sample?
//
// MEASURED 2026-12-10 on the `ospf-convergence` capture, which is why this exists: the reference
// simulator's first random draw of a run is an AFFINE function of the seed (there, the OSPF
// process's uniform (5, 10) s start time, 5.8548 + 3.6034e-05 x seed over nine seeds with
// R^2 = 0.99952). A seed list in arithmetic progression therefore sweeps that draw on a lattice
// instead of sampling it, the per-seed numbers are not independent replications, and every
// t-test and TOST computed from them is nominal only - in the direction of too eager, because a
// sweep of part of the support understates the spread. Nothing in the reduced numbers shows this;
// what shows it is the FIRST SAMPLE INSTANT of each series, which is the draw itself whenever the
// statistic's source starts at a random time. So that is what this looks at, per statistic, as
// the reference is being derived.
//
// Deliberately crude and conservative, and it takes two criteria rather than one: Spearman's rank
// correlation with the position in the seed list, OR a monotone run too long to be a coincidence.
// Both are needed - in the capture that motivated this, one seed of ten sits off the affine line,
// which leaves a monotone run of 9 but drags Spearman down to +0.455. It is a flag on the
// provenance, never an error - the numbers are the numbers, it is the confidence statement that
// has to change - and it says nothing at all when the instants carry no information (fewer than
// four seeds, or fewer than half of them distinct, which is what a source that starts at t = 0 in
// every run looks like).
SeedOrderCheck seed_order_check(std::span<const double> in_seed_order) {
    SeedOrderCheck out;
    const std::size_t n = in_seed_order.size();
    if (n < 4) return out;
    std::vector<double> sorted(in_seed_order.begin(), in_seed_order.end());
    std::sort(sorted.begin(), sorted.end());
    const std::size_t distinct =
        static_cast<std::size_t>(std::unique(sorted.begin(), sorted.end()) - sorted.begin());
    if (distinct * 2 < n) return out;
    out.informative = true;
    // Ranks with ties averaged, then Pearson on (rank, position) - i.e. Spearman.
    std::vector<std::size_t> idx(n);
    for (std::size_t i = 0; i < n; ++i) idx[i] = i;
    std::sort(idx.begin(), idx.end(),
              [&](std::size_t a, std::size_t b) { return in_seed_order[a] < in_seed_order[b]; });
    std::vector<double> rank(n, 0.0);
    for (std::size_t i = 0; i < n;) {
        std::size_t j = i;
        while (j + 1 < n && in_seed_order[idx[j + 1]] == in_seed_order[idx[i]]) ++j;
        const double r = (static_cast<double>(i) + static_cast<double>(j)) / 2.0 + 1.0;
        for (std::size_t k = i; k <= j; ++k) rank[idx[k]] = r;
        i = j + 1;
    }
    const double mean = (static_cast<double>(n) + 1.0) / 2.0;
    double num = 0, da = 0, db = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double a = rank[i] - mean;
        const double b = static_cast<double>(i) + 1.0 - mean;
        num += a * b;
        da += a * a;
        db += b * b;
    }
    out.spearman = (da > 0 && db > 0) ? num / std::sqrt(da * db) : 0.0;
    std::size_t up = 1, down = 1;
    out.longest_run = 1;
    for (std::size_t i = 1; i < n; ++i) {
        up = in_seed_order[i] > in_seed_order[i - 1] ? up + 1 : 1;
        down = in_seed_order[i] < in_seed_order[i - 1] ? down + 1 : 1;
        out.longest_run = std::max(out.longest_run, std::max(up, down));
    }
    // P(an independent sample of n contains a monotone run of L or more) <= (n - L + 1) / L!,
    // the union bound over the starting positions: each specified window of L is in increasing
    // order with probability 1/L!. Doubled for "either direction".
    double factorial = 1.0;
    for (std::size_t k = 2; k <= out.longest_run; ++k) factorial *= static_cast<double>(k);
    out.run_probability =
        std::min(1.0, 2.0 * static_cast<double>(n - out.longest_run + 1) / factorial);
    out.suspect = std::fabs(out.spearman) >= kSeedOrderRho || out.run_probability <= kSeedOrderRunP;
    return out;
}

Result<void> check_export_run_duration(const ExportHeader& h, double case_duration_s) {
    if (!h.has_duration) return {};
    constexpr double kTol = 1e-9;
    if (std::fabs(h.duration - case_duration_s) <= kTol) return {};
    return fail(Errc::InvalidArgument,
                "the run was given -duration " + seconds(h.duration) + " s, the case runs to " +
                    seconds(case_duration_s) +
                    " s: a reference run of a different length is a different experiment, and the "
                    "numbers cannot say which one they came from");
}

Result<ReferenceSet> build_reference(const std::string& case_id, const std::vector<ExportDocument>& docs,
                                     const std::vector<StatMapping>& mappings, const Window& w) {
    if (docs.empty()) return fail(Errc::InvalidArgument, "no export documents given");
    if (mappings.empty()) return fail(Errc::InvalidArgument, "no statistic mappings given");
    // One run per seed, and at least two of them: a reference built from a single replication (or
    // from the same staging document parsed twice) cannot be compared with a sample of ours, it can
    // only pretend to be (sim/docs/validation.md section 1).
    {
        std::set<std::uint64_t> seeds;
        for (const auto& doc : docs) {
            if (!doc.header.has_seed)
                return fail(Errc::Parse, "export of '" + doc.header.net_name +
                                             "' has no '#@seed' line: a reference sample must say which seed "
                                             "produced it");
            if (!seeds.insert(doc.header.seed).second)
                return fail(Errc::InvalidArgument, "two export documents declare seed " +
                                                       std::to_string(doc.header.seed) +
                                                       ": every sample must come from its own run");
        }
        if (seeds.size() < 2)
            return fail(Errc::InvalidArgument, "a reference needs at least two independent runs, got " +
                                                   std::to_string(seeds.size()) +
                                                   "; a single replication cannot be compared");
    }
    // A reference series is reduced with an explicit edge tolerance rather than with the literal
    // window: see kReferenceEdgeTolerance. Our own series are reduced with the literal window,
    // because our sample instants are exact int64 picosecond counts.
    Window rw = w;
    rw.edge_tolerance = kReferenceEdgeTolerance;

    ReferenceSet out;
    out.case_id = case_id;
    out.kind = ReferenceKind::Opnet;
    out.meta.emplace_back("tool", docs.front().header.tool);
    out.meta.emplace_back("mode", std::string(to_string(docs.front().header.mode)));
    out.meta.emplace_back("net_name", docs.front().header.net_name);
    out.meta.emplace_back("window", std::to_string(w.start.seconds()) + ".." + std::to_string(w.end.seconds()) + " s");
    out.meta.emplace_back("edge-tolerance",
                          std::to_string(kReferenceEdgeTolerance.ps()) +
                              " ps (a sample printed within this of a window edge is reduced as if it sat on it)");
    out.meta.emplace_back("runs", std::to_string(docs.size()));
    if (!docs.front().header.selection.empty())
        out.meta.emplace_back("selection", docs.front().header.selection);
    if (docs.front().header.has_window)
        out.meta.emplace_back("export-window", seconds(docs.front().header.window_start) + ".." +
                                                   seconds(docs.front().header.window_end) + " s");
    if (docs.front().header.has_duration)
        out.meta.emplace_back("run-duration", seconds(docs.front().header.duration) + " s (-duration of every run)");
    if (!docs.front().header.date.empty()) out.meta.emplace_back("exported", docs.front().header.date);
    if (!docs.front().header.command.empty()) out.meta.emplace_back("command", docs.front().header.command);

    // Per statistic, the first instant each run wrote it at, in the order the documents were
    // given - which is the order the case lists its seeds. See seed_order_check.
    std::map<std::string, std::vector<double>> first_instants;

    for (const auto& doc : docs) {
        if (auto r = check_export_window(doc.header, w); !r)
            return fail(r.error().code, "seed " + std::to_string(doc.header.seed) + ": " + r.error().message);
        // Every run of one reference set must be the same length: a set mixing a 240 s run with a
        // 240.005 s one is two different experiments averaged together.
        if (doc.header.has_duration != docs.front().header.has_duration ||
            (doc.header.has_duration && std::fabs(doc.header.duration - docs.front().header.duration) > 1e-9))
            return fail(Errc::InvalidArgument,
                        "seed " + std::to_string(doc.header.seed) + ": this run declares " +
                            (doc.header.has_duration ? "-duration " + seconds(doc.header.duration) + " s"
                                                     : std::string("no run duration")) +
                            " where seed " + std::to_string(docs.front().header.seed) + " declares " +
                            (docs.front().header.has_duration
                                 ? "-duration " + seconds(docs.front().header.duration) + " s"
                                 : std::string("none")) +
                            ": the runs of one reference set must all be the same length");
        std::map<std::string, double> doc_first_instant;
        for (const auto& m : mappings) {
            const std::string key = m.key.to_string();
            std::size_t matches = 0;
            double value = 0;
            if (doc.header.mode == ExportMode::VectorData) {
                for (const auto& s : doc.series) {
                    if (!hierarchical_match(m.opnet_pattern, s.hierarchical)) continue;
                    ++matches;
                    // The first instant the series was ever written at, kept per seed for the
                    // seed-order check below. For a statistic whose source starts at a random
                    // time, this IS that draw. One entry per (pattern, run), even when two
                    // mappings reduce the same pattern two ways.
                    if (!s.samples.empty())
                        doc_first_instant[m.opnet_pattern] = s.samples.front().time.seconds();
                    auto v = reduce(m.key.reduction, s.samples, rw);
                    if (!v) return fail(v.error().code, "statistic '" + m.opnet_pattern + "': " + v.error().message);
                    value = *v;
                }
            } else if (doc.header.mode == ExportMode::VectorHeader) {
                for (const auto& row : doc.rows) {
                    if (!hierarchical_match(m.opnet_pattern, row.hierarchical)) continue;
                    ++matches;
                    if (row_is_unwritten(row))
                        return fail(Errc::NotFound,
                                    "seed " + std::to_string(doc.header.seed) + ": statistic '" + row.hierarchical +
                                        "' carries no measurement in this summary export" +
                                        (row.count ? " (registered by " +
                                                         std::to_string(static_cast<std::uint64_t>(*row.count)) +
                                                         " object(s), every other column 0 or empty)"
                                                   : " (every column is empty)") +
                                        ": a summary export cannot tell \"registered but never written\" apart from "
                                        "\"one sample of value 0 at t = 0\", so this statistic has to come from the "
                                        "sample series (mode vector_data), where the two are different documents - "
                                        "and check the scenario's traffic and that the run was told to record "
                                        "statistics");
                    auto v = header_value(row, m.key.reduction, m.opnet_pattern, doc.header);
                    if (!v) return std::unexpected(v.error());
                    value = *v;
                }
            } else {
                for (const auto& row : doc.scalars) {
                    if (!hierarchical_match(m.opnet_pattern, row.name)) continue;
                    ++matches;
                    value = row.value;
                }
            }
            if (matches == 0)
                return fail(Errc::NotFound, "seed " + std::to_string(doc.header.seed) + ": no statistic matches '" +
                                                m.opnet_pattern + "'");
            if (matches > 1)
                return fail(Errc::InvalidArgument, "seed " + std::to_string(doc.header.seed) + ": '" + m.opnet_pattern +
                                                       "' matches " + std::to_string(matches) +
                                                       " statistics, the pattern must select exactly one");
            out.add_sample(key, doc.header.seed, value);
        }
        for (const auto& [pattern, t] : doc_first_instant) first_instants[pattern].push_back(t);
    }
    for (auto& [key, e] : out.entries) {
        std::vector<double> v;
        v.reserve(e.samples.size());
        for (const auto& [seed, x] : e.samples) v.push_back(x);
        auto s = summarize(v);
        if (!s) return std::unexpected(s.error());
        e.value = s->mean;
        // A captured sample that sits on an arithmetic ladder is the signature of a seed list in
        // arithmetic progression meeting a simulator whose seeding is affine in the seed
        // (sim/docs/validation.md section 12.1). It is a WARNING and not an error: the file is
        // still the capture that was made, and refusing to write it would lose a measurement that
        // took VM time. The warning goes into the file's own meta block, so it travels with the
        // numbers instead of scrolling past in a terminal. What it catches is a lattice that
        // reaches the compared statistic itself; a lattice in a draw that the statistic then adds
        // noise to is invisible here, which is why the seed list is ALSO gated in
        // ValidationCase::validate().
        if (const LatticeSignature l = lattice_signature(v); l.detected) {
            char buf[320];
            std::snprintf(buf, sizeof buf,
                          "%zu of this sample's %zu sorted values are an arithmetic progression with step "
                          "%.17g: it looks like a seed lattice, not %zu independent replications - check the "
                          "case's seed list for an arithmetic progression (validation.md 12.1)",
                          l.longest_run + 1, v.size(), l.step, v.size());
            // The statistic goes in the VALUE and not in the key: a `meta` key is one token
            // (reference.cpp), so a key with a space in it survives a write but comes back from
            // the parser split differently - and this file is written once by parse-export and
            // again by parse-rtables --merge.
            out.meta.emplace_back("lattice-warning", key + ": " + buf);
        }
    }
    // Are these runs replications at all? A warning on the provenance, not an error: the numbers
    // stand, it is the confidence statement over them that has to change.
    for (const auto& [pattern, instants] : first_instants) {
        if (instants.size() != docs.size()) continue;  // not one series per run: say nothing
        const SeedOrderCheck c = seed_order_check(instants);
        if (!c.informative || !c.suspect) continue;
        char rho[24];
        std::snprintf(rho, sizeof rho, "%+.3f", c.spearman);
        char runp[24];
        std::snprintf(runp, sizeof runp, "%.2g", c.run_probability);
        out.meta.emplace_back(
            "seed-order-warning",
            "'" + pattern + "': the first write instant of this series follows the seed list (Spearman " + rho +
                ", longest monotone run " + std::to_string(c.longest_run) + " of " +
                std::to_string(instants.size()) + ", p <= " + runp +
                "). These runs sweep the model's first random draw rather than sampling it, so they are NOT "
                "independent replications and any t-test or TOST over them is nominal only - see "
                "sim/docs/validation.md section 12");
    }
    return out;
}

}  // namespace netlab::validate
