// The checked-in reference-number format: round trip, the shipped files, and the error reporting.
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdio>
#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <ios>
#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "netlab/validate/case.hpp"
#include "netlab/validate/reference.hpp"

using namespace netlab;
using namespace netlab::validate;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

std::filesystem::path reference_root() { return std::filesystem::path(NETLAB_VALIDATE_REFERENCE_DIR); }

std::string read_text(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in);
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

std::filesystem::path temp_root(const char* name) {
    const auto p = std::filesystem::temp_directory_path() / ("netlab-validate-tests-" + std::to_string(::getpid())) / name;
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);
    return p;
}

}  // namespace

TEST_CASE("reference files round trip byte for byte", "[validate][reference]") {
    ReferenceSet r;
    r.case_id = "demo-case";
    r.kind = ReferenceKind::Opnet;
    r.meta.emplace_back("tool", "op_cvov");
    r.meta.emplace_back("note", "a sentence with spaces and (parentheses)");
    r.set_value("a.b|Some Stat (bits/sec)|sum-per-time", 1234.5);
    r.add_sample("a.b|Some Stat (bits/sec)|sum-per-time", 7, 1230.0);
    r.add_sample("a.b|Some Stat (bits/sec)|sum-per-time", 3, 1239.0);
    r.set_value("a.b|Other (sec)|mean", 0.25);

    const std::string text = write_reference(r);
    auto back = parse_reference(text);
    REQUIRE(back.has_value());
    CHECK(back->case_id == "demo-case");
    CHECK(back->kind == ReferenceKind::Opnet);
    CHECK(back->meta == r.meta);
    REQUIRE(back->entries.size() == 2);
    const ReferenceEntry* e = back->find("a.b|Some Stat (bits/sec)|sum-per-time");
    REQUIRE(e != nullptr);
    REQUIRE(e->value.has_value());
    CHECK(*e->value == 1234.5);
    REQUIRE(e->samples.size() == 2);
    CHECK(e->samples[0].first == 3);  // the writer sorts samples by seed
    CHECK(e->samples[1].first == 7);
    // Writing the parsed form again is idempotent, which is what makes a reference update
    // reviewable as a diff.
    CHECK(write_reference(*back) == text);

    SECTION("exact doubles survive the trip") {
        ReferenceSet p;
        p.case_id = "x";
        p.kind = ReferenceKind::Analytic;
        for (double v : {0.1, 1.0 / 3.0, 1e-18, 1.7976931348623157e308, -0.0030000000000000001})
            p.set_value("o|n" + std::to_string(v) + "|mean", v);
        auto q = parse_reference(write_reference(p));
        REQUIRE(q.has_value());
        REQUIRE(q->entries.size() == p.entries.size());
        auto ip = p.entries.begin();
        for (const auto& [k, e2] : q->entries) {
            CHECK(k == ip->first);
            CHECK(*e2.value == *ip->second.value);
            ++ip;
        }
    }
}

TEST_CASE("reference_summary turns per-seed samples into a comparable sample", "[validate][reference]") {
    ReferenceEntry e;
    e.samples = {{3, 2.0}, {1, 1.0}, {2, 3.0}};
    auto s = reference_summary(e);
    REQUIRE(s.has_value());
    CHECK(s->n == 3);
    CHECK(s->mean == 2.0);
    CHECK(s->values == std::vector<double>{1.0, 3.0, 2.0});  // ordered by seed
    ReferenceEntry empty;
    empty.value = 5.0;
    CHECK_FALSE(reference_summary(empty).has_value());
}

