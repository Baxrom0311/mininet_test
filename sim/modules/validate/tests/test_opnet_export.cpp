// The parsers for the reference simulator's text exports, against staging samples we wrote
// ourselves (tests/data/export_*.txt - synthetic, with a provenance note inside each file).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "netlab/validate/opnet_export.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinRel;

namespace {

std::filesystem::path data(const std::string& name) {
    return std::filesystem::path(NETLAB_VALIDATE_SOURCE_DIR) / "tests" / "data" / name;
}

Window win(double a, double b) { return Window{SimTime::from_seconds(a), SimTime::from_seconds(b)}; }

}  // namespace

TEST_CASE("hierarchical_match implements the converter's pattern language", "[validate][export]") {
    const std::string name = "top.srv.sink.Traffic Sink.End-to-End Delay (seconds)";
    CHECK(hierarchical_match(name, name));
    CHECK(hierarchical_match("top.srv.sink.Traffic Sink.End-to-End Delay (seconds)", name));
    CHECK(hierarchical_match("top.*.sink.Traffic Sink.End-to-End Delay (seconds)", name));
    CHECK(hierarchical_match("...sink.Traffic Sink.End-to-End Delay (seconds)", name));
    CHECK(hierarchical_match("...End-to-End Delay (seconds)", name));
    CHECK(hierarchical_match("top.srv...", name));
    CHECK(hierarchical_match("...srv.sink...", name));
    CHECK(hierarchical_match("...", name));
    CHECK_FALSE(hierarchical_match("top.srv.sink", name));           // a prefix is not a match
    CHECK_FALSE(hierarchical_match("...Traffic Received (bits/sec)", name));
    CHECK_FALSE(hierarchical_match("...other.Traffic Sink.End-to-End Delay (seconds)", name));
    CHECK_FALSE(hierarchical_match("", name));
    CHECK_FALSE(hierarchical_match("*", name));                      // one item, five in the name
    CHECK(hierarchical_match("*", "single"));
}

TEST_CASE("the sample-series export parses into series", "[validate][export]") {
    auto doc = load_export(data("export_vector_data_seed1001.txt"));
    REQUIRE(doc.has_value());
    CHECK(doc->header.tool == "op_cvov");
    CHECK(doc->header.mode == ExportMode::VectorData);
    CHECK(doc->header.format == "HOS#");
    CHECK(doc->header.net_name == "demo-mm1");
    REQUIRE(doc->header.has_seed);
    CHECK(doc->header.seed == 1001);
    CHECK_FALSE(doc->header.command.empty());

    REQUIRE(doc->series.size() == 3);
    CHECK(doc->series[0].hierarchical == "top.srv.sink.Traffic Sink.End-to-End Delay (seconds)");
    CHECK(doc->series[0].object == "sink");
    CHECK(doc->series[0].statistic == "Traffic Sink.End-to-End Delay (seconds)");
    REQUIRE(doc->series[0].samples.size() == 3);
    CHECK(doc->series[0].samples[0].time == SimTime::from_seconds(300));
    CHECK_THAT(doc->series[0].samples[0].value, WithinRel(0.43, 1e-12));
    REQUIRE(doc->series[1].samples.size() == 1);
    CHECK_THAT(doc->series[1].samples[0].value, WithinRel(1800.0 * 7200.0, 1e-12));
}

TEST_CASE("the summary export parses into rows and carries names forward", "[validate][export]") {
    auto doc = load_export(data("export_vector_header.txt"));
    REQUIRE(doc.has_value());
    CHECK(doc->header.mode == ExportMode::VectorHeader);
    CHECK(doc->header.format == "HOSF#tT-vsmM");
    REQUIRE(doc->rows.size() == 2);
    const VectorHeaderRow& r = doc->rows[0];
    CHECK(r.hierarchical == "top.srv.sink.Traffic Sink.End-to-End Delay (seconds)");
    CHECK(r.object == "sink");
    CHECK(r.file == "demo-mm1-DES-1.ov");
    REQUIRE(r.count.has_value());
    CHECK(*r.count == 12656);
    REQUIRE(r.t_min.has_value());
    CHECK_THAT(*r.t_min, WithinRel(0.142, 1e-12));
    REQUIRE(r.mean.has_value());
    CHECK_THAT(*r.mean, WithinRel(0.4305, 1e-12));
    REQUIRE(r.variance.has_value());
    CHECK_THAT(*r.variance, WithinRel(0.1853, 1e-12));
    REQUIRE(r.stddev.has_value());
    CHECK_THAT(*r.stddev, WithinRel(0.43046, 1e-12));
    REQUIRE(r.v_min.has_value());
    CHECK_THAT(*r.v_min, WithinRel(0.00123, 1e-12));
    REQUIRE(r.v_max.has_value());
    CHECK_THAT(*r.v_max, WithinRel(3.9981, 1e-12));
}

TEST_CASE("the scalar export parses name/value lines and skips the rest", "[validate][export]") {
    auto doc = load_export(data("export_scalar_text.txt"));
    REQUIRE(doc.has_value());
    CHECK(doc->header.mode == ExportMode::ScalarText);
    REQUIRE(doc->scalars.size() == 2);
    CHECK(doc->scalars[0].name == "top.srv.sink.Traffic Sink.End-to-End Delay (seconds)");
    CHECK_THAT(doc->scalars[0].value, WithinRel(0.4305, 1e-12));
    CHECK_THAT(doc->scalars[1].value, WithinRel(7201.5, 1e-12));
}

