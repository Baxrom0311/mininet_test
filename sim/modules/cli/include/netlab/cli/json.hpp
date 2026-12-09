#pragma once
// Minimal deterministic JSON writer: members appear in the order they are added, numbers go
// through fmt_double/fmt_u64, strings are escaped to plain ASCII-safe JSON (control characters
// as \uXXXX, bytes >= 0x80 passed through unchanged as UTF-8).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netlab::cli {

std::string json_escape(std::string_view text);

class JsonWriter {
public:
    explicit JsonWriter(int indent = 2) : indent_(indent) {}

    JsonWriter& begin_object();
    JsonWriter& begin_object(std::string_view key);
    JsonWriter& end_object();
    JsonWriter& begin_array();
    JsonWriter& begin_array(std::string_view key);
    JsonWriter& end_array();

    JsonWriter& key(std::string_view k);  // next value belongs to this member
    JsonWriter& value(std::string_view v);
    JsonWriter& value(const char* v) { return value(std::string_view(v)); }
    JsonWriter& value(double v);
    JsonWriter& value(std::int64_t v);
    JsonWriter& value(std::uint64_t v);
    JsonWriter& value(bool v);
    JsonWriter& null();
    // Emits `text` verbatim as a number. The caller guarantees it is a JSON number (the CLI only
    // ever passes what fmt_double/fmt_u64/fmt_i64 produced); anything else is emitted as a
    // string so the document stays valid JSON.
    JsonWriter& raw_number(std::string_view text);

    JsonWriter& member(std::string_view k, std::string_view v) { return key(k).value(v); }
    JsonWriter& member(std::string_view k, const char* v) { return key(k).value(v); }
    JsonWriter& member(std::string_view k, double v) { return key(k).value(v); }
    JsonWriter& member(std::string_view k, std::int64_t v) { return key(k).value(v); }
    JsonWriter& member(std::string_view k, std::uint64_t v) { return key(k).value(v); }
    JsonWriter& member(std::string_view k, bool v) { return key(k).value(v); }

    // Finished document with a trailing newline. Unbalanced containers are reported as a
    // "!unbalanced" suffix rather than throwing (a bug in the caller must be visible, not silent).
    std::string str() const;
    bool balanced() const { return stack_.empty(); }

private:
    void sep();
    void newline_indent();
    std::string buf_;
    std::vector<char> stack_;  // '{' or '['
    std::vector<bool> first_;
    int indent_;
    bool pending_key_ = false;
};

}  // namespace netlab::cli
