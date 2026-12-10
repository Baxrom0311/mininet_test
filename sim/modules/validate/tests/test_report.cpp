// Report rendering. The three renderings must be byte-stable for a given result - no wall clock,
// no paths, no container iteration order - so they are pinned with golden files built from a
// hand-made SuiteResult with fixed numbers.
//
// Regenerate the goldens deliberately with NETLAB_UPDATE_GOLDEN=1 and review the diff.
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "netlab/validate/report.hpp"

using namespace netlab;
using namespace netlab::validate;

namespace {

std::filesystem::path golden(const std::string& name) {
    return std::filesystem::path(NETLAB_VALIDATE_SOURCE_DIR) / "tests" / "data" / name;
}

void check_golden(const std::string& name, const std::string& actual) {
    const auto path = golden(name);
    const char* update = std::getenv("NETLAB_UPDATE_GOLDEN");
    const bool exists = std::filesystem::exists(path);
    if ((update && *update == '1') || !exists) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        REQUIRE(out);
        out.write(actual.data(), static_cast<std::streamsize>(actual.size()));
        REQUIRE(out);
        WARN("wrote golden file " << path.string());
        if (!exists) return;
    }
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    std::ostringstream buf;
    buf << in.rdbuf();
    const std::string expected = buf.str();
    if (actual != expected) {
        // Point at the first differing line: a whole-file diff in the log is unreadable.
        std::size_t line = 1, i = 0;
        for (; i < actual.size() && i < expected.size() && actual[i] == expected[i]; ++i)
            if (actual[i] == '\n') ++line;
        FAIL(name << " differs from the golden file at line " << line << "\n  expected: "
                  << expected.substr(i > 40 ? i - 40 : 0, 160) << "\n  actual:   "
                  << actual.substr(i > 40 ? i - 40 : 0, 160));
    }
}

SeriesSummary fixed_series(std::vector<double> v) {
    auto s = summarize(v, 0.95);
    REQUIRE(s.has_value());
    return *s;
}

SuiteResult sample_suite() {
    CaseResult ready;
    ready.case_id = "demo-ready";
    ready.title = "A case with both kinds of reference";
    ready.description = "irrelevant to the rendering";
    ready.state = CaseState::Ready;
    ready.seeds = {1, 2, 3, 4, 5};
    ready.duration_s = 100;
    ready.warmup_s = 10;
    ready.partitions = 2;
    ready.threads = 4;
    ready.level = 0.95;
    ready.comparisons.push_back(compare_to_analytic("l1|link.throughput (bits/sec)|sum-per-time",
                                                    fixed_series({100.0, 100.5, 99.5, 100.25, 99.75}), 100.0,
                                                    EquivalenceBand{.relative = 0.05}));
    ready.comparisons.push_back(compare_to_reference("h2.sink|Sink.Delay (sec)|mean",
                                                     fixed_series({0.3, 0.31, 0.29, 0.305, 0.295}),
                                                     fixed_series({0.302, 0.308, 0.292, 0.3, 0.3}),
                                                     EquivalenceBand{.relative = 0.1}));
    ready.comparisons.push_back(compare_to_analytic("h2.sink|Sink.Broken (sec)|mean",
                                                    fixed_series({5.0, 5.1, 4.9, 5.05, 4.95}), 1.0,
                                                    EquivalenceBand{.relative = 0.05}));
    ready.warnings.push_back("l1|link.throughput (bits/sec)|sum-per-time: compared against analytic ground truth");

    CaseResult degenerate;
    degenerate.case_id = "demo-exact";
    degenerate.title = "A deterministic case";
    degenerate.state = CaseState::Ready;
    degenerate.seeds = {7, 8};
    degenerate.duration_s = 10;
    degenerate.warmup_s = 0;
    degenerate.level = 0.95;
    degenerate.comparisons.push_back(compare_to_analytic("l1|link.throughput (bits/sec)|sum-per-time",
                                                         fixed_series({1000.0, 1000.0}), 1000.0,
                                                         EquivalenceBand{.absolute = 1e-9}));

    CaseResult pending;
    pending.case_id = "demo-pending";
    pending.title = "A case waiting for a module";
    pending.state = CaseState::Pending;
    pending.blocked_by = "the fictional module is not available yet";
    pending.level = 0.95;
    Comparison none;
    none.stat = "x.y|Some.Statistic (sec)|mean";
    none.verdict = Verdict::NoReference;
    none.note = "case is pending: the fictional module is not available yet";
    none.alpha = 0.05;
    pending.comparisons.push_back(none);

    for (auto* c : {&ready, &degenerate, &pending}) {
        c->verdict = Verdict::Pass;
        for (const auto& cmp : c->comparisons)
            if (cmp.verdict == Verdict::Fail)
                c->verdict = Verdict::Fail;
            else if (cmp.verdict == Verdict::NoReference && c->verdict == Verdict::Pass)
                c->verdict = Verdict::NoReference;
    }
    return summarize_suite({ready, degenerate, pending});
}

}  // namespace

