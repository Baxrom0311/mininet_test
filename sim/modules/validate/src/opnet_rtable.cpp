#include "netlab/validate/opnet_rtable.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>

namespace netlab::validate {
namespace {

std::unexpected<Error> perr(std::size_t line, std::string what) {
    return fail(Errc::Parse, "line " + std::to_string(line) + ": " + std::move(what));
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

Result<double> to_double(std::string_view s) {
    s = trim(s);
    if (s.empty()) return fail(Errc::Parse, "expected a number, found nothing");
    double v = 0;
    const auto* first = s.data();
    const auto* last = s.data() + s.size();
    const auto r = std::from_chars(first, last, v);
    if (r.ec != std::errc{} || r.ptr != last)
        return fail(Errc::Parse, "expected a number, found '" + std::string(s) + "'");
    return v;
}

// The five XML entities the converter can emit. Anything else is left alone: this is a reader for
// one known producer, and an unknown entity has to stay visible rather than be silently eaten.
std::string unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] != '&') {
            out += s[i++];
            continue;
        }
        const auto semi = s.find(';', i);
        const std::string_view ent = semi == std::string_view::npos ? std::string_view{}
                                                                    : s.substr(i, semi - i + 1);
        if (ent == "&amp;") out += '&';
        else if (ent == "&lt;") out += '<';
        else if (ent == "&gt;") out += '>';
        else if (ent == "&quot;") out += '"';
        else if (ent == "&apos;") out += '\'';
        else {
            out += s[i++];
            continue;
        }
        i = semi + 1;
    }
    return out;
}

// The element names that are structure rather than data: they name a level of the report's own
// hierarchy and never a node, a table or a column.
bool structural(std::string_view name) {
    return name == "ObjectElements" || name == "TableCategoryElements" ||
           name == "TableNameElements" || name == "TableTagElements";
}

struct Open {
    std::string tag;   // "di", "ar", "s", "t", ...
    std::string name;  // the n="..." attribute, empty when there is none
};

// `n="..."` of a tag body, or empty.
std::string attr(std::string_view body, std::string_view key) {
    std::string pat = std::string(key) + "=\"";
    const auto at = body.find(pat);
    if (at == std::string_view::npos) return {};
    const auto start = at + pat.size();
    const auto end = body.find('"', start);
    if (end == std::string_view::npos) return {};
    return unescape(body.substr(start, end - start));
}

}  // namespace

const std::string* RtableRow::cell(std::string_view key) const {
    for (const auto& [k, v] : cells)
        if (k == key) return &v;
    return nullptr;
}

bool RtableTable::is_node(std::string_view short_name) const {
    if (node == short_name) return true;
    return node.size() > short_name.size() + 1 &&
           node.compare(node.size() - short_name.size(), short_name.size(), short_name) == 0 &&
           node[node.size() - short_name.size() - 1] == '.';
}

Result<const RtableTable*> RtableReport::table_of(std::string_view short_name,
                                                   std::string_view name_part) const {
    const RtableTable* found = nullptr;
    for (const RtableTable& t : tables) {
        if (!t.is_node(short_name)) continue;
        if (t.name.find(name_part) == std::string::npos) continue;
        if (found != nullptr)
            return fail(Errc::InvalidArgument, "node '" + std::string(short_name) + "' has more than one '" +
                                                   std::string(name_part) + "' table in this export ('" +
                                                   found->name + "' and '" + t.name +
                                                   "'); narrow the table name");
        found = &t;
    }
    if (found == nullptr)
        return fail(Errc::NotFound, "no '" + std::string(name_part) + "' table for node '" +
                                        std::string(short_name) + "' in this export");
    return found;
}