TEST_CASE("malformed exports are rejected with a reason, never half-parsed", "[validate][export]") {
    SECTION("a row that does not match the declared column format") {
        auto d = load_export(data("export_bad_columns.txt"));
        REQUIRE_FALSE(d.has_value());
        CHECK(d.error().code == Errc::Parse);
        INFO(d.error().message);
        CHECK(d.error().message.find("columns") != std::string::npos);
        CHECK(d.error().message.find("line") != std::string::npos);
    }
    SECTION("a declared element count that does not match the samples") {
        auto d = load_export(data("export_bad_count.txt"));
        REQUIRE_FALSE(d.has_value());
        INFO(d.error().message);
        CHECK(d.error().message.find("elements") != std::string::npos);
    }
    SECTION("a file that is not a staging file at all") {
        auto d = load_export(data("export_no_magic.txt"));
        REQUIRE_FALSE(d.has_value());
        CHECK(d.error().code == Errc::Parse);
    }
    SECTION("a mode whose column layout was not declared") {
        auto d = load_export(data("export_no_format.txt"));
        REQUIRE_FALSE(d.has_value());
        INFO(d.error().message);
        CHECK(d.error().message.find("format") != std::string::npos);
    }
    SECTION("a missing file") {
        auto d = load_export(data("does-not-exist.txt"));
        REQUIRE_FALSE(d.has_value());
        CHECK(d.error().code == Errc::Io);
    }
    SECTION("an unknown column-format letter") {
        auto d = parse_export("#!netlab-opnet-export 1\n#@tool t\n#@mode vector_header\n#@format HOZ\n");
        REQUIRE_FALSE(d.has_value());
        INFO(d.error().message);
        CHECK(d.error().message.find("format letter") != std::string::npos);
    }
    SECTION("an unsupported export format version") {
        auto d = parse_export("#!netlab-opnet-export 99\n");
        REQUIRE_FALSE(d.has_value());
        CHECK(d.error().message.find("version") != std::string::npos);
    }
}

TEST_CASE("build_reference folds staging files into per-seed reference numbers", "[validate][export]") {
    std::vector<ExportDocument> docs;
    for (const char* f : {"export_vector_data_seed1001.txt", "export_vector_data_seed1002.txt"}) {
        auto d = load_export(data(f));
        REQUIRE(d.has_value());
        docs.push_back(std::move(*d));
    }
    const std::vector<StatMapping> mappings{
        {"...sink.Traffic Sink.End-to-End Delay (seconds)",
         StatKey{"srv.sink", "Traffic Sink.End-to-End Delay (seconds)", Reduction::Mean}},
        {"...sink.Traffic Sink.Traffic Received (bits/sec)",
         StatKey{"srv.sink", "Traffic Sink.Traffic Received (bits/sec)", Reduction::SumPerTime}},
    };
    auto ref = build_reference("mm1-queue", docs, mappings, win(200, 2000));
    REQUIRE(ref.has_value());
    CHECK(ref->case_id == "mm1-queue");
    CHECK(ref->kind == ReferenceKind::Opnet);
    CHECK(ref->meta_value("runs") == "2");
    CHECK(ref->meta_value("tool") == "op_cvov");
    REQUIRE(ref->entries.size() == 2);

    const ReferenceEntry* delay = ref->find("srv.sink|Traffic Sink.End-to-End Delay (seconds)|mean");
    REQUIRE(delay != nullptr);
    REQUIRE(delay->samples.size() == 2);
    CHECK(delay->samples[0].first == 1001);
    CHECK_THAT(delay->samples[0].second, WithinRel(0.43, 1e-12));
    CHECK_THAT(delay->samples[1].second, WithinRel(0.41, 1e-12));
    REQUIRE(delay->value.has_value());
    CHECK_THAT(*delay->value, WithinRel(0.42, 1e-12));  // the mean over the seeds

    // Reductions that divide by time use the window, so the reference and our own numbers come
    // out of exactly the same arithmetic.
    const ReferenceEntry* thr = ref->find("srv.sink|Traffic Sink.Traffic Received (bits/sec)|sum-per-time");
    REQUIRE(thr != nullptr);
    CHECK_THAT(thr->samples[0].second, WithinRel(7200.0, 1e-12));
    CHECK_THAT(thr->samples[1].second, WithinRel(7100.0, 1e-12));

    SECTION("a pattern that matches nothing names itself in the error") {
        const std::vector<StatMapping> bad{{"...no.such.statistic", StatKey{"a", "b", Reduction::Mean}}};
        auto r = build_reference("mm1-queue", docs, bad, win(200, 2000));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::NotFound);
        INFO(r.error().message);
        CHECK(r.error().message.find("no.such.statistic") != std::string::npos);
    }
    SECTION("an ambiguous pattern is refused") {
        const std::vector<StatMapping> amb{{"...", StatKey{"a", "b", Reduction::Mean}}};
        auto r = build_reference("mm1-queue", docs, amb, win(200, 2000));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::InvalidArgument);
        INFO(r.error().message);
        CHECK(r.error().message.find("matches 3") != std::string::npos);
    }
}

