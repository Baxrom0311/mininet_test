#include "netlab/validate/opnet_export.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <ios>
#include <optional>
#include <set>
#include <span>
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
    // H, O and S are only printed for the first file of a multi-file export, so an empty cell
    // repeats the previous row's value.
    std::string last_h, last_o, last_s;
    for (std::size_t i = body_start; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (trim(line).empty()) continue;
        if (trim(line).front() == '#') continue;
        const auto cells = split_tabs(line);
        if (cells.size() != h.format.size())
            return perr(i + 1, "row has " + std::to_string(cells.size()) + " columns, the declared format '" + h.format +
                                   "' describes " + std::to_string(h.format.size()));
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
    return {};
}

Result<void> parse_vector_data_body(const ExportHeader& h, const std::vector<std::string_view>& lines,
                                    std::size_t body_start, ExportDocument& doc) {
    // Convention enforced by sim/tools/opnet/export_vectors.sh: the per-statistic preamble has
    // exactly one line per letter of the declared format, in that order; the time/value samples
    // follow as two tab-separated numeric columns.
    std::vector<std::string> preamble;
    VectorSeries cur;
    bool in_samples = false;
    std::optional<double> declared_count;
    const auto flush = [&]() -> Result<void> {
        if (!in_samples) return Result<void>{};
        if (declared_count && static_cast<std::size_t>(*declared_count) != cur.samples.size())
            return fail(Errc::Parse, "statistic '" + cur.hierarchical + "': the export declares " +
                                         std::to_string(static_cast<std::uint64_t>(*declared_count)) +
                                         " elements but " + std::to_string(cur.samples.size()) + " were parsed");
        doc.series.push_back(std::move(cur));
        cur = VectorSeries{};
        declared_count.reset();
        in_samples = false;
        return Result<void>{};
    };

    for (std::size_t i = body_start; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        if (trim(line).empty()) continue;
        if (trim(line).front() == '#') continue;
        const auto cells = split_tabs(line);
        const bool sample = cells.size() == 2 && to_double(cells[0]) && to_double(cells[1]);
        if (sample) {
            if (!in_samples) {
                if (preamble.size() != h.format.size())
                    return perr(i + 1, "statistic preamble has " + std::to_string(preamble.size()) +
                                           " lines, the declared format '" + h.format + "' describes " +
                                           std::to_string(h.format.size()));
                for (std::size_t c = 0; c < preamble.size(); ++c) {
                    switch (h.format[c]) {
                        case 'H': cur.hierarchical = preamble[c]; break;
                        case 'O': cur.object = preamble[c]; break;
                        case 'S': cur.statistic = preamble[c]; break;
                        case '#': {
                            const auto v = to_double(preamble[c]);
                            if (!v) return perr(i + 1, "element count '" + preamble[c] + "' is not a number");
                            declared_count = *v;
                            break;
                        }
                        default: break;  // date, annotation, report, ... are not used
                    }
                }
                if (cur.hierarchical.empty()) return perr(i + 1, "statistic preamble has no hierarchical name");
                preamble.clear();
                in_samples = true;
            }
            cur.samples.push_back(Sample{SimTime::from_seconds(*to_double(cells[0])), *to_double(cells[1])});
        } else {
            if (auto r = flush(); !r) return r;
            // A preamble line may be "label<TAB>value"; the value is the last column.
            preamble.emplace_back(trim(cells.back()));
        }
    }
    if (auto r = flush(); !r) return r;
    if (!preamble.empty())
        return fail(Errc::Parse, "export ends with a statistic preamble that has no samples");
    for (const auto& s : doc.series)
        for (std::size_t i = 1; i < s.samples.size(); ++i)
            if (s.samples[i].time < s.samples[i - 1].time)
                return fail(Errc::Parse, "statistic '" + s.hierarchical + "': samples are not in time order");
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

Result<double> header_value(const VectorHeaderRow& row, Reduction r, const std::string& pattern) {
    const auto need = [&](const std::optional<double>& v, const char* column) -> Result<double> {
        if (!v) return fail(Errc::Parse, "statistic '" + pattern + "': the export has no " + column + " column");
        return *v;
    };
    switch (r) {
        case Reduction::Mean: return need(row.mean, "sample-mean");
        case Reduction::Count: return need(row.count, "element-count");
        case Reduction::Min: return need(row.v_min, "min-value");
        case Reduction::Max: return need(row.v_max, "max-value");
        case Reduction::Last: return need(row.last, "last-value");
        case Reduction::Sum: {
            if (!row.mean || !row.count)
                return fail(Errc::Parse, "statistic '" + pattern + "': sum needs the sample-mean and element-count columns");
            return *row.mean * *row.count;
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
    ReferenceSet out;
    out.case_id = case_id;
    out.kind = ReferenceKind::Opnet;
    out.meta.emplace_back("tool", docs.front().header.tool);
    out.meta.emplace_back("mode", std::string(to_string(docs.front().header.mode)));
    out.meta.emplace_back("net_name", docs.front().header.net_name);
    out.meta.emplace_back("window", std::to_string(w.start.seconds()) + ".." + std::to_string(w.end.seconds()) + " s");
    out.meta.emplace_back("runs", std::to_string(docs.size()));
    if (!docs.front().header.selection.empty())
        out.meta.emplace_back("selection", docs.front().header.selection);
    if (docs.front().header.has_window)
        out.meta.emplace_back("export-window", seconds(docs.front().header.window_start) + ".." +
                                                   seconds(docs.front().header.window_end) + " s");
    if (!docs.front().header.date.empty()) out.meta.emplace_back("exported", docs.front().header.date);
    if (!docs.front().header.command.empty()) out.meta.emplace_back("command", docs.front().header.command);

    for (const auto& doc : docs) {
        if (auto r = check_export_window(doc.header, w); !r)
            return fail(r.error().code, "seed " + std::to_string(doc.header.seed) + ": " + r.error().message);
        for (const auto& m : mappings) {
            const std::string key = m.key.to_string();
            std::size_t matches = 0;
            double value = 0;
            if (doc.header.mode == ExportMode::VectorData) {
                for (const auto& s : doc.series) {
                    if (!hierarchical_match(m.opnet_pattern, s.hierarchical)) continue;
                    ++matches;
                    auto v = reduce(m.key.reduction, s.samples, w);
                    if (!v) return fail(v.error().code, "statistic '" + m.opnet_pattern + "': " + v.error().message);
                    value = *v;
                }
            } else if (doc.header.mode == ExportMode::VectorHeader) {
                for (const auto& row : doc.rows) {
                    if (!hierarchical_match(m.opnet_pattern, row.hierarchical)) continue;
                    ++matches;
                    auto v = header_value(row, m.key.reduction, m.opnet_pattern);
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
    }
    for (auto& [key, e] : out.entries) {
        std::vector<double> v;
        v.reserve(e.samples.size());
        for (const auto& [seed, x] : e.samples) v.push_back(x);
        auto s = summarize(v);
        if (!s) return std::unexpected(s.error());
        e.value = s->mean;
    }
    return out;
}

}  // namespace netlab::validate