Result<RtableReport> parse_rtable_export(std::string_view text) {
    RtableReport out;
    std::size_t line = 0;
    std::size_t pos = 0;
    bool seen_magic = false;

    // ---- the provenance block ------------------------------------------------------------------
    while (pos < text.size()) {
        const auto nl = text.find('\n', pos);
        const std::string_view raw = text.substr(pos, nl == std::string_view::npos ? nl : nl - pos);
        const std::string_view l = trim(raw);
        if (!l.empty() && l.front() != '#') break;  // the first non-comment line starts the XML
        ++line;
        pos = nl == std::string_view::npos ? text.size() : nl + 1;
        if (l.empty()) continue;
        if (l.starts_with("#!")) {
            std::string_view rest = trim(l.substr(2));
            if (!rest.starts_with("netlab-opnet-rtable"))
                return perr(line, "expected the magic '#!netlab-opnet-rtable <version>'");
            auto v = to_double(trim(rest.substr(std::string_view("netlab-opnet-rtable").size())));
            if (!v) return perr(line, "the magic line carries no version number");
            out.header.version = static_cast<int>(*v);
            if (out.header.version != kRtableFormatVersion)
                return perr(line, "unsupported staging format version " + std::to_string(out.header.version));
            seen_magic = true;
            continue;
        }
        if (!l.starts_with("#@")) continue;  // an ordinary comment
        std::string_view rest = trim(l.substr(2));
        const auto sp = rest.find_first_of(" \t");
        const std::string key(rest.substr(0, sp));
        const std::string value(sp == std::string_view::npos ? std::string_view{} : trim(rest.substr(sp + 1)));
        if (key == "tool") out.header.tool = value;
        else if (key == "case") out.header.case_id = value;
        else if (key == "snapshot") out.header.snapshot = value;
        else if (key == "net_name") out.header.net_name = value;
        else if (key == "command") out.header.command = value;
        else if (key == "date") out.header.date = value;
        else if (key == "seed") {
            auto v = to_double(value);
            if (!v) return perr(line, "#@seed is not a number: '" + value + "'");
            out.header.seed = static_cast<std::uint64_t>(*v);
            out.header.has_seed = true;
        } else if (key == "duration") {
            auto v = to_double(value);
            if (!v) return perr(line, "#@duration is not a number: '" + value + "'");
            out.header.duration = *v;
            out.header.has_duration = true;
        } else {
            out.header.extra.emplace_back(key, value);
        }
    }
    if (!seen_magic) return perr(line, "the file does not start with '#!netlab-opnet-rtable 1'");

    // ---- the XML -------------------------------------------------------------------------------
    // A scanner rather than an XML library: the producer is one known converter, and the only
    // structures that matter are named `di` levels, the `Rows` array and the leaf cells.
    std::vector<Open> stack;
    std::vector<std::string> names;  // the non-structural `di` names, outermost first
    std::string pending_leaf;        // the cell key while its text is being collected
    std::string leaf_text;
    RtableTable table;
    bool in_table = false;  // a `di` named "TableTagElements" has been entered
    std::size_t rows_depth = 0;   // stack depth of the `ar n="Rows"` element, 0 = not in one
    std::size_t row_depth = 0;    // stack depth of the current row `di`, 0 = not in one
    bool have_row = false;
    RtableRow row;

    const auto flush_table = [&] {
        if (in_table && !table.rows.empty()) out.tables.push_back(table);
        in_table = false;
        table = RtableTable{};
    };

    while (pos < text.size()) {
        const auto lt = text.find('<', pos);
        if (lt == std::string_view::npos) break;
        if (!pending_leaf.empty()) leaf_text += unescape(text.substr(pos, lt - pos));
        line += static_cast<std::size_t>(std::count(text.begin() + static_cast<std::ptrdiff_t>(pos),
                                                    text.begin() + static_cast<std::ptrdiff_t>(lt), '\n'));
        const auto gt = text.find('>', lt);
        if (gt == std::string_view::npos) return perr(line, "a tag is not closed");
        std::string_view body = text.substr(lt + 1, gt - lt - 1);
        line += static_cast<std::size_t>(std::count(body.begin(), body.end(), '\n'));
        pos = gt + 1;
        if (body.empty()) return perr(line, "an empty tag '<>'");
        if (body.front() == '?' || body.front() == '!') continue;  // declaration or comment

        if (body.front() == '/') {  // a closing tag
            const std::string tag(trim(body.substr(1)));
            if (stack.empty() || stack.back().tag != tag)
                return perr(line, "closing tag '" + tag + "' does not match the open element");
            const Open closed = stack.back();
            stack.pop_back();
            if (!pending_leaf.empty() && (closed.tag == "s" || closed.tag == "t")) {
                if (have_row && stack.size() == row_depth)
                    row.cells.emplace_back(pending_leaf, std::string(trim(leaf_text)));
                pending_leaf.clear();
                leaf_text.clear();
            }
            if (have_row && stack.size() < row_depth) {
                table.rows.push_back(row);
                row = RtableRow{};
                have_row = false;
            }
            if (rows_depth != 0 && stack.size() < rows_depth) rows_depth = 0;
            if (closed.tag == "di" && !closed.name.empty() && !structural(closed.name)) {
                if (!names.empty() && names.back() == closed.name) names.pop_back();
            }
            if (closed.tag == "di" && closed.name == "TableTagElements") flush_table();
            continue;
        }

        const bool self_closing = body.back() == '/';
        if (self_closing) body.remove_suffix(1);
        const auto sp = body.find_first_of(" \t\r\n");
        const std::string tag(trim(body.substr(0, sp)));
        const std::string name = sp == std::string_view::npos ? std::string{} : attr(body.substr(sp), "n");

        if (self_closing) continue;  // carries no text and no children: nothing to track

        stack.push_back(Open{tag, name});
        if (tag == "di") {
            if (name == "TableTagElements") {
                // The two `di` levels just above are the table's category and its name, and the
                // non-structural names above those are the object path.
                in_table = true;
                table = RtableTable{};
                if (names.size() >= 2) {
                    table.name = names[names.size() - 1];
                    table.category = names[names.size() - 2];
                    std::string path;
                    for (std::size_t i = 0; i + 2 < names.size(); ++i) {
                        if (!path.empty()) path += '.';
                        path += names[i];
                    }
                    table.node = path;
                }
            } else if (!name.empty() && !structural(name)) {
                names.push_back(name);
            } else if (name.empty() && rows_depth != 0 && stack.size() == rows_depth + 1) {
                have_row = true;
                row_depth = stack.size();
                row = RtableRow{};
            }
            continue;
        }
        if (tag == "ar") {
            if (name == "Rows") rows_depth = stack.size();
            continue;
        }
        if (tag == "s" || tag == "t") {
            pending_leaf = name.empty() ? std::string("?") : name;
            leaf_text.clear();
            continue;
        }
    }
    flush_table();
    if (out.tables.empty()) return fail(Errc::Parse, "the export holds no table with any row");
    return out;
}