TEST_CASE("a summary export can only serve the reductions its columns express", "[validate][export]") {
    auto doc = load_export(data("export_vector_header.txt"));
    REQUIRE(doc.has_value());
    // Two runs: a reference built from one replication is refused (see the section below).
    std::vector<ExportDocument> docs{*doc, *doc};
    docs[1].header.seed = docs[0].header.seed + 1;
    const StatKey delay{"srv.sink", "Traffic Sink.End-to-End Delay (seconds)", Reduction::Mean};

    auto ok = build_reference("mm1-queue", docs,
                              {{"...sink.Traffic Sink.End-to-End Delay (seconds)", delay}}, win(200, 2000));
    REQUIRE(ok.has_value());
    const ReferenceEntry* e = ok->find(delay.to_string());
    REQUIRE(e != nullptr);
    CHECK_THAT(e->samples[0].second, WithinRel(0.4305, 1e-12));  // the sample-mean column

    StatKey counted = delay;
    counted.reduction = Reduction::Count;
    auto cnt = build_reference("mm1-queue", docs,
                               {{"...sink.Traffic Sink.End-to-End Delay (seconds)", counted}}, win(200, 2000));
    REQUIRE(cnt.has_value());
    CHECK(cnt->find(counted.to_string())->samples[0].second == 12656.0);

    StatKey summed = delay;
    summed.reduction = Reduction::Sum;
    auto sum = build_reference("mm1-queue", docs,
                               {{"...sink.Traffic Sink.End-to-End Delay (seconds)", summed}}, win(200, 2000));
    REQUIRE(sum.has_value());
    CHECK_THAT(sum->find(summed.to_string())->samples[0].second, WithinRel(0.4305 * 12656.0, 1e-12));

    // A window-dependent reduction cannot come from whole-file summary columns: refused, with the
    // advice to export the series instead.
    StatKey rate = delay;
    rate.reduction = Reduction::SumPerTime;
    auto bad = build_reference("mm1-queue", docs,
                               {{"...sink.Traffic Sink.End-to-End Delay (seconds)", rate}}, win(200, 2000));
    REQUIRE_FALSE(bad.has_value());
    INFO(bad.error().message);
    CHECK(bad.error().message.find("vector_data") != std::string::npos);

    SECTION("a reference cannot be built from a single replication") {
        auto one = build_reference("mm1-queue", {docs[0]},
                                   {{"...sink.Traffic Sink.End-to-End Delay (seconds)", delay}}, win(200, 2000));
        REQUIRE_FALSE(one.has_value());
        INFO(one.error().message);
        CHECK(one.error().message.find("at least two independent runs") != std::string::npos);
    }
    SECTION("the same staging document twice is not two runs") {
        std::vector<ExportDocument> twice{docs[0], docs[0]};
        auto r = build_reference("mm1-queue", twice,
                                 {{"...sink.Traffic Sink.End-to-End Delay (seconds)", delay}}, win(200, 2000));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("declare seed") != std::string::npos);
    }
}

TEST_CASE("a reference sample must know which seed produced it", "[validate][export]") {
    auto doc = load_export(data("export_vector_data_seed1001.txt"));
    REQUIRE(doc.has_value());
    doc->header.has_seed = false;
    auto r = build_reference("mm1-queue", {*doc},
                             {{"...sink.Traffic Sink.End-to-End Delay (seconds)",
                               StatKey{"a", "b", Reduction::Mean}}},
                             win(200, 2000));
    REQUIRE_FALSE(r.has_value());
    INFO(r.error().message);
    CHECK(r.error().message.find("seed") != std::string::npos);
}

TEST_CASE("a summary export is a window reference only once it is clipped", "[validate][export]") {
    auto doc = load_export(data("export_vector_header.txt"));
    REQUIRE(doc.has_value());
    REQUIRE(doc->header.has_window);
    CHECK(doc->header.window_start == 200.0);
    CHECK(doc->header.window_end == 2000.0);
    CHECK(doc->header.selection.find("probe=") == 0);
    const StatKey delay{"srv.sink", "Traffic Sink.End-to-End Delay (seconds)", Reduction::Mean};
    const std::vector<StatMapping> m{{"...sink.Traffic Sink.End-to-End Delay (seconds)", delay}};

    const auto two = [](ExportDocument d) {
        std::vector<ExportDocument> v{d, d};
        v[1].header.seed = d.header.seed + 1;
        return v;
    };

    SECTION("an unclipped summary export cannot answer a windowed question") {
        // op_cvov's header columns summarise the whole file. For a case that discards a 200 s
        // warm-up of a 2000 s run, a whole-run sample mean still contains the transient the case
        // deliberately throws away, and count/sum are off by the warm-up's share - about 10%.
        ExportDocument whole = *doc;
        whole.header.has_window = false;
        auto r = build_reference("mm1-queue", two(whole), m, win(200, 2000));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("warm-up") != std::string::npos);
        // Without a warm-up the whole file *is* the window, so it is accepted.
        CHECK(build_reference("mm1-queue", two(whole), m, win(0, 2000)).has_value());
    }
    SECTION("a clipped export must be clipped to this case's window") {
        auto r = build_reference("mm1-queue", two(*doc), m, win(300, 2000));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("declares the window") != std::string::npos);
    }
    SECTION("the window the export declares reaches the reference file") {
        auto r = build_reference("mm1-queue", two(*doc), m, win(200, 2000));
        REQUIRE(r.has_value());
        CHECK(r->meta_value("export-window") == "200..2000 s");
        CHECK(r->meta_value("selection").find("probe=") == 0);
    }
    SECTION("a series export clipped to less than the window is refused") {
        auto series = load_export(data("export_vector_data_seed1001.txt"));
        REQUIRE(series.has_value());
        series->header.has_window = true;
        series->header.window_start = 400;
        series->header.window_end = 2000;
        auto r = build_reference("mm1-queue", two(*series), m, win(200, 2000));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("does not cover") != std::string::npos);
    }
}