TEST_CASE("format_number is stable and readable", "[validate][report]") {
    CHECK(format_number(1.0) == "1");
    CHECK(format_number(0.5) == "0.5");
    CHECK(format_number(1.0 / 3.0) == "0.333333");
    CHECK(format_number(1e-12) == "1e-12");
    CHECK(format_number(123456789.0) == "1.23457e+08");
    CHECK(format_number(0.0) == "0");
    CHECK(format_number(-0.5) == "-0.5");
    CHECK(format_number(std::nan("")) == "nan");
    CHECK(format_number(1.0 / 0.0) == "inf");
    CHECK(format_number(1.0 / 3.0, 12) == "0.333333333333");
}

TEST_CASE("format_exact reads back as the same double", "[validate][report]") {
    // Round-trip is the whole point: a report is the artefact a verdict is audited from, so every
    // number it prints exactly must parse back to the bit pattern the harness compared.
    const double values[] = {0.0,
                             1.0,
                             0.95,
                             3e-14,
                             1e-12,
                             0.00024459999999876112,   // eth-switched-lan, the reference mean
                             0.00024459999999997824,   // eth-switched-lan, our mean
                             0.000244599999999999992,  // the closed form, a third nearby double
                             100000.0,
                             -1.0 / 3.0,
                             std::numeric_limits<double>::min(),
                             std::numeric_limits<double>::max()};
    for (double v : values) {
        const std::string text = format_exact(v);
        CAPTURE(v, text);
        CHECK(std::strtod(text.c_str(), nullptr) == v);
    }
    // Short values stay short - the exact form is the SHORTEST that round-trips, not 17 digits
    // of noise, so it can be used in a machine-read rendering without making it unreadable.
    CHECK(format_exact(0.95) == "0.95");
    CHECK(format_exact(3e-14) == "3e-14");
    CHECK(format_exact(100000.0) == "1e+05");  // whichever of fixed and scientific is shorter
    CHECK(format_exact(120800.0) == "120800");
    CHECK(format_exact(std::nan("")) == "nan");
    CHECK(format_exact(-1.0 / 0.0) == "-inf");
}

