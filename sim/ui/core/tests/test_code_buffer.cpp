// The code buffer and its own undo stack: what typing in a block window costs, and what it must
// never cost the document.
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "netlab/ui/code_buffer.hpp"

using netlab::ui::CodeBuffer;

namespace {

// Types `s` one character at a time at the end, which is what a window reports keystroke by
// keystroke and the only thing the run-merging rule can be tested against.
void type(CodeBuffer& b, std::string_view s) {
    for (char c : s) b.insert(b.text().size(), std::string_view(&c, 1));
}

}  // namespace

TEST_CASE("loading is not an edit") {
    CodeBuffer b;
    b.load("op_pk_send(pk, 0);\n");
    CHECK(b.text() == "op_pk_send(pk, 0);\n");
    CHECK_FALSE(b.dirty());
    CHECK_FALSE(b.can_undo());
    CHECK(b.undo_depth() == 0);
}

TEST_CASE("a run of typing is one undo entry, and a newline ends it") {
    CodeBuffer b;
    b.load("");
    type(b, "seen");
    CHECK(b.text() == "seen");
    CHECK(b.undo_depth() == 1);
    REQUIRE(b.undo());
    CHECK(b.text().empty());
    REQUIRE(b.redo());
    CHECK(b.text() == "seen");

    type(b, " = 1;\nnext");
    // Four entries: "seen", then " = 1;" - a new run, because the undo and redo above closed the
    // one before it - then the newline on its own, then "next".
    CHECK(b.undo_depth() == 4);
    REQUIRE(b.undo());
    CHECK(b.text() == "seen = 1;\n");
    REQUIRE(b.undo());
    CHECK(b.text() == "seen = 1;");
}

TEST_CASE("a run is broken by hand, so the next keystroke starts a new entry") {
    CodeBuffer b;
    b.load("");
    type(b, "ab");
    b.break_run();
    type(b, "cd");
    CHECK(b.undo_depth() == 2);
    REQUIRE(b.undo());
    CHECK(b.text() == "ab");
}

TEST_CASE("rubbing out merges backwards and undoes in one") {
    CodeBuffer b;
    b.load("abcdef");
    for (int i = 0; i < 3; ++i) b.erase(b.text().size() - 1, 1);
    CHECK(b.text() == "abc");
    CHECK(b.undo_depth() == 1);
    REQUIRE(b.undo());
    CHECK(b.text() == "abcdef");
}

TEST_CASE("a new edit discards the redo branch") {
    CodeBuffer b;
    b.load("");
    type(b, "one");
    REQUIRE(b.undo());
    CHECK(b.can_redo());
    type(b, "two");
    CHECK_FALSE(b.can_redo());
    CHECK(b.text() == "two");
}

TEST_CASE("set_text records the one span that differs") {
    CodeBuffer b;
    b.load("int seen = 0;\nseen += 1;\n");
    REQUIRE(b.set_text("int seen = 0;\nseen += 2;\n"));
    CHECK(b.undo_depth() == 1);
    REQUIRE(b.undo());
    CHECK(b.text() == "int seen = 0;\nseen += 1;\n");

    SECTION("identical text is not an edit") {
        CodeBuffer same;
        same.load("x");
        CHECK_FALSE(same.set_text("x"));
        CHECK(same.undo_depth() == 0);
    }
    SECTION("an edit at the very start, and at the very end") {
        CodeBuffer c;
        c.load("bcd");
        REQUIRE(c.set_text("abcd"));
        CHECK(c.text() == "abcd");
        REQUIRE(c.undo());
        CHECK(c.text() == "bcd");
        REQUIRE(c.set_text(""));
        CHECK(c.text().empty());
        REQUIRE(c.undo());
        CHECK(c.text() == "bcd");
    }
}

TEST_CASE("the caret follows what was put in, so an undo can be shown") {
    CodeBuffer b;
    b.load("abcdef");
    b.replace(2, 2, "XY");
    CHECK(b.text() == "abXYef");
    CHECK(b.caret() == 4);
    REQUIRE(b.undo());
    CHECK(b.caret() == 4);  // "cd" is back, and it ends where it ended
}

TEST_CASE("an out-of-range edit is clamped rather than refused") {
    CodeBuffer b;
    b.load("ab");
    b.insert(99, "c");
    CHECK(b.text() == "abc");
    b.erase(1, 99);
    CHECK(b.text() == "a");
    b.erase(5, 5);  // nothing at all
    CHECK(b.text() == "a");
}

TEST_CASE("committing clears the dirty flag and keeps the history") {
    CodeBuffer b;
    b.load("a");
    type(b, "bc");
    CHECK(b.dirty());
    b.mark_committed();
    CHECK_FALSE(b.dirty());
    CHECK(b.committed() == "abc");
    // An author who commits and then presses undo means "take that back".
    REQUIRE(b.can_undo());
    REQUIRE(b.undo());
    CHECK(b.text() == "a");
    CHECK(b.dirty());  // it no longer holds what the document holds
}

TEST_CASE("the history is bounded, oldest first, and never loses the newest entry") {
    CodeBuffer b;
    b.load("");
    b.set_budget(2048);
    for (int i = 0; i < 200; ++i) {
        b.break_run();
        b.insert(b.text().size(), std::string(64, 'x'));
    }
    CHECK(b.forgotten() > 0);
    // Bounded by the budget plus the text itself plus the one entry that is never forgotten -
    // stated loosely on purpose: the number this asserts is "it does not grow with the session",
    // not an exact byte count of a std::string's capacity policy.
    CHECK(b.footprint() < 2048 + b.text().size() + 4096);
    REQUIRE(b.can_undo());  // the last keystroke is always undoable
    const std::string before = b.text();
    REQUIRE(b.undo());
    CHECK(b.text().size() == before.size() - 64);
}

TEST_CASE("lines are 1-based and a trailing newline makes an empty last line") {
    CodeBuffer b;
    b.load("one\ntwo\n");
    CHECK(b.line_count() == 3);
    CHECK(b.line_of(0) == 1);
    CHECK(b.column_of(0) == 1);
    CHECK(b.line_of(4) == 2);
    CHECK(b.column_of(4) == 1);
    CHECK(b.line_of(6) == 2);
    CHECK(b.column_of(6) == 3);
    CHECK(b.offset_of_line(2) == 4);
    CHECK(b.offset_of_line(3) == 8);
    CHECK(b.offset_of_line(99) == 8);
    // A diagnostic's (line, column) becomes a place, clamped into the line it names.
    CHECK(b.offset_of(2, 3) == 6);
    CHECK(b.offset_of(2, 99) == 7);
    CHECK(b.offset_of(1, 1) == 0);

    SECTION("a text with no newline is one line") {
        CodeBuffer one;
        one.load("just this");
        CHECK(one.line_count() == 1);
        CHECK(one.line_of(9) == 1);
        CHECK(one.column_of(9) == 10);
    }
    SECTION("an empty text is one line") {
        CodeBuffer none;
        CHECK(none.line_count() == 1);
        CHECK(none.offset_of(1, 1) == 0);
        CHECK(none.offset_of(5, 5) == 0);
    }
}