TEST_CASE("the two column-format strings do not share a vocabulary", "[validate][export]") {
    // op_cvov's `vector_data_format` documents nine letters - the per-statistic preamble lines.
    // Everything numeric belongs to `vector_header_format` alone, and the help says the file-name
    // column is "required to display the following elements". Accepting the union would let us
    // parse a staging file the converter could never have produced and silently ignore the columns
    // it would not have printed.
    const auto header = [](const char* fmt, const char* mode) {
        return std::string("#!netlab-opnet-export 1\n#@tool op_cvov\n#@mode ") + mode + "\n#@format " + fmt +
               "\n#@net_name demo\n#@seed 1\n";
    };
    CHECK(parse_export_header(header("HOS#", "vector_data")).has_value());
    CHECK(parse_export_header(header("HOSF#tT-vsmM", "vector_header")).has_value());

    auto numeric_in_data = parse_export_header(header("HOS#t-", "vector_data"));
    REQUIRE_FALSE(numeric_in_data.has_value());
    INFO(numeric_in_data.error().message);
    CHECK(numeric_in_data.error().message.find("does not belong to a vector_data export") != std::string::npos);

    auto filler_in_data = parse_export_header(header("HOS #", "vector_data"));
    CHECK_FALSE(filler_in_data.has_value());

    auto no_file_column = parse_export_header(header("HOS#t-", "vector_header"));
    REQUIRE_FALSE(no_file_column.has_value());
    INFO(no_file_column.error().message);
    CHECK(no_file_column.error().message.find("'F'") != std::string::npos);

    // A header format without numeric columns needs no F.
    CHECK(parse_export_header(header("HOS#", "vector_header")).has_value());
}

// ----- the layouts the real converter was measured to emit (2026-12-09) -------------------------
//
// These fixtures are excerpts of a real export (numbers only, provenance inside each file); the raw
// exports are kept outside the repository. They are the first thing in this module that was checked
// against the reference simulator rather than against its help text.

TEST_CASE("the real series layout parses: labelled preamble, 'Sim time'/'Value', samples",
          "[validate][export][real]") {
    // Measured facts this pins: the body starts with an empty line; the preamble is one
    // "<label><TAB><value>" line per letter of the declared format; a "Sim time<TAB>Value" row
    // stands above the samples; simulated times are printed with 12 digits after the point.
    auto shortf = load_export(data("export_real_vector_data_short.txt"));
    REQUIRE(shortf.has_value());
    REQUIRE(shortf->series.size() == 1);
    const VectorSeries& s = shortf->series[0];
    CHECK(s.hierarchical == "Ethcoax.Delay (sec)");
    CHECK(s.object == "Ethcoax");
    CHECK(s.statistic == "Delay (sec)");
    REQUIRE(s.samples.size() == 8);
    CHECK(s.samples[0].time == SimTime::from_seconds(105.479653860246));
    CHECK_THAT(s.samples[0].value, WithinRel(0.000057644723, 1e-12));
    CHECK(s.samples[7].time == SimTime::from_seconds(105.482330346946));

    // The default column format prints five more preamble lines ("Report", "File", "Start date",
    // "Start time", "Annotation") and must parse to exactly the same series.
    auto longf = load_export(data("export_real_vector_data_long.txt"));
    REQUIRE(longf.has_value());
    CHECK(longf->header.format == "HOSRFdha#");
    REQUIRE(longf->series.size() == 1);
    CHECK(longf->series[0].hierarchical == s.hierarchical);
    REQUIRE(longf->series[0].samples.size() == s.samples.size());
    for (std::size_t i = 0; i < s.samples.size(); ++i) {
        CHECK(longf->series[0].samples[i].time == s.samples[i].time);
        CHECK(longf->series[0].samples[i].value == s.samples[i].value);
    }
}

TEST_CASE("the real summary layout parses: a column-header row, then one row per statistic",
          "[validate][export][real]") {
    auto doc = load_export(data("export_real_vector_header.txt"));
    REQUIRE(doc.has_value());
    REQUIRE(doc->rows.size() == 5);  // the column-header row is not a statistic
    const VectorHeaderRow& r = doc->rows[0];
    CHECK(r.hierarchical == "Ethcoax.Delay (sec)");
    CHECK(r.object == "Ethcoax");  // the column is labelled "Annotation" but carries the object
    CHECK(r.statistic == "Delay (sec)");
    CHECK(r.file == "run3");
    REQUIRE(r.count.has_value());
    CHECK(*r.count == 1674);
    REQUIRE(r.t_min.has_value());
    CHECK_THAT(*r.t_min, WithinRel(105.479653860246, 1e-15));
    REQUIRE(r.t_max.has_value());
    CHECK_THAT(*r.t_max, WithinRel(288.600057677434, 1e-15));
    // '-' is the sample mean and 'm' the minimum value: the quirk the tool's own help half states.
    REQUIRE(r.mean.has_value());
    CHECK_THAT(*r.mean, WithinRel(0.002580822527, 1e-15));
    REQUIRE(r.v_min.has_value());
    CHECK_THAT(*r.v_min, WithinRel(0.000057636802, 1e-15));
    REQUIRE(r.v_max.has_value());
    CHECK_THAT(*r.v_max, WithinRel(0.009331457613, 1e-15));
    REQUIRE(r.stddev.has_value());
    CHECK_THAT(*r.stddev, WithinRel(0.002274083911, 1e-15));
}