TEST_CASE("a verdict finer than the printed resolution is still auditable", "[validate][report]") {
    // The eth-switched-lan and eth-coax-bus-csmacd shape: a deterministic quantity whose whole
    // claim is a difference of about 1e-15 s against a 3e-14 s band on a 2.4e-4 s value. At six
    // significant digits both value columns print "0.0002446", so a reader recomputing the
    // difference from the text report gets 0, and from a 12-digit JSON gets 1e-15 against a true
    // 1.2171253588e-15 - 18 % out. Every rendering must therefore also carry the four numbers in
    // a form that reads back exactly.
    const double ref = 0.00024459999999876112;
    const double ours = 0.00024459999999997824;
    const double band = 3e-14;
    REQUIRE(band_below_print_resolution(ref, band));
    REQUIRE(format_number(ref) == format_number(ours));  // the premise: the columns cannot show it

    CaseResult c;
    c.case_id = "demo-subulp";
    c.title = "A deterministic case whose difference is a few ulp";
    c.state = CaseState::Ready;
    c.seeds = {1, 2};
    c.duration_s = 100.0005;
    c.warmup_s = 10.0005;
    c.level = 0.95;
    c.comparisons.push_back(compare_to_reference("(global)|Ethernet.Delay (sec)|mean",
                                                 fixed_series({ours, ours}), fixed_series({ref, ref}),
                                                 EquivalenceBand{.absolute = band}));
    c.verdict = c.comparisons.front().verdict;
    REQUIRE(c.verdict == Verdict::Pass);
    const Comparison& cmp = c.comparisons.front();
    const SuiteResult s = summarize_suite({c});

    // Pull the four numbers back out of each rendering and check that the arithmetic the reader
    // would do reproduces the one the harness did.
    const auto field_after = [](const std::string& text, const std::string& key) {
        const auto at = text.find(key);
        REQUIRE(at != std::string::npos);
        const char* p = text.c_str() + at + key.size();
        return std::strtod(p, nullptr);
    };
    const std::string full = render_text(s);
    CAPTURE(full);
    // The `exact:` line alone, so that a key is not matched against the column header above it.
    const auto at = full.find("      exact: ");
    REQUIRE(at != std::string::npos);
    const std::string txt = full.substr(at, full.find('\n', at) - at);
    CAPTURE(txt);
    CHECK(field_after(txt, "exact: reference ") == ref);
    CHECK(field_after(txt, "  ours ") == ours);
    CHECK(field_after(txt, "  difference ") == cmp.difference);
    CHECK(field_after(txt, "  band ") == band);
    CHECK(field_after(txt, "  ours ") - field_after(txt, "exact: reference ") == cmp.difference);
    // And the six-digit columns of the same row really do print the two values identically, so
    // the line above is the only thing in the report that carries the verdict.
    CHECK(full.find(format_number(ref) + format_number(ours)) == std::string::npos);

    const std::string json = render_json(s);
    CAPTURE(json);
    CHECK(field_after(json, "\"reference_value\": ") == ref);
    CHECK(field_after(json, "\"difference\": ") == cmp.difference);
    CHECK(field_after(json, "\"band\": ") == band);
    CHECK(field_after(json, "\"mean\": ") == ours);
    // Per-seed samples round-trip too: they are what a re-derivation is checked against.
    CHECK(field_after(json, "\"values\": [") == ours);
    CHECK(field_after(json, "\"reference_value\": ") - field_after(json, "\"mean\": ") == -cmp.difference);

    // The CI line: tab-separated, columns case, statistic, source, n, mean, stddev, reference,
    // difference, ...
    const std::string ci = render_ci(s);
    CAPTURE(ci);
    std::vector<std::string> cols;
    for (const std::string& line : [&] {
             std::vector<std::string> ls;
             std::istringstream in(ci);
             for (std::string l; std::getline(in, l);)
                 if (!l.empty() && l[0] != '#') ls.push_back(l);
             return ls;
         }()) {
        std::istringstream f(line);
        for (std::string col; std::getline(f, col, '\t');) cols.push_back(col);
    }
    REQUIRE(cols.size() == 13);
    CHECK(std::strtod(cols[4].c_str(), nullptr) == ours);        // mean
    CHECK(std::strtod(cols[6].c_str(), nullptr) == ref);         // reference
    CHECK(std::strtod(cols[7].c_str(), nullptr) == cmp.difference);
    CHECK(std::strtod(cols[9].c_str(), nullptr) == band);

    // And a comparison whose band IS resolvable keeps the short form: the exact line is for the
    // cases that need it, not a blanket switch to 17 digits of noise.
    CHECK_FALSE(band_below_print_resolution(100.0, 5.0));  // a 5 % band on 100
    CHECK_FALSE(band_below_print_resolution(0.3, 0.03));    // a 10 % band on 0.3
    // Of the sample suite's four comparisons only the deterministic one (band 1e-9 on 1000) is
    // below the printed resolution, so exactly one `exact:` line appears.
    const std::string sample = render_text(sample_suite());
    std::size_t exact_lines = 0;
    for (std::size_t i = sample.find("exact: reference "); i != std::string::npos;
         i = sample.find("exact: reference ", i + 1))
        ++exact_lines;
    CHECK(exact_lines == 1);
}

TEST_CASE("the suite summary counts every comparison once", "[validate][report]") {
    const SuiteResult s = sample_suite();
    CHECK(s.cases.size() == 3);
    CHECK(s.passed == 3);
    CHECK(s.failed == 1);
    CHECK(s.inconclusive == 0);
    CHECK(s.no_reference == 1);
    CHECK(s.errored == 0);
    CHECK(s.verdict == Verdict::Fail);  // the worst verdict wins
}

TEST_CASE("exit status reflects the verdict", "[validate][report]") {
    SuiteResult s;
    s.verdict = Verdict::Pass;
    CHECK(suite_exit_code(s) == 0);
    s.inconclusive = 1;
    CHECK(suite_exit_code(s) == 2);
    s.failed = 1;
    CHECK(suite_exit_code(s) == 1);
    SuiteResult e;
    e.errored = 1;
    CHECK(suite_exit_code(e) == 1);
    SuiteResult none;
    none.no_reference = 3;
    CHECK(suite_exit_code(none) == 0);  // nothing to compare is not a failure
}