TEST_CASE("a malformed reference file says what is wrong and where", "[validate][reference]") {
    struct Case {
        const char* text;
        const char* expect;
    };
    const Case cases[] = {
        {"case x\nsource analytic\n", "version"},
        {"version 1\nsource analytic\n", "case"},
        {"version 1\ncase x\n", "source"},
        {"version 2\ncase x\nsource analytic\n", "unsupported reference format version"},
        {"version 1\ncase x\nsource nowhere\n", "unknown reference source"},
        {"version 1\ncase x\nsource analytic\nnonsense here\n", "unknown keyword"},
        {"version 1\ncase x\nsource analytic\nvalue \"a|b\" 1\n", "not a statistic key"},
        {"version 1\ncase x\nsource analytic\nvalue \"a|b|mean\" notanumber\n", "not a finite number"},
        {"version 1\ncase x\nsource analytic\nvalue \"a|b|mean\" 1 2\n", "trailing text"},
        {"version 1\ncase x\nsource analytic\nsample \"a|b|mean\" 1\n", "needs a seed and a number"},
        {"version 1\ncase x\nsource analytic\nvalue \"a|b|mean\" inf\n", "not a finite number"},
        {"version 1\ncase x\nsource analytic\nmeta\n", "meta needs a key"},
        {"version 1\ncase x\nsource analytic\nvalue \"unterminated 1\n", "unterminated"},
        {"value \"a|b|mean\" 1\nversion 1\ncase x\nsource analytic\n", "before 'version'"},
    };
    for (const auto& c : cases) {
        auto r = parse_reference(c.text);
        INFO("input: " << c.text);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == Errc::Parse);
        INFO("message: " << r.error().message);
        CHECK(r.error().message.find(c.expect) != std::string::npos);
    }
    SECTION("comments and blank lines are ignored") {
        auto r = parse_reference("# a comment\n\n   \nversion 1\ncase x\nsource analytic\n# another\n");
        REQUIRE(r.has_value());
        CHECK(r->entries.empty());
    }
}

TEST_CASE("the shipped reference files are well formed and canonical", "[validate][reference]") {
    const CaseCatalogue cat = builtin_cases();
    std::size_t analytic_files = 0;
    for (const auto& c : cat.all()) {
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        if (!bundle->analytic) {
            CHECK(c.state == CaseState::Pending);  // a ready case must ship an analytic reference
            continue;
        }
        ++analytic_files;
        const auto& ref = *bundle->analytic;
        CHECK(ref.case_id == c.id);
        CHECK(ref.kind == ReferenceKind::Analytic);
        CHECK_FALSE(ref.meta.empty());
        CHECK_FALSE(ref.meta_value("derivation").empty());  // every number must say where it is from
        CHECK_FALSE(ref.meta_value("checked-by").empty());
        // Every statistic the case compares has a reference number, and nothing else is in the
        // file - EXCEPT the statistics the file itself declares to have no closed form, in a
        // `meta no-closed-form` line listing their keys. A quantity a closed form cannot produce
        // (the time a TCP transfer takes) must not acquire an invented reference number just to
        // keep this check simple, and it must not be omitted silently either: the file has to say
        // which statistics it leaves out, and this is where that is enforced.
        //
        // Most cases declare nothing, because a closed form covers all of their statistics.
        // `eth-coax-collisions` is the opposite extreme and the reason the rule is worth having:
        // it has a closed form for its two offered-load controls and for nothing else, because
        // 1-persistent CSMA/CD with a Poisson offered process has none for the collision count,
        // the attempts per frame, the carried load or the frame delay. Inventing one - a textbook
        // saturation-throughput approximation, say - would have been the dishonest way to keep
        // this check simple; leaving those eight out silently is the other dishonest way, and the
        // declaration is what makes them visible in the file instead.
        const std::string unprovable = ref.meta_value("no-closed-form");
        std::size_t declared_unprovable = 0;
        for (const auto& t : c.stats) {
            const std::string key = t.key.to_string();
            INFO(c.id << " / " << key);
            const ReferenceEntry* e = ref.find(key);
            const bool listed = unprovable.find('"' + key + '"') != std::string::npos;
            // `StatTarget::no_closed_form` is the same statement made in the case definition, and
            // one direction of the implication always holds: a flagged statistic must be declared
            // in the file, or the file is silently short of it. The CONVERSE does not hold and
            // must not be asserted - `validate()` refuses the flag on a derived statistic or one
            // with no reference-side pattern, and rip-convergence's four convergence times are
            // exactly that: derived, captured through the OT routing-table channel rather than a
            // probe, and genuinely without a closed form. For them the file's declaration is the
            // only place the statement can live.
            if (t.no_closed_form) CHECK(listed);
            if (listed) {
                ++declared_unprovable;
                CHECK(e == nullptr);
                CHECK_FALSE(t.comment.empty());
                continue;
            }
            REQUIRE(e != nullptr);
            CHECK(e->value.has_value());
        }
        CHECK(ref.entries.size() + declared_unprovable == c.stats.size());
        // Nothing may be listed that is not a statistic of the case: a stale key in that line
        // would weaken the check above without anyone noticing.
        CHECK(std::count(unprovable.begin(), unprovable.end(), '"') == 2 * static_cast<long>(declared_unprovable));
        // The file is exactly what the writer would produce, so a regenerated file diffs to nothing.
        const auto path = reference_file(reference_root(), c.id, ReferenceKind::Analytic);
        CHECK(write_reference(ref) == read_text(path));
    }
    CHECK(analytic_files == 11);
}