TEST_CASE("the real bucketed series layout parses: 'Undefined' buckets and a 'Vector end' row",
          "[validate][export][real]") {
    // MEASURED 2026-12-10, the probe route's own shape. Three facts are pinned here, and each of
    // them used to fail the whole export:
    //   * a bucket with no data in its interval prints the word 'Undefined', which is not a sample
    //     of value 0 - the converter's own Sample Mean ignores those buckets;
    //   * the last grid point prints 'Vector end' and terminates the series;
    //   * the declared "Number of values" counts defined buckets, undefined ones and the
    //     terminator together, so the declared-count check has to count all three.
    auto doc = load_export(data("export_real_vector_data_bucketed.txt"));
    REQUIRE(doc.has_value());
    REQUIRE(doc->series.size() == 1);
    const VectorSeries& s = doc->series[0];
    CHECK(s.hierarchical == "ref-net.station 1.Ethcoax.Deference Time (sec)");
    CHECK(s.statistic == "Ethcoax.Deference Time (sec)");
    CHECK(s.samples.size() == 41);
    CHECK(s.undefined == 59);
    REQUIRE(s.end_time.has_value());
    CHECK(*s.end_time == SimTime::from_seconds(300));
    // 41 + 59 + 1 = the declared 101, which is what makes the count check meaningful rather than
    // merely satisfied.
    CHECK(s.samples.size() + s.undefined + 1 == 101);
    // No 'Undefined' bucket became a 0 sample: the series' own mean is the converter's Sample
    // Mean of the same statistic, to all 17 digits it printed.
    double sum = 0;
    for (const auto& x : s.samples) sum += x.value;
    CHECK_THAT(sum / 41.0, WithinRel(0.45951314253055198, 1e-15));
    CHECK(s.samples.front().time == SimTime::from_seconds(105));
    CHECK(s.samples.back().time == SimTime::from_seconds(288));

    // The series export is the route a bucketed local statistic has to take, so a reduction over
    // a window must work on it, and must see 41 samples and not 100.
    std::vector<ExportDocument> docs{*doc, *doc};
    docs[1].header.seed = docs[0].header.seed + 1;
    const StatKey k{"owner", "Ethcoax.Deference Time (sec)", Reduction::Count};
    auto r = build_reference("x", docs, {{"...Ethcoax.Deference Time (sec)", k}}, win(0, 300));
    REQUIRE(r.has_value());
    CHECK(r->find(k.to_string())->samples[0].second == 41);
}

TEST_CASE("a 'Vector end' row anywhere but at the end is a named parse error",
          "[validate][export][real]") {
    // The terminator ends the series. A second one in the middle must not silently truncate the
    // samples after it (and must not be read as the start of the next statistic either).
    auto d = load_export(data("export_bad_vector_end_midway.txt"));
    REQUIRE_FALSE(d.has_value());
    CHECK(d.error().code == Errc::Parse);
    INFO(d.error().message);
    CHECK(d.error().message.find("Vector end") != std::string::npos);
    CHECK(d.error().message.find("line") != std::string::npos);
}

TEST_CASE("a summary row for a statistic that was never written is refused", "[validate][export][real]") {
    // Measured: the summary export has a row for every *registered* statistic. One that was never
    // written carries '# elements' = the number of objects that registered it and 0 in every other
    // column. Reducing it would publish a confident reference value of 0 for a quantity nothing
    // measured, which is the one thing this module must never do.
    auto doc = load_export(data("export_real_vector_header.txt"));
    REQUIRE(doc.has_value());
    std::vector<ExportDocument> docs{*doc, *doc};
    docs[1].header.seed = docs[0].header.seed + 1;
    const StatKey k{"owner", "H323.Total Calls", Reduction::Mean};
    auto r = build_reference("x", docs, {{"H323.Total Calls", k}}, win(0, 300));
    REQUIRE_FALSE(r.has_value());
    INFO(r.error().message);
    CHECK(r.error().message.find("carries no measurement") != std::string::npos);
    CHECK(r.error().message.find("H323.Total Calls") != std::string::npos);

    // The statistic that *was* written in the same export is still usable.
    const StatKey ok{"owner", "Ethcoax.Delay (sec)", Reduction::Mean};
    auto good = build_reference("x", docs, {{"Ethcoax.Delay (sec)", ok}}, win(0, 300));
    REQUIRE(good.has_value());
    CHECK_THAT(good->find(ok.to_string())->samples[0].second, WithinRel(0.002580822527, 1e-15));

    // MEASURED 2026-12-10, in the same export: a statistic that ONE object registered and nobody
    // wrote prints '# elements' 1 and leaves every other column empty. The guard used to let
    // every count below 2 through, so this row reached header_value() and reported "the export
    // has no sample-mean column" - and a row of the same shape carrying literal zeros became a
    // reference value of 0. A single object is the common case (one server, one router), so this
    // is the central case and not an edge one.
    const StatKey one{"owner", "Ftp.Download Response Time (sec)", Reduction::Mean};
    auto single = build_reference("x", docs, {{"Ftp.Download Response Time (sec)", one}}, win(0, 300));
    REQUIRE_FALSE(single.has_value());
    INFO(single.error().message);
    CHECK(single.error().message.find("Ftp.Download Response Time (sec)") != std::string::npos);
    CHECK(single.error().message.find("vector_data") != std::string::npos);
    // ... while the two-object statistic of the same export, which was written, still reduces.
    const StatKey two{"owner", "Ftp.Upload Response Time (sec)", Reduction::Mean};
    auto up = build_reference("x", docs, {{"Ftp.Upload Response Time (sec)", two}}, win(0, 300));
    REQUIRE(up.has_value());
    CHECK_THAT(up->find(two.to_string())->samples[0].second, WithinRel(0.00291509212, 1e-15));
}

TEST_CASE("every shape of an unwritten summary row is refused, and a written zero vector is not",
          "[validate][export][real]") {
    auto doc = load_export(data("export_unwritten_shapes.txt"));
    REQUIRE(doc.has_value());
    REQUIRE(doc->rows.size() == 5);
    std::vector<ExportDocument> docs{*doc, *doc};
    docs[1].header.seed = docs[0].header.seed + 1;
    const auto refused = [&](const char* pattern) {
        const StatKey k{"owner", pattern, Reduction::Mean};
        auto r = build_reference("x", docs, {{pattern, k}}, win(0, 300));
        if (r.has_value()) return std::string{"accepted"};
        return r.error().message;
    };
    for (const char* p : {"one.object.unwritten", "many.objects.unwritten", "nothing.at.all",
                          "one.object.zero.at.t0"}) {
        INFO(p);
        const std::string msg = refused(p);
        CHECK(msg != "accepted");
        CHECK(msg.find("carries no measurement") != std::string::npos);
        // The message has to say what to do instead, because a summary export simply cannot tell
        // "never written" apart from "one sample of value 0 at t = 0".
        CHECK(msg.find("vector_data") != std::string::npos);
    }
    // A bucketed vector whose every bucket is 0 WAS written: its Max Time is the end of the grid.
    // Refusing it would be the opposite error, so it is pinned here too.
    const StatKey z{"owner", "bucketed.all.zero", Reduction::Mean};
    auto kept = build_reference("x", docs, {{"bucketed.all.zero", z}}, win(0, 300));
    REQUIRE(kept.has_value());
    CHECK(kept->find(z.to_string())->samples[0].second == 0.0);
}