TEST_CASE("the text report matches its golden file", "[validate][report]") {
    check_golden("report.text.golden", render_text(sample_suite()));
}

TEST_CASE("the JSON report matches its golden file", "[validate][report]") {
    const std::string json = render_json(sample_suite());
    check_golden("report.json.golden", json);
    // Structural sanity on top of the byte comparison.
    CHECK(json.front() == '{');
    CHECK(json.find("\"schema\": \"netlab-validation-report/1\"") != std::string::npos);
    CHECK(json.find("\"verdict\": \"fail\"") != std::string::npos);
    std::size_t depth = 0, max_depth = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char ch = json[i];
        if (in_string) {
            if (ch == '\\') ++i;
            else if (ch == '"') in_string = false;
            continue;
        }
        if (ch == '"') in_string = true;
        else if (ch == '{' || ch == '[') max_depth = std::max(max_depth, ++depth);
        else if (ch == '}' || ch == ']') --depth;
    }
    CHECK(depth == 0);
    CHECK(max_depth > 3);
}

TEST_CASE("the CI summary matches its golden file", "[validate][report]") {
    const std::string ci = render_ci(sample_suite());
    check_golden("report.ci.golden", ci);
    // One line per comparison plus the schema, column, counts and verdict lines.
    std::size_t lines = 0;
    for (char c : ci)
        if (c == '\n') ++lines;
    CHECK(lines == 5 + 4);
    CHECK(ci.find("#verdict\tfail\n") != std::string::npos);
    CHECK(ci.find("\tpass\n") != std::string::npos);
    CHECK(ci.find("\tfail\n") != std::string::npos);
}

TEST_CASE("rendering is a pure function of the result", "[validate][report]") {
    // Called twice, byte for byte identical: nothing in a report may come from the environment.
    CHECK(render_text(sample_suite()) == render_text(sample_suite()));
    CHECK(render_json(sample_suite()) == render_json(sample_suite()));
    CHECK(render_ci(sample_suite()) == render_ci(sample_suite()));
}

TEST_CASE("the CI gate fails when a run produces no evidence", "[validate][report]") {
    // A suite whose reference numbers have all gone missing compares nothing: every comparison is
    // 'no-reference', which on its own is not a failure. Without a gate the ctest target that is
    // supposed to notice a protocol regression would exit 0 having checked nothing.
    CaseResult ready;
    ready.case_id = "demo";
    ready.title = "A ready case with no reference numbers";
    ready.state = CaseState::Ready;
    ready.seeds = {1, 2};
    ready.level = 0.95;
    for (const char* key : {"o|a|mean", "o|b|mean"}) {
        Comparison cmp;
        cmp.stat = key;
        cmp.verdict = Verdict::NoReference;
        cmp.note = "no reference number for this statistic yet";
        ready.comparisons.push_back(cmp);
    }
    ready.verdict = Verdict::NoReference;
    const SuiteResult empty = summarize_suite({ready});
    CHECK(empty.no_reference == 2);
    CHECK(suite_exit_code(empty) == 0);  // the ungated status: nothing failed
    CHECK(suite_exit_code(empty, SuiteGate{.require_pass = 2}) == 1);
    CHECK(suite_exit_code(empty, SuiteGate{.no_reference_is_failure = true}) == 1);
    INFO(gate_failure(empty, SuiteGate{.require_pass = 2}));
    CHECK(gate_failure(empty, SuiteGate{.require_pass = 2}).find("at least 2 passing") != std::string::npos);

    // A pending case is expected to have no reference, so it must not trip the second gate.
    CaseResult pending = ready;
    pending.case_id = "later";
    pending.state = CaseState::Pending;
    pending.blocked_by = "a module that does not exist yet";
    const SuiteResult with_pending = summarize_suite({pending});
    CHECK(suite_exit_code(with_pending, SuiteGate{.no_reference_is_failure = true}) == 0);
    CHECK(gate_failure(with_pending, SuiteGate{.no_reference_is_failure = true}).empty());

    // And the gate is met once the comparisons really pass.
    const SuiteResult good = sample_suite();
    REQUIRE(good.passed > 0);
    CHECK(gate_failure(good, SuiteGate{.require_pass = good.passed}).empty());
    CHECK(gate_failure(good, SuiteGate{.require_pass = good.passed + 1})
              .find("got " + std::to_string(good.passed)) != std::string::npos);
}