// A captured reference is only comparable against the window and the run length it was reduced
// over, and `run_case` says so: it refuses a file whose `meta window` or `meta case-duration`
// disagrees with the case, and WARNS when the file carries neither, because then it cannot tell.
// Both lines are therefore part of a captured file, not optional provenance - and a file derived
// offline from staging text (`parse-export --case`) has to carry them exactly like one written by
// `capture-reference`, which until 2026-12-10 it did not.
TEST_CASE("every shipped captured reference declares the window and run length it was reduced over",
          "[validate][reference]") {
    const CaseCatalogue cat = builtin_cases();
    std::size_t captured_files = 0;
    for (const auto& c : cat.all()) {
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        if (!bundle->opnet) continue;
        ++captured_files;
        const auto& ref = *bundle->opnet;
        INFO(c.id);
        CHECK(ref.kind == ReferenceKind::Opnet);
        // The run length, which is what the captured numbers were produced by.
        const std::string dur = ref.meta_value("case-duration");
        REQUIRE_FALSE(dur.empty());
        CHECK(std::stod(dur) == Catch::Approx(c.duration_s).epsilon(0).margin(1e-6));
        // The measurement window the series were reduced over.
        const std::string win = ref.meta_value("window");
        REQUIRE_FALSE(win.empty());
        double a = 0, b = 0;
        REQUIRE(std::sscanf(win.c_str(), "%lf..%lf", &a, &b) == 2);
        CHECK(a == Catch::Approx(c.warmup_s).epsilon(0).margin(1e-6));
        CHECK(b == Catch::Approx(c.duration_s).epsilon(0).margin(1e-6));
        // Every captured entry carries one sample per run of a replication, never a single one:
        // a one-sample captured entry is what the loader refuses, and a shipped file must not be
        // sitting on the edge of that rule.
        for (const auto& [key, e] : ref.entries) {
            INFO(c.id << " / " << key);
            CHECK(e.samples.size() >= 2);
        }
    }
    CHECK(captured_files == 11);  // aloha-bus-collisions, eth-coax-bus-csmacd,
                                  // eth-coax-collisions, eth-switched-lan, ip-forward-chain,
                                  // mm1-queue, ospf-convergence, ptp-link-throughput-delay,
                                  // rip-convergence, tcp-transfer and udp-app-throughput -
                                  // every case in the catalogue now has a capture
}

