// A COMPILER'S OUTPUT, TURNED BACK INTO PLACES IN THE AUTHOR'S OWN CODE. Phase 3.4 of
// sim/docs/model-authoring.md - the stage that design calls the one deciding "whether the feature
// is a product or a demonstration".
//
// WHAT MAKES THIS POSSIBLE, AND WHY NOTHING HERE GUESSES. `generate()` wraps every author block
// in `#line 1 "<origin>/<owner>.<kind>"`, so a compiler's own diagnostic says which block it is
// about and quotes the author's own line within it. This layer therefore does not have to work
// out WHERE a diagnostic belongs - the compiler already said - and the only hard part is reading
// what the compiler wrote. `process::LineMap::by_tag` turns the quoted name back into the block;
// `at` / `author_line` are the fallback for a unit generated with the directives off.
//
// PARSE DEFENSIVELY, AND NEVER DROP. A compiler emits notes, nested include contexts, caret
// lines, "In member function" headers and multi-line template spew. A diagnostic whose file name
// is not one of ours - a system header, our own generated scaffolding - is KEPT and reported as
// "not in your code", never dropped: dropping it would hide a real error, and the one error that
// matters most to an author is often the one in a header they have never opened.
//
// IT IS A TEXT SCAN AND NOT A GRAMMAR. Compilers do not document their output format and change
// it between releases. Everything here degrades to "an error happened, here is what it said":
// a line this parser does not recognise becomes part of the previous diagnostic's own text, and
// output it recognises nothing in becomes one diagnostic carrying the whole of it. There is no
// input for which the author is shown nothing.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/process/generate.hpp"
#include "netlab/ui/code_block.hpp"

namespace netlab::ui {

enum class DiagSeverity : std::uint8_t {
    Note = 0,  // a compiler's own "note:", and anything attached to a diagnostic above it
    Warning,
    Error,
    Fatal,  // "fatal error:", and a compiler that failed without saying anything we could read
};

std::string_view to_string(DiagSeverity s);

// One place a compiler named, before anything of ours is known about it. This is the raw shape:
// the file exactly as quoted, the numbers exactly as given (0 = not given).
struct RawDiagnostic {
    std::string file;
    std::size_t line = 0;
    std::size_t column = 0;
    DiagSeverity severity = DiagSeverity::Error;
    std::string message;
    // The lines the compiler put with it and that are not themselves diagnostics: the
    // "In member function ..." header above it, the source excerpt and the caret under it, the
    // "In file included from" chain. Kept verbatim, in order, because they are frequently the
    // part that explains the message.
    std::vector<std::string> context;
};

// Everything a compiler said, in the order it said it. Never empty for output that is not
// whitespace: text that matches nothing becomes one `Fatal` whose message is that text, because
// a compiler that refused a unit and whose complaint we cannot read must not look like success.
std::vector<RawDiagnostic> parse_compiler_output(std::string_view output);

// One diagnostic, placed. `in_author_code` is the whole of the distinction this layer exists to
// draw: true, and `block`/`owner`/`line`/`column` say where in the author's own text to put the
// mark; false, and the author is told that the trouble is not in anything they wrote, together
// with what the compiler said about it.
struct CodeDiagnostic {
    DiagSeverity severity = DiagSeverity::Error;
    std::string message;
    bool in_author_code = false;
    CodeBlock block = CodeBlock::Header;
    std::string owner;         // the state or transition name; empty for a model-wide block
    std::size_t line = 0;      // 1-based, in the AUTHOR's block; 0 = the compiler gave none
    std::size_t column = 0;    // 1-based; 0 = the compiler gave none
    std::string file;          // what the compiler quoted, verbatim
    std::vector<std::string> context;

    // What a status line or a list row says: "idle / enter, line 3: 'seen' was not declared".
    std::string summary() const;
};

// Everything one compile said about one model.
class DiagnosticSet {
public:
    DiagnosticSet() = default;
    explicit DiagnosticSet(std::vector<CodeDiagnostic> items) : items_(std::move(items)) {}

    const std::vector<CodeDiagnostic>& items() const { return items_; }
    bool empty() const { return items_.empty(); }
    std::size_t count(DiagSeverity s) const;
    // How many are not in anything the author wrote. Shown as a number rather than hidden: it is
    // the signal that the trouble is in the product and not in the model.
    std::size_t elsewhere() const;

    // Everything about one block, in the order the compiler said it.
    std::vector<const CodeDiagnostic*> for_block(CodeBlock b, std::string_view owner) const;
    // The worst thing said about either block of one state, or about either block of one
    // transition (by its NAME, which is what a `#line` tag carries). Nothing when there is none,
    // which is what the diagram asks in order to decide whether to mark it.
    std::optional<DiagSeverity> worst_for_state(std::string_view state) const;
    std::optional<DiagSeverity> worst_for_transition(std::string_view transition) const;

    // One line for a status bar: "3 errors, 1 warning, 2 not in your code".
    std::string summary() const;

private:
    std::vector<CodeDiagnostic> items_;
};

// Place every diagnostic of `output` against `map`.
//
// `generated_file` is the name the emitted unit itself was compiled under (the cache's `.cpp`).
// A diagnostic quoting THAT file is a diagnostic about our own scaffolding when the directives
// were on, and the one case `LineMap::at` can still place when they were off - which is why the
// name is passed in rather than guessed at. Empty: no file is treated as the generated unit.
DiagnosticSet map_diagnostics(std::string_view output, const process::LineMap& map,
                              std::string_view generated_file = {});

}  // namespace netlab::ui
