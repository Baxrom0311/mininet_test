// The lexer. Every case here is about a COLOUR and nothing else: the worst a wrong answer can do
// is colour text wrongly, which is why there is no parser behind it.
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "netlab/ui/code_lexer.hpp"

using netlab::ui::CodeLexState;
using netlab::ui::CodeToken;
using netlab::ui::CodeTokenKind;
using netlab::ui::lex;
using netlab::ui::lex_line;

namespace {

// The text each token covers, for an assertion that reads like the source it is about.
std::vector<std::pair<std::string, CodeTokenKind>> pieces(std::string_view text) {
    std::vector<std::pair<std::string, CodeTokenKind>> out;
    for (const CodeToken& t : lex(text)) {
        out.emplace_back(std::string(text.substr(t.offset, t.length)), t.kind);
    }
    return out;
}

bool has(std::string_view text, std::string_view piece, CodeTokenKind kind) {
    for (const auto& [s, k] : pieces(text)) {
        if (s == piece && k == kind) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("the keyword table is in order, or the binary search misses words that are in it") {
    CHECK(netlab::ui::keyword_table_is_sorted());
    CHECK(netlab::ui::is_code_keyword("while"));
    CHECK(netlab::ui::is_code_keyword("alignas"));
    CHECK(netlab::ui::is_code_keyword("xor_eq"));
    CHECK_FALSE(netlab::ui::is_code_keyword("op_pk_send"));
    CHECK_FALSE(netlab::ui::is_code_keyword("whil"));
    CHECK_FALSE(netlab::ui::is_code_keyword(""));
}

TEST_CASE("the five things it classifies, on one line of a real block") {
    const std::string line = R"(if (seen > 10) op_stat_write(stat_, 1.5);  // enough)";
    CHECK(has(line, "if", CodeTokenKind::Keyword));
    CHECK(has(line, "op_stat_write", CodeTokenKind::Call));
    CHECK(has(line, "10", CodeTokenKind::Number));
    CHECK(has(line, "1.5", CodeTokenKind::Number));
    CHECK(has(line, "// enough", CodeTokenKind::Comment));
    // `seen` and `stat_` are plain: an identifier that is not called is not coloured, which is
    // the whole of what "not a parser" means here.
    CHECK_FALSE(has(line, "seen", CodeTokenKind::Call));
    CHECK_FALSE(has(line, "stat_", CodeTokenKind::Call));
}

TEST_CASE("a called name is an identifier with a bracket after it, whitespace allowed") {
    CHECK(has("f(1)", "f", CodeTokenKind::Call));
    CHECK(has("f  (1)", "f", CodeTokenKind::Call));
    CHECK_FALSE(has("f = 1", "f", CodeTokenKind::Call));
    // A keyword wins: `if (` is a keyword, not a call, because that is what it is.
    CHECK(has("if (x)", "if", CodeTokenKind::Keyword));
    CHECK_FALSE(has("if (x)", "if", CodeTokenKind::Call));
}

TEST_CASE("literals carry their quotes and an escape does not end them") {
    CHECK(has(R"(s = "a\"b";)", R"("a\"b")", CodeTokenKind::String));
    CHECK(has(R"(c = '\n';)", R"('\n')", CodeTokenKind::Char));
    // An unterminated literal runs to the end of the line: that is what an author in the middle
    // of typing one has, and colouring the rest of the file as a string would be the one wrong
    // answer a person notices.
    CHECK(has("s = \"half", "\"half", CodeTokenKind::String));
}

TEST_CASE("a number is what follows a digit, and nothing that merely contains one") {
    CHECK(has("x = 0x1fULL;", "0x1fULL", CodeTokenKind::Number));
    CHECK(has("x = 1.5e-3f;", "1.5e-3f", CodeTokenKind::Number));
    CHECK(has("x = 1'000'000;", "1'000'000", CodeTokenKind::Number));
    CHECK_FALSE(has("abc1 = 2;", "abc1", CodeTokenKind::Number));
    CHECK(has("abc1 = 2;", "2", CodeTokenKind::Number));
}

TEST_CASE("a block comment crosses lines, which is why the state is carried") {
    const std::string text = "a();\n/* one\n   two */ b();\n";
    CHECK(has(text, "a", CodeTokenKind::Call));
    CHECK(has(text, "b", CodeTokenKind::Call));
    CHECK(has(text, "/* one", CodeTokenKind::Comment));
    CHECK(has(text, "   two */", CodeTokenKind::Comment));

    SECTION("the state a line ends in is what it says it is") {
        std::vector<CodeToken> out;
        CHECK(lex_line("/* open", CodeLexState::Normal, out) == CodeLexState::BlockComment);
        out.clear();
        CHECK(lex_line("still open", CodeLexState::BlockComment, out) == CodeLexState::BlockComment);
        REQUIRE(out.size() == 1);
        CHECK(out[0].kind == CodeTokenKind::Comment);
        out.clear();
        CHECK(lex_line("done */ x();", CodeLexState::BlockComment, out) == CodeLexState::Normal);
        CHECK(out.size() == 2);
    }
    SECTION("a line comment never leaves the line open") {
        std::vector<CodeToken> out;
        CHECK(lex_line("// /* not open", CodeLexState::Normal, out) == CodeLexState::Normal);
    }
}

TEST_CASE("tokens never overlap and are in order, on text that mixes everything") {
    const std::string text =
        "/* head */ int n = 0x10; // tail\n"
        "if (n > 1) { f(\"a/*b\"); } /* c\n"
        "d */ g('x');\n";
    std::size_t at = 0;
    for (const CodeToken& t : lex(text)) {
        CHECK(t.offset >= at);
        CHECK(t.length > 0);
        CHECK(t.offset + t.length <= text.size());
        at = t.offset + t.length;
    }
    // A `/*` inside a string does not open a comment.
    CHECK(has(text, "\"a/*b\"", CodeTokenKind::String));
    CHECK(has(text, "g", CodeTokenKind::Call));
}

TEST_CASE("empty and odd input") {
    CHECK(lex("").empty());
    CHECK(lex("\n\n\n").empty());
    CHECK(has("x = 1;\r\n", "1", CodeTokenKind::Number));
    // A byte above ASCII is an identifier character here, so a name in another script is a name
    // and not a run of punctuation.
    CHECK(has("\xc3\xa9t\xc3\xa9(1)", "\xc3\xa9t\xc3\xa9", CodeTokenKind::Call));
}