TEST_CASE("every captured reference says what it was captured from", "[validate][reference]") {
    // A measured reference file is only comparable with the case as it stands now if it was
    // reduced over the same window and came from runs of the same length and the same seeds. The
    // comparison checks all three at run time and warns or refuses; this test makes a file that
    // has lost its provenance a build failure instead of a warning on a report nobody reads.
    const CaseCatalogue cat = builtin_cases();
    std::size_t captured = 0;
    for (const auto& c : cat.all()) {
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        if (!bundle->opnet) continue;
        ++captured;
        const auto& ref = *bundle->opnet;
        INFO(c.id);
        CHECK(ref.case_id == c.id);
        CHECK(ref.kind == ReferenceKind::Opnet);
        // Where the numbers came from, in the reference simulator's own terms.
        CHECK_FALSE(ref.meta_value("net_name").empty());
        CHECK_FALSE(ref.meta_value("command").empty());
        CHECK_FALSE(ref.meta_value("selection").empty());
        CHECK_FALSE(ref.meta_value("captured-by").empty());
        // The run length, as a number the comparison can check against the case.
        const std::string dur = ref.meta_value("case-duration");
        REQUIRE_FALSE(dur.empty());
        CHECK_THAT(std::stod(dur), WithinRel(c.duration_s, 1e-12));
        // The window, written as "<a>..<b> s".
        const std::string win = ref.meta_value("window");
        REQUIRE_FALSE(win.empty());
        const std::size_t dots = win.find("..");
        REQUIRE(dots != std::string::npos);
        CHECK_THAT(std::stod(win.substr(0, dots)), WithinRel(c.window().start.seconds(), 1e-12));
        CHECK_THAT(std::stod(win.substr(dots + 2)), WithinRel(c.window().end.seconds(), 1e-12));
        // One sample per seed the case runs, for every statistic in the file, so the two sides
        // are paired and not merely equal on average.
        CHECK(ref.meta_value("runs") == std::to_string(c.seeds.size()));
        for (const auto& [key, e] : ref.entries) {
            INFO(key);
            CHECK(e.samples.size() == c.seeds.size());
            for (const auto& [seed, value] : e.samples) {
                (void)value;
                CHECK(std::find(c.seeds.begin(), c.seeds.end(), seed) != c.seeds.end());
            }
        }
    }
    // How many cases have been compared against the reference simulator. The count is here so
    // that a capture which quietly disappears from the tree is a failure and not a silent
    // downgrade to "compared against theory only".
    CHECK(captured == 11);
}

// The third guard on the CAPTURED files, and the one a hand edit cannot survive: they carry the
// 1:1 claim, the writer is canonical, so a file edited by hand no longer round-trips. It also
// pins what a captured entry may be: a statistic of the case, reached through a channel the case
// declares.
TEST_CASE("the shipped captured reference files are canonical, and every entry belongs to a case",
          "[validate][reference]") {
    const CaseCatalogue cat = builtin_cases();
    std::size_t captured_files = 0;
    for (const auto& c : cat.all()) {
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        if (!bundle->opnet) continue;
        ++captured_files;
        const auto& ref = *bundle->opnet;
        INFO(c.id);
        for (const auto& [stat, entry] : ref.entries) {
            INFO(c.id << " / " << stat);
            const StatTarget* t = c.find_stat(stat);
            REQUIRE(t != nullptr);
            CHECK_FALSE(t->opnet_unreachable);
            // Two capture channels exist and a statistic belongs to exactly one of them. The
            // probe channel: a reference-side pattern, and a value the reference records itself.
            // The second channel is rip-convergence's OT routing-table report, whose numbers are
            // a forwarding table and not a series, so the statistics it fills are the case's
            // DERIVED ones and have no pattern - and then the file has to name that channel, or
            // nothing in the tree says where those numbers came from.
            if (t->derived) {
                CHECK(t->opnet_pattern.empty());
                INFO("a derived captured statistic needs the file to name its channel");
                CHECK_FALSE(ref.meta_value("rtable-channel").empty());
            } else {
                CHECK_FALSE(t->opnet_pattern.empty());
            }
        }
        // The file is exactly what the writer would produce, so a regenerated file diffs to
        // nothing and a hand edit does not survive review.
        const auto path = reference_file(reference_root(), c.id, ReferenceKind::Opnet);
        CHECK(write_reference(ref) == read_text(path));
    }
    CHECK(captured_files == 11);
}

