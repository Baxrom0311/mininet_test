// The parsers for the reference simulator's text exports, against staging samples we wrote
// ourselves (tests/data/export_*.txt - synthetic, with a provenance note inside each file).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <filesystem>
#include <fstream>
#include <string>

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