TEST_CASE("a body that contradicts its declared column format is a named parse error",
          "[validate][export][real]") {
    SECTION("a preamble label the declared format does not put there") {
        auto d = load_export(data("export_bad_label.txt"));
        REQUIRE_FALSE(d.has_value());
        CHECK(d.error().code == Errc::Parse);
        INFO(d.error().message);
        CHECK(d.error().message.find("'Report'") != std::string::npos);
        CHECK(d.error().message.find("'Number of values'") != std::string::npos);
        CHECK(d.error().message.find("line") != std::string::npos);
    }
    SECTION("a series with no sample column header") {
        auto d = load_export(data("export_no_sample_header.txt"));
        REQUIRE_FALSE(d.has_value());
        INFO(d.error().message);
        CHECK(d.error().message.find("Sim time") != std::string::npos);
    }
    SECTION("an export that recorded nothing says why") {
        // What a run without -record_gstats TRUE produced: the body is the column-header row and
        // nothing else. The old parser accepted it and reported zero statistics.
        auto d = load_export(data("export_empty_header.txt"));
        REQUIRE(d.has_value());  // the summary form is well formed, it just has no statistic
        CHECK(d->rows.empty());
        const StatKey k{"o", "n", Reduction::Mean};
        std::vector<ExportDocument> docs{*d, *d};
        docs[1].header.seed = 2;
        auto r = build_reference("x", docs, {{"...", k}}, win(0, 300));
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::NotFound);
    }
}

TEST_CASE("every format letter our export scripts pin has an attested label", "[validate][export][real]") {
    // sim/tools/opnet/lib.sh pins HOS# for the series export and HOSF#tT-vsmM for the summary. If
    // one of those letters had no attested label the parser would accept that column unchecked,
    // which is exactly the blindness the first real capture removed. A format whose letters are
    // all attested parses the matching fixture; this test fails if a pinned letter is dropped from
    // the label table.
    const auto parses = [](const char* file) { return load_export(data(file)).has_value(); };
    CHECK(parses("export_real_vector_data_short.txt"));
    CHECK(parses("export_real_vector_header.txt"));
    // A mislabelled column in the summary header row is caught, not carried.
    auto bad = parse_export(
        "#!netlab-opnet-export 1\n#@tool op_cvov\n#@mode vector_header\n#@format HOSF#\n#@net_name d\n#@seed 1\n"
        "Hierarchical Name\tObject\tStatistic\tFile\t# elements\n");
    REQUIRE_FALSE(bad.has_value());
    INFO(bad.error().message);
    CHECK(bad.error().message.find("'Annotation'") != std::string::npos);
}

TEST_CASE("build_reference warns when a captured sample is a seed lattice", "[validate][export][lattice]") {
    // The capture-time half of the seed-lattice check (sim/docs/validation.md 12.1). Written
    // against synthetic exports, because the real one that produced the finding is a property of
    // the reference simulator's seeding and no file of it may enter this repository: the
    // VALUES here are an arithmetic ladder of the shape that capture had, nothing more.
    const auto doc = [](std::uint64_t seed, double value) {
        char buf[768];
        std::snprintf(buf, sizeof buf,
                      "#!netlab-opnet-export 1\n#@tool op_cvov\n#@mode vector_data\n"
                      "#@format HOS#\n#@net_name demo\n#@seed %llu\n#@selection gstats\n"
                      "\nHierarchical name\ttop.n.Stat.Draw (sec)\nObject\tn\n"
                      "Statistic\tStat.Draw (sec)\nNumber of values\t1\nSim time\tValue\n"
                      "500\t%.17g\n",
                      static_cast<unsigned long long>(seed), value);
        auto d = parse_export(buf);
        REQUIRE(d.has_value());
        return *d;
    };
    const std::vector<StatMapping> mappings{
        {"...n.Stat.Draw (sec)", StatKey{"n", "Stat.Draw (sec)", Reduction::Mean}}};
    const std::string key = "n|Stat.Draw (sec)|mean";

    SECTION("a ladder is named, with its step") {
        std::vector<ExportDocument> docs;
        for (int i = 0; i < 8; ++i) docs.push_back(doc(1 + 8000ull * static_cast<unsigned>(i), 5.0 + 0.25 * i));
        auto ref = build_reference("demo", docs, mappings, win(200, 2000));
        REQUIRE(ref.has_value());
        const std::string w = ref->meta_value("lattice-warning");
        INFO(w);
        CHECK(w.find(key) != std::string::npos);
        CHECK(w.find("seed lattice") != std::string::npos);
        CHECK(w.find("0.25") != std::string::npos);
        // The numbers themselves are written anyway: a warning must not cost a capture.
        const ReferenceEntry* e = ref->find(key);
        REQUIRE(e != nullptr);
        CHECK(e->samples.size() == 8);
    }

    SECTION("a sample with structureless values is not warned about") {
        const double v[8] = {5.31, 7.02, 5.88, 9.41, 6.17, 8.73, 5.02, 7.95};
        std::vector<ExportDocument> docs;
        for (int i = 0; i < 8; ++i) docs.push_back(doc(1415 + static_cast<unsigned>(i) * 977, v[i]));
        auto ref = build_reference("demo", docs, mappings, win(200, 2000));
        REQUIRE(ref.has_value());
        CHECK(ref->meta_value("lattice-warning").empty());
    }

    SECTION("a deterministic statistic is not a lattice") {
        // Every exact statistic of every case: same number on every seed. Warning on those would
        // put one on all 67 exact numbers of rip-convergence.
        std::vector<ExportDocument> docs;
        for (int i = 0; i < 8; ++i) docs.push_back(doc(1415 + static_cast<unsigned>(i) * 977, 99.2));
        auto ref = build_reference("demo", docs, mappings, win(200, 2000));
        REQUIRE(ref.has_value());
        CHECK(ref->meta_value("lattice-warning").empty());
    }
}

