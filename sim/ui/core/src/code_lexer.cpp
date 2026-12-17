#include "netlab/ui/code_lexer.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace netlab::ui {
namespace {

bool is_ident_start(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || c == '_' || u >= 0x80;
}
bool is_ident(char c) {
    const auto u = static_cast<unsigned char>(c);
    return is_ident_start(c) || (u >= '0' && u <= '9');
}
bool is_digit(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u >= '0' && u <= '9';
}

// Sorted, so that the lookup is a binary search and the list can be read as a list. C++23's
// keywords, including the alternative operator spellings - an author who writes `and` means the
// operator, and colouring it as a name would be the one case where the colour says something
// false about what the compiler will do. Nothing of OURS is here, and no library type either:
// `size_t` and `int32_t` are names a header declares, not words the language reserves, and a
// colouring that claimed otherwise would be a claim about what exists.
//
// `keyword_table_is_sorted()` is asserted by the test suite: an addition out of order would make
// the binary search miss a keyword that is right there in the list.
constexpr std::array<std::string_view, 92> kKeywords{
    "alignas",      "alignof",   "and",        "and_eq",      "asm",         "auto",
    "bitand",       "bitor",     "bool",       "break",       "case",        "catch",
    "char",         "char16_t",  "char32_t",   "char8_t",     "class",       "co_await",
    "co_return",    "co_yield",  "compl",      "concept",     "const",       "const_cast",
    "consteval",    "constexpr", "constinit",  "continue",    "decltype",    "default",
    "delete",       "do",        "double",     "dynamic_cast", "else",       "enum",
    "explicit",     "export",    "extern",     "false",       "float",       "for",
    "friend",       "goto",      "if",         "inline",      "int",         "long",
    "mutable",      "namespace", "new",        "noexcept",    "not",         "not_eq",
    "nullptr",      "operator",  "or",         "or_eq",       "private",     "protected",
    "public",       "register",  "reinterpret_cast", "requires", "return",    "short",
    "signed",       "sizeof",    "static",     "static_assert", "static_cast", "struct",
    "switch",       "template",  "this",       "thread_local", "throw",      "true",
    "try",          "typedef",   "typeid",     "typename",    "union",       "unsigned",
    "using",        "virtual",   "void",       "volatile",    "wchar_t",     "while",
    "xor",          "xor_eq"};

void emit(std::vector<CodeToken>& out, std::size_t offset, std::size_t length,
          CodeTokenKind kind) {
    if (length == 0) return;
    out.push_back(CodeToken{offset, length, kind});
}

}  // namespace

bool is_code_keyword(std::string_view word) {
    return std::binary_search(kKeywords.begin(), kKeywords.end(), word);
}

bool keyword_table_is_sorted() {
    return std::is_sorted(kKeywords.begin(), kKeywords.end());
}

CodeLexState lex_line(std::string_view line, CodeLexState in, std::vector<CodeToken>& out) {
    const std::size_t n = line.size();
    std::size_t i = 0;

    if (in == CodeLexState::BlockComment) {
        const std::size_t end = line.find("*/");
        if (end == std::string_view::npos) {
            emit(out, 0, n, CodeTokenKind::Comment);
            return CodeLexState::BlockComment;
        }
        emit(out, 0, end + 2, CodeTokenKind::Comment);
        i = end + 2;
    }

    while (i < n) {
        const char c = line[i];

        // Comments.
        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            emit(out, i, n - i, CodeTokenKind::Comment);
            return CodeLexState::Normal;
        }
        if (c == '/' && i + 1 < n && line[i + 1] == '*') {
            const std::size_t end = line.find("*/", i + 2);
            if (end == std::string_view::npos) {
                emit(out, i, n - i, CodeTokenKind::Comment);
                return CodeLexState::BlockComment;
            }
            emit(out, i, end + 2 - i, CodeTokenKind::Comment);
            i = end + 2;
            continue;
        }

        // Literals. An unterminated one runs to the end of the line and is coloured as what it
        // was trying to be, which is what the author is in the middle of typing.
        if (c == '"' || c == '\'') {
            const char quote = c;
            std::size_t j = i + 1;
            while (j < n) {
                if (line[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == quote) {
                    ++j;
                    break;
                }
                ++j;
            }
            j = std::min(j, n);
            emit(out, i, j - i, quote == '"' ? CodeTokenKind::String : CodeTokenKind::Char);
            i = j;
            continue;
        }

        // Numbers. A digit, then everything a numeric literal may carry: digits, letters (hex,
        // the suffixes, `0x`, `e`), `'` as a digit separator, `.`, and a sign only right after an
        // exponent letter. `1.e+3f` is one token; `a.b` is not a number because it does not start
        // with a digit.
        if (is_digit(c)) {
            std::size_t j = i + 1;
            while (j < n) {
                const char d = line[j];
                if (is_ident(d) || is_digit(d) || d == '.' || d == '\'') {
                    ++j;
                    continue;
                }
                if ((d == '+' || d == '-') && j > i) {
                    const char prev = line[j - 1];
                    if (prev == 'e' || prev == 'E' || prev == 'p' || prev == 'P') {
                        ++j;
                        continue;
                    }
                }
                break;
            }
            emit(out, i, j - i, CodeTokenKind::Number);
            i = j;
            continue;
        }

        // Identifiers: a keyword, a called name, or nothing worth colouring.
        if (is_ident_start(c)) {
            std::size_t j = i + 1;
            while (j < n && is_ident(line[j])) ++j;
            const std::string_view word = line.substr(i, j - i);
            if (is_code_keyword(word)) {
                emit(out, i, j - i, CodeTokenKind::Keyword);
            } else {
                std::size_t k = j;
                while (k < n && (line[k] == ' ' || line[k] == '\t')) ++k;
                if (k < n && line[k] == '(') emit(out, i, j - i, CodeTokenKind::Call);
            }
            i = j;
            continue;
        }

        ++i;  // plain: operators, punctuation, whitespace
    }
    return CodeLexState::Normal;
}

std::vector<CodeToken> lex(std::string_view text) {
    std::vector<CodeToken> out;
    std::vector<CodeToken> line_tokens;
    CodeLexState state = CodeLexState::Normal;
    std::size_t at = 0;
    while (at <= text.size()) {
        const std::size_t nl = text.find('\n', at);
        const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
        line_tokens.clear();
        state = lex_line(text.substr(at, end - at), state, line_tokens);
        for (CodeToken t : line_tokens) {
            t.offset += at;
            out.push_back(t);
        }
        if (nl == std::string_view::npos) break;
        at = nl + 1;
    }
    return out;
}

}  // namespace netlab::ui
