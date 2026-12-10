// The checked-in reference-number format: round trip, the shipped files, and the error reporting.
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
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
        // file - unless the case declares that the quantity has no closed form at all, which is a
        // property of the statistic and not a gap in the file (StatTarget::no_closed_form).
        std::size_t without_theory = 0;
        for (const auto& t : c.stats) {
            const std::string key = t.key.to_string();
            INFO(c.id << " / " << key);
            const ReferenceEntry* e = ref.find(key);
            if (t.no_closed_form) {
                ++without_theory;
                CHECK(e == nullptr);
                CHECK_FALSE(t.comment.empty());
                continue;
            }
            REQUIRE(e != nullptr);
            CHECK(e->value.has_value());
        }
        CHECK(ref.entries.size() == c.stats.size() - without_theory);
        // The file is exactly what the writer would produce, so a regenerated file diffs to nothing.
        const auto path = reference_file(reference_root(), c.id, ReferenceKind::Analytic);
        CHECK(write_reference(ref) == read_text(path));
    }
    CHECK(analytic_files == 5);
}

// The same guard for the CAPTURED files, which the test above does not look at. They are the ones
// that carry the 1:1 claim, they are the ones a hand edit would be invisible in - the writer is
// canonical, so an edited file no longer round-trips - and they are the ones whose provenance has
// to say what was run: a captured number with no window, no run count and no run length cannot be
// checked against the case it is compared with.
TEST_CASE("the shipped captured reference files are well formed and canonical", "[validate][reference]") {
    const CaseCatalogue cat = builtin_cases();
    std::size_t captured_files = 0;
    for (const auto& c : cat.all()) {
        auto bundle = load_reference_bundle(reference_root(), c.id);
        REQUIRE(bundle.has_value());
        if (!bundle->opnet) continue;
        ++captured_files;
        const auto& ref = *bundle->opnet;
        INFO(c.id);
        CHECK(ref.case_id == c.id);
        CHECK(ref.kind == ReferenceKind::Opnet);
        // Provenance, all three mandatory: which simulated interval the numbers cover, how many
        // runs are behind them, and the run length - without the last, run_case can only warn
        // that a window edit since the capture cannot be detected.
        CHECK_FALSE(ref.meta_value("window").empty());
        CHECK_FALSE(ref.meta_value("runs").empty());
        CHECK_FALSE(ref.meta_value("case-duration").empty());
        CHECK_FALSE(ref.meta_value("command").empty());
        // and all three must agree with the case, numerically: six decimals is what the writer
        // prints, so half of the last digit is the tightest claim the file can carry.
        const auto leading = [](const std::string& s, std::size_t from = 0) {
            return std::strtod(s.c_str() + from, nullptr);
        };
        const std::string win = ref.meta_value("window");
        const auto dots = win.find("..");
        REQUIRE(dots != std::string::npos);
        CHECK_THAT(leading(win), WithinAbs(c.window().start.seconds(), 5e-7));
        CHECK_THAT(leading(win, dots + 2), WithinAbs(c.window().end.seconds(), 5e-7));
        CHECK_THAT(leading(ref.meta_value("case-duration")), WithinAbs(c.duration_s, 5e-7));
        CHECK(std::stoul(ref.meta_value("runs")) == c.seeds.size());
        // Every captured entry belongs to a statistic of the case that declares a reference-side
        // pattern, is not derived, and carries one sample per seed of the case's list. A single
        // replication is refused when the bundle is loaded; this pins the whole list, so a
        // capture that silently lost a seed is a failure and not a quietly narrower sample.
        for (const auto& [stat, entry] : ref.entries) {
            INFO(c.id << " / " << stat);
            const StatTarget* t = nullptr;
            for (const auto& s : c.stats)
                if (s.key.to_string() == stat) t = &s;
            REQUIRE(t != nullptr);
            CHECK_FALSE(t->derived);
            CHECK_FALSE(t->opnet_pattern.empty());
            CHECK(entry.samples.size() == c.seeds.size());
            std::vector<std::uint64_t> seeds;
            for (const auto& [seed, number] : entry.samples) {
                seeds.push_back(seed);
                (void)number;
            }
            std::sort(seeds.begin(), seeds.end());
            std::vector<std::uint64_t> want = c.seeds;
            std::sort(want.begin(), want.end());
            CHECK(seeds == want);
        }
        // The file is exactly what the writer would produce, so a regenerated file diffs to
        // nothing and a hand edit does not survive review.
        const auto path = reference_file(reference_root(), c.id, ReferenceKind::Opnet);
        CHECK(write_reference(ref) == read_text(path));
    }
    // eth-coax-bus-csmacd and ospf-convergence, the two cases compared against the reference
    // simulator so far. Raising this is how a third one announces itself.
    CHECK(captured_files == 2);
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
