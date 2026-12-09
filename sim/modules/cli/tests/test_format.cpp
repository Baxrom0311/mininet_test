// Number and table formatting: the CLI prints nothing that depends on the locale, the platform
// or the order of a hash container.
#include <catch2/catch_test_macros.hpp>

#include <clocale>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "netlab/cli/format.hpp"

using namespace netlab;
using netlab::cli::OutputFormat;

TEST_CASE("doubles print as the shortest round-tripping decimal") {
    CHECK(cli::fmt_double(0.0) == "0");
    CHECK(cli::fmt_double(-0.0) == "-0");
    CHECK(cli::fmt_double(1.0) == "1");
    CHECK(cli::fmt_double(0.5) == "0.5");
    CHECK(cli::fmt_double(0.1) == "0.1");
    CHECK(cli::fmt_double(1.0 / 3.0) == "0.3333333333333333");
    CHECK(cli::fmt_double(1e21) == "1e+21");
    CHECK(cli::fmt_double(2.024e-3) == "0.002024");
    CHECK(cli::fmt_double(std::nan("")) == "nan");
    CHECK(cli::fmt_double(HUGE_VAL) == "inf");
    CHECK(cli::fmt_double(-HUGE_VAL) == "-inf");
    // Round trip for a spread of values.
    for (double v : {1e-300, 1.5e-5, 123456.789, 3.14159265358979, 9.87654321e18}) {
        const std::string s = cli::fmt_double(v);
        CHECK(std::strtod(s.c_str(), nullptr) == v);
    }
}

TEST_CASE("formatting ignores the C locale") {
    // A locale with a comma decimal separator must not leak into the output. If the locale is
    // unavailable the check is vacuous but still exercises the call.
    const char* old = std::setlocale(LC_ALL, nullptr);
    const std::string saved = old ? old : "C";
    std::setlocale(LC_ALL, "de_DE.UTF-8");
    CHECK(cli::fmt_double(0.5) == "0.5");
    CHECK(cli::fmt_fixed(0.5, 2) == "0.50");
    std::setlocale(LC_ALL, saved.c_str());
}

TEST_CASE("fixed-point formatting") {
    CHECK(cli::fmt_fixed(1.0 / 3.0, 3) == "0.333");
    CHECK(cli::fmt_fixed(99.95, 1) == "100.0");
    CHECK(cli::fmt_fixed(0.0, 0) == "0");
    CHECK(cli::fmt_fixed(std::nan(""), 2) == "nan");
}

TEST_CASE("integers and simulation times") {
    CHECK(cli::fmt_u64(0) == "0");
    CHECK(cli::fmt_u64(18446744073709551615ull) == "18446744073709551615");
    CHECK(cli::fmt_i64(-5) == "-5");
    CHECK(cli::fmt_seconds(SimTime::from_ms(250)) == "0.25");
    CHECK(cli::fmt_seconds(SimTime{}) == "0");
}

TEST_CASE("output format names") {
    OutputFormat f = OutputFormat::Json;
    CHECK(cli::parse_output_format("text", f));
    CHECK(f == OutputFormat::Text);
    CHECK(cli::parse_output_format("csv", f));
    CHECK(f == OutputFormat::Csv);
    CHECK(cli::parse_output_format("json", f));
    CHECK(f == OutputFormat::Json);
    CHECK_FALSE(cli::parse_output_format("JSON", f));
    CHECK_FALSE(cli::parse_output_format("", f));
    CHECK(cli::to_string(OutputFormat::Csv) == "csv");
}

TEST_CASE("csv quoting follows RFC 4180") {
    CHECK(cli::csv_field("plain") == "plain");
    CHECK(cli::csv_field("a,b") == "\"a,b\"");
    CHECK(cli::csv_field("say \"hi\"") == "\"say \"\"hi\"\"\"");
    CHECK(cli::csv_field("line\nbreak") == "\"line\nbreak\"");
    CHECK(cli::csv_field("") == "");
    const std::vector<std::string> row{"a", "b,c", ""};
    CHECK(cli::csv_row(row) == "a,\"b,c\",\n");
}

TEST_CASE("text tables align columns and never emit trailing spaces") {
    const std::vector<std::string> header{"name", "value"};
    const std::vector<std::vector<std::string>> rows{{"short", "1"}, {"a_much_longer_name", "22"}};
    const std::string table = cli::text_table(header, rows);
    CHECK(table ==
          "name                value\n"
          "------------------  -----\n"
          "short               1\n"
          "a_much_longer_name  22\n");
    CHECK(table.find(" \n") == std::string::npos);
}

TEST_CASE("a table with no rows still prints the header") {
    const std::vector<std::string> header{"a", "b"};
    CHECK(cli::text_table(header, {}) == "a  b\n-  -\n");
}