Result<RtableReport> load_rtable_export(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return fail(Errc::Io, "cannot open " + file.string());
    std::ostringstream buf;
    buf << in.rdbuf();
    auto r = parse_rtable_export(buf.str());
    if (!r) return fail(r.error().code, file.string() + ": " + r.error().message);
    return r;
}

Result<std::size_t> add_rtable_samples(const ValidationCase& c, const RtableReport& r,
                                        const RtableMapping& m, ReferenceSet& out) {
    if (!r.header.case_id.empty() && r.header.case_id != c.id)
        return fail(Errc::InvalidArgument, "this export was captured for case '" + r.header.case_id +
                                               "', not for '" + c.id + "'");
    if (!r.header.has_seed)
        return fail(Errc::InvalidArgument, "the export carries no #@seed, so its numbers cannot be a replication");
    if (r.header.snapshot.empty())
        return fail(Errc::InvalidArgument,
                    "the export carries no #@snapshot, so which of the case's routing-table "
                    "snapshots it holds is unknown");

    const std::string tail = " (" + r.header.snapshot + ")";
    std::size_t added = 0, matched_tag = 0;
    for (const StatTarget& t : c.stats) {
        if (!t.derived) continue;
        if (!t.key.name.starts_with(m.name_prefix)) continue;
        if (!t.key.name.ends_with(tail)) continue;
        ++matched_tag;
        const std::string prefix =
            t.key.name.substr(m.name_prefix.size(), t.key.name.size() - m.name_prefix.size() - tail.size());
        // The owner is "<node><owner_suffix>".
        if (!t.key.owner.ends_with(m.owner_suffix))
            return fail(Errc::InvalidArgument, "statistic owner '" + t.key.owner + "' does not end with '" +
                                                   m.owner_suffix + "', so its node cannot be named");
        const std::string node = t.key.owner.substr(0, t.key.owner.size() - m.owner_suffix.size());
        auto table = r.table_of(node, m.table_name_part);
        if (!table) return std::unexpected(table.error());
        double value = m.absent;
        bool found = false;
        for (const RtableRow& row : (*table)->rows) {
            const std::string* dest = row.cell(m.prefix_column);
            if (dest == nullptr || *dest != prefix) continue;
            const std::string* metric = row.cell(m.metric_column);
            if (metric == nullptr)
                return fail(Errc::Parse, "the row for " + prefix + " on " + node + " has no '" +
                                             m.metric_column + "' cell");
            auto v = to_double(*metric);
            if (!v)
                return fail(Errc::Parse, "the '" + m.metric_column + "' cell of " + prefix + " on " + node +
                                             " is not a number: '" + *metric + "'");
            if (found)
                return fail(Errc::InvalidArgument, "the table of " + node + " holds two rows for " + prefix +
                                                       ", so its metric is ambiguous");
            value = *v;
            found = true;
        }
        out.add_sample(t.key.to_string(), r.header.seed, value);
        ++added;
    }
    if (matched_tag == 0)
        return fail(Errc::InvalidArgument, "case '" + c.id + "' declares no routing-table statistic for the "
                                               "snapshot '" + r.header.snapshot + "'");
    return added;
}