TEST_CASE("a staging file declares the run length it came from, and a wrong one is refused",
          "[validate][export]") {
    // The one audit the numbers cannot carry. A reference run given a shorter -duration than the
    // case's fills only part of the measurement window: the samples past the run's end are
    // absent, not marked, so the series parses, reduces and compares exactly like a complete one.
    // This is what `#@duration` and check_export_run_duration exist for; the ospf-convergence
    // capture of 2026-12-10 is the case that showed the gap (its notes quoted `-duration 240`
    // for a window closing at 240.005 s, and nothing would have noticed).
    const std::string head =
        "#!netlab-opnet-export 1\n"
        "#@tool     op_cvov\n"
        "#@mode     vector_data\n"
        "#@format   HOS#\n"
        "#@net_name NL-x\n"
        "#@seed     7\n"
        "#@duration 240.005\n"
        "#@command  op_cvov ...\n"
        "# body follows\n"
        "\n"
        "Hierarchical name\tnet.r1.ospf.OSPF.Traffic Sent (bits/sec)\n"
        "Object\tospf of net.r1\n"
        "Statistic\tOSPF.Traffic Sent (bits/sec)\n"
        "Number of values\t4\n"
        "Sim time\tValue\n"
        "70\t384\n"
        "70\t0\n"
        "230\t384\n"
        "230\t0\n";
    auto doc = parse_export(head);
    REQUIRE(doc.has_value());
    REQUIRE(doc->header.has_duration);
    CHECK(doc->header.duration == 240.005);

    SECTION("the declared duration must be the case's own") {
        CHECK(check_export_run_duration(doc->header, 240.005).has_value());
        auto r = check_export_run_duration(doc->header, 240.0);
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("-duration") != std::string::npos);
        // ... in both directions: a longer run puts samples the case never asked for inside a
        // window that closes at the run's end.
        CHECK_FALSE(check_export_run_duration(doc->header, 300.0).has_value());
    }
    SECTION("a staging file from before the field existed is accepted, not guessed at") {
        ExportHeader old = doc->header;
        old.has_duration = false;
        CHECK(check_export_run_duration(old, 240.0).has_value());
    }
    SECTION("build_reference refuses a run that ends before the window closes") {
        const std::vector<StatMapping> m{
            {"...OSPF.Traffic Sent (bits/sec)", StatKey{"r1.ospf", "sent", Reduction::Sum}}};
        std::vector<ExportDocument> two{*doc, *doc};
        two[1].header.seed = 8;
        CHECK(build_reference("x", two, m, win(60.005, 240.005)).has_value());
        for (auto& d : two) d.header.duration = 240.0;
        auto r = build_reference("x", two, m, win(60.005, 240.005));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("never reached its end") != std::string::npos);
    }
    SECTION("the runs of one reference set must all be the same length") {
        const std::vector<StatMapping> m{
            {"...OSPF.Traffic Sent (bits/sec)", StatKey{"r1.ospf", "sent", Reduction::Sum}}};
        std::vector<ExportDocument> two{*doc, *doc};
        two[1].header.seed = 8;
        two[1].header.duration = 480.005;
        auto r = build_reference("x", two, m, win(60.005, 240.005));
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("same length") != std::string::npos);
        // ... and one run that declares nothing beside one that does is the same defect.
        two[1].header.duration = 240.005;
        two[1].header.has_duration = false;
        CHECK_FALSE(build_reference("x", two, m, win(60.005, 240.005)).has_value());
    }
    SECTION("the declared run length reaches the reference file as provenance") {
        const std::vector<StatMapping> m{
            {"...OSPF.Traffic Sent (bits/sec)", StatKey{"r1.ospf", "sent", Reduction::Sum}}};
        std::vector<ExportDocument> two{*doc, *doc};
        two[1].header.seed = 8;
        auto r = build_reference("x", two, m, win(60.005, 240.005));
        REQUIRE(r.has_value());
        CHECK(r->meta_value("run-duration").find("240.005 s") == 0);
    }
    SECTION("a duration that is not a positive number is a named parse error") {
        std::string bad = head;
        bad.replace(bad.find("240.005"), 7, "later");
        auto d = parse_export(bad);
        REQUIRE_FALSE(d.has_value());
        INFO(d.error().message);
        CHECK(d.error().message.find("duration") != std::string::npos);
        std::string neg = head;
        neg.replace(neg.find("240.005"), 7, "-1.0");
        CHECK_FALSE(parse_export(neg).has_value());
    }
}

