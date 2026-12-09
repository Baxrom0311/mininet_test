#pragma once
// Deterministic, locale-independent text formatting. Every number the CLI prints goes through
// here so that output is byte-identical on every platform and in every locale.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "netlab/core/time.hpp"

namespace netlab::cli {

// Shortest representation that round-trips through strtod (std::to_chars). NaN prints as "nan",
// infinities as "inf" / "-inf"; -0 prints as "-0".
std::string fmt_double(double v);
// Fixed number of fractional digits (used where column alignment matters more than exactness).
std::string fmt_fixed(double v, int digits);
std::string fmt_u64(std::uint64_t v);
std::string fmt_i64(std::int64_t v);
// Seconds, shortest round-trip (a picosecond clock value is exact in double up to ~2.5 h;
// beyond that the picosecond integer in the same record is authoritative).
std::string fmt_seconds(SimTime t);

enum class OutputFormat : std::uint8_t { Text, Csv, Json };
// "text" | "csv" | "json"; case sensitive.
bool parse_output_format(std::string_view text, OutputFormat& out);
std::string_view to_string(OutputFormat f);

// RFC 4180 field: quoted when it contains a comma, quote, CR or LF; inner quotes doubled.
std::string csv_field(std::string_view text);
std::string csv_row(std::span<const std::string> fields);

// Left-aligned column table: `rows` all have header.size() fields. Columns are padded to the
// widest entry with two spaces between them; no trailing spaces are emitted.
std::string text_table(std::span<const std::string> header, std::span<const std::vector<std::string>> rows);

}  // namespace netlab::cli