Result<std::size_t> add_rtable_time_samples(const ValidationCase& c, const RtableReport& r,
                                            const RtableTimeMapping& m, ReferenceSet& out) {
    if (!r.header.case_id.empty() && r.header.case_id != c.id)
        return fail(Errc::InvalidArgument, "this export was captured for case '" + r.header.case_id +
                                               "', not for '" + c.id + "'");
    if (!r.header.has_seed)
        return fail(Errc::InvalidArgument, "the export carries no #@seed, so its numbers cannot be a replication");
    if (r.header.snapshot.empty())
        return fail(Errc::InvalidArgument,
                    "the export carries no #@snapshot, so which of the case's routing-table "
                    "snapshots it holds is unknown");

    const std::string want = m.name + " (" + r.header.snapshot + ")";
    std::size_t added = 0;
    for (const StatTarget& t : c.stats) {
        if (!t.derived) continue;
        if (t.key.name != want) continue;
        if (!t.key.owner.ends_with(m.owner_suffix))
            return fail(Errc::InvalidArgument, "statistic owner '" + t.key.owner + "' does not end with '" +
                                                   m.owner_suffix + "', so its node cannot be named");
        const std::string node = t.key.owner.substr(0, t.key.owner.size() - m.owner_suffix.size());
        auto table = r.table_of(node, m.table_name_part);
        if (!table) return std::unexpected(table.error());
        double latest = 0;
        bool found = false;
        for (const RtableRow& row : (*table)->rows) {
            const std::string* proto = row.cell(m.proto_column);
            if (proto == nullptr || *proto != m.proto_value) continue;
            const std::string* when = row.cell(m.time_column);
            if (when == nullptr)
                return fail(Errc::Parse, "a " + m.proto_value + " row of " + node + " has no '" +
                                             m.time_column + "' cell");
            auto v = to_double(*when);
            if (!v)
                return fail(Errc::Parse, "the '" + m.time_column + "' cell of a " + m.proto_value + " row of " +
                                             node + " is not a number: '" + *when + "'");
            if (!found || *v > latest) latest = *v;
            found = true;
        }
        // No route of this protocol at all is not "converged at time 0": there is no install time
        // to read, and inventing one would drag a timing distribution towards zero.
        if (!found)
            return fail(Errc::InvalidArgument, "the table of " + node + " holds no " + m.proto_value +
                                                   " row, so it has no install time for '" + want + "'");
        out.add_sample(t.key.to_string(), r.header.seed, latest);
        ++added;
    }
    return added;
}

}  // namespace netlab::validate
