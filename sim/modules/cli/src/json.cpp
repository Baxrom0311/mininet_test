#include "netlab/cli/json.hpp"

#include <array>

#include "netlab/cli/format.hpp"

namespace netlab::cli {

std::string json_escape(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 2);
    for (char c : text) {
        const auto u = static_cast<unsigned char>(c);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (u < 0x20) {
                    out += "\\u00";
                    out += kHex[u >> 4];
                    out += kHex[u & 0xF];
                } else {
                    out += c;
                }
        }
    }
    return out;
}

void JsonWriter::newline_indent() {
    if (indent_ <= 0) return;
    buf_ += '\n';
    buf_.append(static_cast<std::size_t>(indent_) * stack_.size(), ' ');
}

void JsonWriter::sep() {
    if (pending_key_) {  // the key already emitted the separator
        pending_key_ = false;
        return;
    }
    if (stack_.empty()) return;
    if (!first_.back()) buf_ += ',';
    first_.back() = false;
    newline_indent();
}

JsonWriter& JsonWriter::begin_object() {
    sep();
    buf_ += '{';
    stack_.push_back('{');
    first_.push_back(true);
    return *this;
}

JsonWriter& JsonWriter::begin_object(std::string_view k) { return key(k).begin_object(); }

JsonWriter& JsonWriter::end_object() {
    if (stack_.empty() || stack_.back() != '{') {
        buf_ += "!unbalanced";
        return *this;
    }
    const bool empty = first_.back();
    stack_.pop_back();
    first_.pop_back();
    if (!empty) newline_indent();
    buf_ += '}';
    return *this;
}

JsonWriter& JsonWriter::begin_array() {
    sep();
    buf_ += '[';
    stack_.push_back('[');
    first_.push_back(true);
    return *this;
}

JsonWriter& JsonWriter::begin_array(std::string_view k) { return key(k).begin_array(); }

JsonWriter& JsonWriter::end_array() {
    if (stack_.empty() || stack_.back() != '[') {
        buf_ += "!unbalanced";
        return *this;
    }
    const bool empty = first_.back();
    stack_.pop_back();
    first_.pop_back();
    if (!empty) newline_indent();
    buf_ += ']';
    return *this;
}

JsonWriter& JsonWriter::key(std::string_view k) {
    sep();
    buf_ += '"';
    buf_ += json_escape(k);
    buf_ += "\":";
    if (indent_ > 0) buf_ += ' ';
    pending_key_ = true;
    return *this;
}

JsonWriter& JsonWriter::value(std::string_view v) {
    sep();
    buf_ += '"';
    buf_ += json_escape(v);
    buf_ += '"';
    return *this;
}

JsonWriter& JsonWriter::value(double v) {
    sep();
    // JSON has no NaN/Infinity: emit them as strings so a reader never sees invalid JSON.
    const std::string s = fmt_double(v);
    if (s == "nan" || s == "inf" || s == "-inf") {
        buf_ += '"';
        buf_ += s;
        buf_ += '"';
    } else {
        buf_ += s;
    }
    return *this;
}

JsonWriter& JsonWriter::value(std::int64_t v) {
    sep();
    buf_ += fmt_i64(v);
    return *this;
}

JsonWriter& JsonWriter::value(std::uint64_t v) {
    sep();
    buf_ += fmt_u64(v);
    return *this;
}

JsonWriter& JsonWriter::value(bool v) {
    sep();
    buf_ += v ? "true" : "false";
    return *this;
}

JsonWriter& JsonWriter::raw_number(std::string_view text) {
    const bool numeric = !text.empty() && text.find_first_not_of("+-0123456789.eE") == std::string_view::npos &&
                         text.find_first_of("0123456789") != std::string_view::npos;
    if (!numeric) return value(text);
    sep();
    buf_ += text;
    return *this;
}

JsonWriter& JsonWriter::null() {
    sep();
    buf_ += "null";
    return *this;
}

std::string JsonWriter::str() const {
    std::string out = buf_;
    if (!stack_.empty()) out += "!unbalanced";
    out += '\n';
    return out;
}

}  // namespace netlab::cli