TEST_CASE("the reference bundle prefers measured numbers over theory", "[validate][reference]") {
    const auto root = temp_root("bundle");
    ReferenceSet analytic;
    analytic.case_id = "demo";
    analytic.kind = ReferenceKind::Analytic;
    analytic.set_value("o|only-theory|mean", 1.0);
    analytic.set_value("o|both|mean", 2.0);
    REQUIRE(save_reference(analytic, reference_file(root, "demo", ReferenceKind::Analytic)).has_value());

    ReferenceSet measured;
    measured.case_id = "demo";
    measured.kind = ReferenceKind::Opnet;
    measured.set_value("o|both|mean", 2.5);
    REQUIRE(save_reference(measured, reference_file(root, "demo", ReferenceKind::Opnet)).has_value());

    auto b = load_reference_bundle(root, "demo");
    REQUIRE(b.has_value());
    REQUIRE(b->opnet.has_value());
    REQUIRE(b->analytic.has_value());
    CHECK(b->best_for("o|both|mean")->kind == ReferenceKind::Opnet);
    CHECK(b->best_for("o|only-theory|mean")->kind == ReferenceKind::Analytic);
    CHECK(b->best_for("o|unknown|mean") == nullptr);

    SECTION("a file that belongs to another case is refused") {
        ReferenceSet wrong = analytic;
        wrong.case_id = "someone-else";
        REQUIRE(save_reference(wrong, reference_file(root, "demo", ReferenceKind::Analytic)).has_value());
        auto r = load_reference_bundle(root, "demo");
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("someone-else") != std::string::npos);
    }
    SECTION("a file whose source does not match its name is refused") {
        ReferenceSet wrong = analytic;
        wrong.kind = ReferenceKind::Opnet;
        REQUIRE(save_reference(wrong, reference_file(root, "demo", ReferenceKind::Analytic)).has_value());
        auto r = load_reference_bundle(root, "demo");
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("source") != std::string::npos);
    }
    SECTION("a case with no reference tree at all is not an error") {
        auto none = load_reference_bundle(root, "no-such-case");
        REQUIRE(none.has_value());
        CHECK_FALSE(none->opnet.has_value());
        CHECK_FALSE(none->analytic.has_value());
    }
}

TEST_CASE("a reference file that cannot produce a verdict is refused", "[validate][reference]") {
    const auto root = temp_root("reference-guards");

    SECTION("a repeated (statistic, seed) is not a second replication") {
        auto r = parse_reference("version 1\ncase demo\nsource opnet\n"
                                 "sample \"o|s|mean\" 7 1.5\n"
                                 "sample \"o|s|mean\" 8 1.6\n"
                                 "sample \"o|s|mean\" 7 1.5\n");
        REQUIRE_FALSE(r.has_value());
        INFO(r.error().message);
        CHECK(r.error().message.find("seed 7") != std::string::npos);
        CHECK(r.error().message.find("line 6") != std::string::npos);
    }
    SECTION("a second value line for the same statistic is refused") {
        auto r = parse_reference("version 1\ncase demo\nsource analytic\n"
                                 "value \"o|s|mean\" 1\nvalue \"o|s|mean\" 2\n");
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("second 'value'") != std::string::npos);
    }
    SECTION("a captured reference with one sample for a statistic is refused on load") {
        std::filesystem::create_directories(root / "demo");
        std::ofstream(reference_file(root, "demo", ReferenceKind::Opnet))
            << "version 1\ncase demo\nsource opnet\nsample \"o|s|mean\" 7 1.5\n";
        auto b = load_reference_bundle(root, "demo");
        REQUIRE_FALSE(b.has_value());
        INFO(b.error().message);
        CHECK(b.error().message.find("at least two independent runs") != std::string::npos);
    }
    SECTION("an analytic reference with samples but no value is refused on load, not silently ignored") {
        std::filesystem::create_directories(root / "demo2");
        std::ofstream(reference_file(root, "demo2", ReferenceKind::Analytic))
            << "version 1\ncase demo2\nsource analytic\nsample \"o|s|mean\" 7 1.5\nsample \"o|s|mean\" 8 1.6\n";
        auto b = load_reference_bundle(root, "demo2");
        REQUIRE_FALSE(b.has_value());
        INFO(b.error().message);
        CHECK(b.error().message.find("closed form") != std::string::npos);
    }
}
