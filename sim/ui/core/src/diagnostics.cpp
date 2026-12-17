#include "netlab/ui/diagnostics.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace netlab::ui {
namespace {

// What a hostile or merely enormous compilation is allowed to cost. A template instantiation
// error is routinely thousands of lines and a `static_assert` in a header can produce megabytes;
// an editor that turned all of it into widgets would stop responding over a model whose author
// wrote one wrong type. The caps are generous enough that no real diagnostic is lost and small
// enough that the worst case is a list, not a hang. A capped set still SAYS it was capped, in
// the summary, because silently showing part of the output is the one failure that would make an
// author trust the list when they should not.
constexpr std::size_t kMaxDiagnostics = 500;
constexpr std::size_t kMaxContextLines = 40;
constexpr std::size_t kMaxMessageChars = 4000;

struct Marker {
    std::string_view word;
    DiagSeverity severity;
};

// Longest first: "fatal error" has to be tried before "error", or a fatal error is read as an
// error whose file name ends in " fatal".
constexpr std::array<Marker, 5> kMarkers{Marker{"fatal error", DiagSeverity::Fatal},
                                         Marker{"error", DiagSeverity::Error},
                                         Marker{"warning", DiagSeverity::Warning},
                                         Marker{"note", DiagSeverity::Note},
                                         Marker{"remark", DiagSeverity::Note}};

bool is_space_only(std::string_view s) {
    return s.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

std::string_view trim(std::string_view s) {
    const std::size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string_view::npos) return {};
    const std::size_t b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}

bool all_digits(std::string_view s) {
    if (s.empty()) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::size_t to_number(std::string_view s) {
    std::size_t n = 0;
    for (char c : s) {
        if (n > (static_cast<std::size_t>(-1) / 16)) return n;  // absurd, and not worth overflowing
        n = n * 10 + static_cast<std::size_t>(c - '0');
    }
    return n;
}

// "file:12:7" / "file:12" / "file" / "g++" -> the pieces. Parsed from the RIGHT, taking trailing
// `:<digits>` groups, so that a file name containing a colon keeps it.
void split_place(std::string_view place, RawDiagnostic& out) {
    std::string_view rest = trim(place);
    std::size_t numbers[2] = {0, 0};
    std::size_t found = 0;
    while (found < 2) {
        const std::size_t colon = rest.rfind(':');
        if (colon == std::string_view::npos) break;
        const std::string_view tail = rest.substr(colon + 1);
        if (!all_digits(tail)) break;
        numbers[found++] = to_number(tail);
        rest = rest.substr(0, colon);
    }
    out.file = std::string(rest);
    // Taken from the right: with two, the first found is the column; with one, it is the line.
    if (found == 2) {
        out.column = numbers[0];
        out.line = numbers[1];
    } else if (found == 1) {
        out.line = numbers[0];
    }
}

// Whether `line` is a diagnostic header, and what it says. The shape every compiler this product
// will meet emits: `<place>: <severity>: <message>`, with `<place>` sometimes absent (a driver
// error, "g++: error: unrecognized option").
bool read_header(std::string_view line, RawDiagnostic& out) {
    // The EARLIEST marker in the line wins, not the first in the table: a warning whose own
    // message happens to contain ": error: " is a warning, and taking the table's order would
    // read it as an error whose file name is most of the warning.
    std::size_t best = std::string_view::npos;
    DiagSeverity severity = DiagSeverity::Error;
    std::size_t word_len = 0;

    for (const Marker& m : kMarkers) {
        // The marker has to be a whole field: ": error:" or a line that STARTS "error:".
        std::size_t hit = std::string_view::npos;
        if (line.substr(0, m.word.size()) == m.word && line.size() > m.word.size() &&
            line[m.word.size()] == ':') {
            hit = 0;
        } else {
            std::size_t search = 0;
            while (true) {
                const std::size_t found = line.find(m.word, search);
                if (found == std::string_view::npos) break;
                const bool before = found >= 2 && line[found - 1] == ' ' && line[found - 2] == ':';
                const bool after =
                    found + m.word.size() < line.size() && line[found + m.word.size()] == ':';
                if (before && after) {
                    hit = found;
                    break;
                }
                search = found + 1;
            }
        }
        if (hit == std::string_view::npos) continue;
        if (best == std::string_view::npos || hit < best) {
            best = hit;
            severity = m.severity;
            word_len = m.word.size();
        }
    }
    if (best == std::string_view::npos) return false;

    out = RawDiagnostic{};
    out.severity = severity;
    // Up to the colon that ends the place: `line[best - 1]` is the space, `line[best - 2]` the colon.
    if (best >= 2) split_place(line.substr(0, best - 2), out);
    const std::size_t msg_at = best + word_len + 1;
    out.message = std::string(trim(line.substr(std::min(msg_at, line.size()))));
    if (out.message.size() > kMaxMessageChars) {
        // Cut at a UTF-8 character boundary: half a character would be an invalid string handed
        // to a view, which is the one way a message ABOUT the author's code could become a
        // problem of its own.
        std::size_t cut = kMaxMessageChars;
        while (cut > 0 && (static_cast<unsigned char>(out.message[cut]) & 0xc0) == 0x80) --cut;
        out.message.resize(cut);
        out.message += " ...";
    }
    return true;
}

}  // namespace

std::string_view to_string(DiagSeverity s) {
    switch (s) {
        case DiagSeverity::Note: return "note";
        case DiagSeverity::Warning: return "warning";
        case DiagSeverity::Error: return "error";
        case DiagSeverity::Fatal: return "fatal error";
    }
    return "?";
}

std::vector<RawDiagnostic> parse_compiler_output(std::string_view output) {
    std::vector<RawDiagnostic> out;
    // Lines seen before any diagnostic: the "In file included from ..." chain and the
    // "In member function ..." header, which a compiler prints BEFORE the diagnostic they belong
    // to. They are attached to the next one rather than thrown away.
    std::vector<std::string> pending;
    bool capped = false;

    std::size_t at = 0;
    while (at <= output.size()) {
        const std::size_t nl = output.find('\n', at);
        const std::size_t end = nl == std::string_view::npos ? output.size() : nl;
        const std::string_view line = output.substr(at, end - at);
        at = nl == std::string_view::npos ? output.size() + 1 : nl + 1;
        if (is_space_only(line)) continue;

        RawDiagnostic d;
        if (read_header(line, d)) {
            if (out.size() >= kMaxDiagnostics) {
                capped = true;
                continue;
            }
            d.context = std::move(pending);
            pending.clear();
            out.push_back(std::move(d));
            continue;
        }
        // Not a diagnostic: it belongs to the one above it, if there is one and it has room.
        if (!out.empty()) {
            if (out.back().context.size() < kMaxContextLines) {
                out.back().context.emplace_back(trim(line));
            }
            continue;
        }
        if (pending.size() < kMaxContextLines) pending.emplace_back(trim(line));
    }

    if (out.empty() && !pending.empty()) {
        // Output we could not read a single place out of. It is NOT success and it is not
        // nothing: it becomes one fatal diagnostic carrying what the compiler said, so that
        // whatever happens the author is shown something.
        RawDiagnostic d;
        d.severity = DiagSeverity::Fatal;
        d.message = "the compiler said something this editor could not read";
        d.context = std::move(pending);
        out.push_back(std::move(d));
    } else if (capped) {
        RawDiagnostic d;
        d.severity = DiagSeverity::Note;
        d.message = "more diagnostics followed and are not listed: the compiler emitted more than "
                    + std::to_string(kMaxDiagnostics);
        out.push_back(std::move(d));
    }
    return out;
}

// --- placing ---------------------------------------------------------------------------------

std::string CodeDiagnostic::summary() const {
    std::string s;
    if (in_author_code) {
        if (!owner.empty()) s += owner + " / ";
        s += std::string(to_string(block));
        if (line != 0) s += ", line " + std::to_string(line);
        if (column != 0) s += ":" + std::to_string(column);
    } else {
        s += "not in your code";
        if (!file.empty()) {
            s += " (" + file;
            if (line != 0) s += ":" + std::to_string(line);
            s += ")";
        }
    }
    s += ": ";
    s += to_string(severity);
    s += ": ";
    s += message;
    return s;
}

namespace {

// Whether the compiler's quoted file name IS this block's tag. Exact, or the tag at the end of a
// longer path behind a separator: a compiler is entitled to print the name it was given with a
// directory in front of it, and `my_mac/idle.enter` must not then stop resolving.
bool names_tag(std::string_view file, std::string_view tag) {
    if (file == tag) return true;
    if (file.size() <= tag.size()) return false;
    if (file.substr(file.size() - tag.size()) != tag) return false;
    const char before = file[file.size() - tag.size() - 1];
    return before == '/' || before == '\\';
}

bool names_file(std::string_view file, std::string_view other) {
    if (other.empty() || file.empty()) return false;
    if (file == other) return true;
    const auto base = [](std::string_view p) {
        const std::size_t slash = p.find_last_of("/\\");
        return slash == std::string_view::npos ? p : p.substr(slash + 1);
    };
    return base(file) == base(other);
}

}  // namespace

DiagnosticSet map_diagnostics(std::string_view output, const process::LineMap& map,
                              std::string_view generated_file) {
    std::vector<CodeDiagnostic> placed;
    for (RawDiagnostic& raw : parse_compiler_output(output)) {
        CodeDiagnostic d;
        d.severity = raw.severity;
        d.message = std::move(raw.message);
        d.file = raw.file;
        d.context = std::move(raw.context);
        d.line = raw.line;
        d.column = raw.column;

        const process::BlockSpan* span = nullptr;
        for (const process::BlockSpan& s : map.spans) {
            if (!s.tag.empty() && names_tag(raw.file, s.tag)) {
                span = &s;
                break;
            }
        }
        if (span != nullptr) {
            // The directives were on: the compiler has already given the author's own line.
            d.in_author_code = true;
            d.block = block_of(span->kind);
            d.owner = span->owner;
        } else if (names_file(raw.file, generated_file) && raw.line != 0) {
            // The directives were off, so the line is a line of the EMITTED unit. `at` is the
            // lookup for exactly this case, and a line of our own scaffolding resolves to no
            // span - which is "not in your code", correctly.
            if (const process::BlockSpan* by_line = map.at(raw.line); by_line != nullptr) {
                d.in_author_code = true;
                d.block = block_of(by_line->kind);
                d.owner = by_line->owner;
                d.line = map.author_line(raw.line);
            }
        }
        placed.push_back(std::move(d));
    }
    return DiagnosticSet(std::move(placed));
}

// --- the set -----------------------------------------------------------------------------------

std::size_t DiagnosticSet::count(DiagSeverity s) const {
    return static_cast<std::size_t>(
        std::count_if(items_.begin(), items_.end(),
                      [s](const CodeDiagnostic& d) { return d.severity == s; }));
}

std::size_t DiagnosticSet::elsewhere() const {
    return static_cast<std::size_t>(std::count_if(
        items_.begin(), items_.end(), [](const CodeDiagnostic& d) { return !d.in_author_code; }));
}

std::vector<const CodeDiagnostic*> DiagnosticSet::for_block(CodeBlock b,
                                                            std::string_view owner) const {
    std::vector<const CodeDiagnostic*> out;
    for (const CodeDiagnostic& d : items_) {
        if (d.in_author_code && d.block == b && d.owner == owner) out.push_back(&d);
    }
    return out;
}

namespace {

std::optional<DiagSeverity> worst_of(const std::vector<CodeDiagnostic>& items,
                                     std::string_view owner, bool (*wanted)(CodeBlock)) {
    std::optional<DiagSeverity> worst;
    for (const CodeDiagnostic& d : items) {
        if (!d.in_author_code || d.owner != owner || !wanted(d.block)) continue;
        if (!worst || d.severity > *worst) worst = d.severity;
    }
    return worst;
}

}  // namespace

std::optional<DiagSeverity> DiagnosticSet::worst_for_state(std::string_view state) const {
    return worst_of(items_, state, is_state_block);
}

std::optional<DiagSeverity> DiagnosticSet::worst_for_transition(std::string_view t) const {
    return worst_of(items_, t, is_transition_block);
}

std::string DiagnosticSet::summary() const {
    if (items_.empty()) return "no diagnostics";
    const auto plural = [](std::size_t n, const char* one, const char* many) {
        return std::to_string(n) + " " + (n == 1 ? one : many);
    };
    std::string s;
    const std::size_t fatal = count(DiagSeverity::Fatal);
    const std::size_t errors = count(DiagSeverity::Error);
    const std::size_t warnings = count(DiagSeverity::Warning);
    if (fatal != 0) s += plural(fatal, "fatal error", "fatal errors");
    if (errors != 0) s += (s.empty() ? "" : ", ") + plural(errors, "error", "errors");
    if (warnings != 0) s += (s.empty() ? "" : ", ") + plural(warnings, "warning", "warnings");
    if (s.empty()) s += plural(count(DiagSeverity::Note), "note", "notes");
    if (const std::size_t other = elsewhere(); other != 0) {
        s += ", " + std::to_string(other) + " not in your code";
    }
    return s;
}

}  // namespace netlab::ui