TEST_CASE("a seed list that sweeps the model's first random draw is flagged", "[validate][export]") {
    // The data is the `ospf-convergence` capture of 2026-12-10: r1's first OSPF write instant,
    // which IS that router's uniform (5, 10) s process-start draw, for the ten seeds
    // 1, 9001, ... 73001 in the case's own order. Over the nine seeds from 9001 it rises
    // monotonically and is affine in the seed (5.8548 + 3.6034e-05 x seed, R^2 = 0.99952), so
    // these ten runs are a lattice sweep of the start phase and not ten replications.
    const std::vector<double> reference_draws = {8.9714049, 6.1751223, 6.4969810, 6.7389740, 7.0502260,
                                                 7.3163570, 7.6125200, 7.8894730, 8.2179920, 8.4926670};
    // Our own engine's draws for the same ten seeds, measured the same day.
    const std::vector<double> our_draws = {7.2462755, 9.8711970, 6.2111710, 7.1174640, 8.7742410,
                                           9.3678780, 8.4346520, 5.9635270, 9.8461010, 5.4946940};

    SECTION("the reference's draws are flagged, and on the run rather than on Spearman") {
        const SeedOrderCheck c = seed_order_check(reference_draws);
        REQUIRE(c.informative);
        CHECK(c.longest_run == 9);
        CHECK(c.run_probability < 1e-4);
        CHECK(c.suspect);
        // The one seed off the affine line (seed 1, which lands high) drags the rank correlation
        // below the Spearman threshold on its own. This is why the check needs both criteria.
        CHECK(c.spearman < kSeedOrderRho);
        CHECK(c.spearman > 0.4);
    }
    SECTION("our own draws are not flagged") {
        const SeedOrderCheck c = seed_order_check(our_draws);
        REQUIRE(c.informative);
        CHECK(c.longest_run == 4);
        CHECK(c.suspect == false);
        CHECK(std::fabs(c.spearman) < 0.5);
    }
    SECTION("a perfect sweep is flagged by either criterion") {
        std::vector<double> ramp;
        for (int i = 0; i < 10; ++i) ramp.push_back(5.0 + 0.4 * i);
        const SeedOrderCheck c = seed_order_check(ramp);
        CHECK(c.spearman == 1.0);
        CHECK(c.longest_run == 10);
        CHECK(c.suspect);
        // ... and so is a descending one.
        std::vector<double> down(ramp.rbegin(), ramp.rend());
        const SeedOrderCheck d = seed_order_check(down);
        CHECK(d.spearman == -1.0);
        CHECK(d.suspect);
    }
    SECTION("it says nothing when the instants carry no information") {
        // A source that starts at t = 0 in every run - every coax-case station, for instance.
        CHECK_FALSE(seed_order_check(std::vector<double>(10, 0.0)).informative);
        // Too few seeds to say anything at all.
        CHECK_FALSE(seed_order_check(std::vector<double>{1.0, 2.0, 3.0}).informative);
        // Fewer than half the values distinct is not enough either: five of these eight runs
        // wrote first at the same instant, so the order of the other three says nothing.
        CHECK_FALSE(seed_order_check(std::vector<double>{1, 1, 1, 1, 1, 1, 2, 3}).informative);
        // Exactly half distinct is accepted, which is the boundary this pins.
        CHECK(seed_order_check(std::vector<double>{1, 1, 1, 1, 2, 3, 4, 5}).informative);
    }
    SECTION("it reaches the reference file's provenance") {
        // Two staging documents is the smallest set build_reference accepts; the check needs
        // four, so four it is, with first instants that ramp.
        const auto doc_at = [](double first, std::uint64_t seed) {
            std::string s =
                "#!netlab-opnet-export 1\n"
                "#@tool     op_cvov\n"
                "#@mode     vector_data\n"
                "#@format   HOS#\n"
                "#@net_name NL-x\n"
                "#@seed     " + std::to_string(seed) + "\n"
                "#@command  op_cvov ...\n"
                "# body\n"
                "\n"
                "Hierarchical name\tnet.r1.ospf.OSPF.Traffic Sent (bits/sec)\n"
                "Object\tospf of net.r1\n"
                "Statistic\tOSPF.Traffic Sent (bits/sec)\n"
                "Number of values\t2\n"
                "Sim time\tValue\n";
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.6f\t384\n", first);
            s += buf;
            std::snprintf(buf, sizeof buf, "%.6f\t0\n", first);
            s += buf;
            return parse_export(s);
        };
        std::vector<ExportDocument> docs;
        for (int i = 0; i < 4; ++i) {
            auto d = doc_at(70.0 + 0.5 * i, static_cast<std::uint64_t>(1 + 8000 * i));
            REQUIRE(d.has_value());
            docs.push_back(std::move(*d));
        }
        const std::vector<StatMapping> m{
            {"...OSPF.Traffic Sent (bits/sec)", StatKey{"r1.ospf", "sent", Reduction::Sum}}};
        auto r = build_reference("x", docs, m, win(60.0, 240.0));
        REQUIRE(r.has_value());
        INFO(r->meta_value("seed-order-warning"));
        CHECK(r->meta_value("seed-order-warning").find("not") != std::string::npos);
        CHECK(r->meta_value("seed-order-warning").find("OSPF.Traffic Sent") != std::string::npos);
        // Shuffle the first instants out of seed order and the warning goes away, with the same
        // reduced numbers - which is the point: nothing in the numbers shows this.
        std::vector<ExportDocument> shuffled;
        const double order[4] = {71.0, 70.0, 71.5, 70.5};
        for (int i = 0; i < 4; ++i) {
            auto d = doc_at(order[i], static_cast<std::uint64_t>(1 + 8000 * i));
            REQUIRE(d.has_value());
            shuffled.push_back(std::move(*d));
        }
        auto r2 = build_reference("x", shuffled, m, win(60.0, 240.0));
        REQUIRE(r2.has_value());
        CHECK(r2->meta_value("seed-order-warning").empty());
        CHECK(r2->entries.begin()->second.value == r->entries.begin()->second.value);
    }
}
