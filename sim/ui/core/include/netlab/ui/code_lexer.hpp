// A LEXER, and only a lexer, for the author's own code.
//
// IT IS NOT A PARSER AND MUST NEVER BECOME ONE. It classifies comments, string and character
// literals, numbers, keywords and identifiers that are followed by `(`. That is the whole of
// what it knows, and that is the point: if it is wrong, text is coloured wrongly, and that is
// the whole of the damage it can do. A parser here would be a second C++ front end that
// disagrees with the one that compiles the model - which is the same argument `generate.hpp`
// makes for not checking the author's code, and `compile.hpp` makes for the determinism lint
// being a text scan.
//
// So there is deliberately no notion of a type, a declaration, a scope or a macro, and a
// "called name" is any identifier with a `(` after it - `if (` included, except that `if` is a
// keyword and keywords win. A real call through a function pointer is not found, and a function
// named in an expression without calling it is not found either. Both are correct outcomes for
// a thing whose output is a colour.
//
// THE STATE BETWEEN LINES. A `/* */` comment spans lines, so a line cannot be coloured on its
// own: `lex_line` takes the state the previous line ended in and returns the state this one
// ends in. That is exactly the shape a Qt syntax highlighter needs (it colours one block at a
// time and keeps an int of state per block), and it is the reason the per-line entry point is
// the primitive and whole-text `lex` is built on it rather than the other way round.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace netlab::ui {

enum class CodeTokenKind : std::uint8_t {
    Plain = 0,  // everything that is none of the below: operators, punctuation, whitespace
    Comment,    // // to end of line, or /* through */ across as many lines as it takes
    String,     // "..." including its quotes and its escapes
    Char,       // '...' including its quotes
    Number,     // a digit, and what a C++ numeric literal may carry after one
    Keyword,    // see `is_code_keyword`
    Call,       // an identifier with `(` after it, whitespace allowed between
};

// Runs of `Plain` are NOT emitted: a token list is the places that are not plain, in order, and
// never overlapping. A highlighter paints the listed spans and leaves the rest in the text
// colour, which is what it would do with an explicit Plain run anyway - and emitting them would
// triple the list for no reader.
struct CodeToken {
    std::size_t offset = 0;
    std::size_t length = 0;
    CodeTokenKind kind = CodeTokenKind::Plain;

    bool operator==(const CodeToken&) const = default;
};

// What a line can leave behind for the next one. Two states and no more: a block comment is the
// only construct in C++ that a line break does not end and that a lexer this simple can follow.
// A raw string literal (`R"(...)"`) also spans lines and is NOT followed - it is lexed as an
// ordinary string that ends at the line's end, so the lines after it are coloured as code. That
// is a known and accepted wrongness, recorded in sim/docs/ui-core.md rather than fixed with a
// third state, because the fix needs the delimiter carried across the line and this type is an
// int to a highlighter.
enum class CodeLexState : std::uint8_t { Normal = 0, BlockComment };

// Classifies one line - which must NOT contain a newline - appending to `out` with offsets
// relative to the start of the line. Returns the state the line ends in.
CodeLexState lex_line(std::string_view line, CodeLexState in, std::vector<CodeToken>& out);

// The whole text, with offsets relative to its start. Newlines fall between tokens.
std::vector<CodeToken> lex(std::string_view text);

// The keywords. C++23's own, plus nothing of ours: a KP of the process layer (`op_pk_create`) is
// an identifier followed by `(` and is coloured as a call, which is what it is. Adding our own
// names here would make the colouring a claim about what exists, and a model that calls
// something this build has never heard of would then be coloured as a mistake.
bool is_code_keyword(std::string_view word);

// Whether the keyword table is in order. The lookup is a binary search, so a word added out of
// order would be a keyword the lexer cannot find while it sits in the list in plain sight. The
// test suite asserts this; nothing else has a use for it.
bool keyword_table_is_sorted();

}  // namespace netlab::ui
