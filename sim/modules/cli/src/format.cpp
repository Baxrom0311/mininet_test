#include "netlab/cli/format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <system_error>

namespace netlab::cli {

std::string fmt_double(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    std::array<char, 40> buf{};
    const auto r = std::to_chars(buf.data(), buf.data() + buf.size(), v);
    if (r.ec != std::errc{}) return "nan";
    return std::string(buf.data(), static_cast<std::size_t>(r.ptr - buf.data()));
}

std::string fmt_fixed(double v, int digits) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    const int d = std::clamp(digits, 0, 17);
    std::array<char, 64> buf{};
    const auto r = std::to_chars(buf.data(), buf.data() + buf.size(), v, std::chars_format::fixed, d);
    if (r.ec != std::errc{}) return fmt_double(v);
    return std::string(buf.data(), static_cast<std::size_t>(r.ptr - buf.data()));
}

std::string fmt_u64(std::uint64_t v) {
    std::array<char, 24> buf{};
    const auto r = std::to_chars(buf.data(), buf.data() + buf.size(), v);
    return std::string(buf.data(), static_cast<std::size_t>(r.ptr - buf.data()));
}

std::string fmt_i64(std::int64_t v) {
    std::array<char, 24> buf{};
    const auto r = std::to_chars(buf.data(), buf.data() + buf.size(), v);
    return std::string(buf.data(), static_cast<std::size_t>(r.ptr - buf.data()));
}

std::string fmt_seconds(SimTime t) { return fmt_double(t.seconds()); }

bool parse_output_format(std::string_view text, OutputFormat& out) {
    if (text == "text") {
        out = OutputFormat::Text;
        return true;
    }
    if (text == "csv") {
        out = OutputFormat::Csv;
        return true;
    }
    if (text == "json") {
        out = OutputFormat::Json;
        return true;
    }
    return false;
}

std::string_view to_string(OutputFormat f) {
    switch (f) {
        case OutputFormat::Text: return "text";
        case OutputFormat::Csv: return "csv";
        case OutputFormat::Json: return "json";
    }
    return "text";
}

std::string csv_field(std::string_view text) {
    const bool needs = text.find_first_of(",\"\r\n") != std::string_view::npos;
    if (!needs) return std::string(text);
    std::string out = "\"";
    for (char c : text) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

std::string csv_row(std::span<const std::string> fields) {
    std::string out;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i) out += ',';
        out += csv_field(fields[i]);
    }
    out += '\n';
    return out;
}

std::string text_table(std::span<const std::string> header, std::span<const std::vector<std::string>> rows) {
    const std::size_t cols = header.size();
    std::vector<std::size_t> width(cols, 0);
    for (std::size_t c = 0; c < cols; ++c) width[c] = header[c].size();
    for (const auto& row : rows)
        for (std::size_t c = 0; c < cols && c < row.size(); ++c) width[c] = std::max(width[c], row[c].size());

    auto emit = [&](std::span<const std::string> fields, std::string& out) {
        std::string line;
        for (std::size_t c = 0; c < cols; ++c) {
            const std::string_view f = c < fields.size() ? std::string_view(fields[c]) : std::string_view();
            line += f;
            if (c + 1 < cols) line.append(width[c] - f.size() + 2, ' ');
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out += line;
        out += '\n';
    };

    std::string out;
    emit(header, out);
    std::string rule;
    for (std::size_t c = 0; c < cols; ++c) {
        rule.append(width[c], '-');
        if (c + 1 < cols) rule.append(2, ' ');
    }
    out += rule;
    out += '\n';
    for (const auto& row : rows) emit(row, out);
    return out;
}

}  // namespace netlab::cli
