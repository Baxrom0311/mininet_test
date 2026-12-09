// Profile scheduling: acceptance tests 10 to 14 of spec 19 (start time, start-time offsets,
// operation modes, application and profile repeatability, traffic scaling, and a profile that
// ends with its last application).
//
// The observable is the FTP client: with an inter-request time far beyond the application
// duration every instance sends exactly one request, at the instant the application manager was
// created, so the times of "Client Ftp.Traffic Sent (bytes/sec)" are the application start times.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include "appnet.hpp"

using namespace netlab;
using namespace netlab::apps;
using namespace netlab::apps::testing;
using Catch::Matchers::WithinAbs;

namespace {

// start times of the FTP requests of application dimension `dim`
std::vector<double> starts(AppScenario& sc, int dim = 0) {
    std::vector<double> out;
    for (const auto& s : sc.stat(sc.client.app, "Client Ftp.Traffic Sent (bytes/sec)", dim))
        if (s.value > 0) out.push_back(s.time.seconds());
    return out;
}

Options ftp_options(std::vector<ProfileDef> profiles, std::vector<AppDefinition> apps,
                    std::vector<std::string> client_profiles) {
    Options o;
    o.apps = std::move(apps);
    o.profiles = std::move(profiles);
    o.client_profiles = std::move(client_profiles);
    return o;
}

}  // namespace

TEST_CASE("profile Start Time and a Start Time Offset place the application start", "[profiles]") {
    // acceptance test 10
    ProfileDef p = one_app_profile("P", "ftp", "constant (100)", "constant (5)");
    AppScenario sc(ftp_options({p}, {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P"}));
    sc.run(400);
    CHECK(sc.net().errors().empty());
    const auto s = starts(sc);
    REQUIRE(s.size() == 1);  // Once at Start Time: exactly one profile instance
    CHECK_THAT(s[0], WithinAbs(105.0, 1e-9));
}

TEST_CASE("Serial (Ordered) applies the offset again after the previous application ends", "[profiles]") {
    // acceptance test 11
    ProfileDef p;
    p.name = "P";
    p.start_time = "constant (100)";
    p.mode = OperationMode::SerialOrdered;
    for (const char* name : {"ftp-a", "ftp-b"}) {
        ProfileAppRow r;
        r.name = name;
        r.start_offset = "constant (5)";
        r.duration = "constant (10)";
        r.repetitions = "constant (0)";
        p.apps.push_back(r);
    }
    AppScenario sc(ftp_options({p},
                               {ftp_app("ftp-a", "constant (10000)", "constant (1000)"),
                                ftp_app("ftp-b", "constant (10000)", "constant (1000)")},
                               {"P"}));
    sc.run(400);
    CHECK(sc.net().errors().empty());
    const auto a = starts(sc, 0);
    const auto b = starts(sc, 1);
    REQUIRE(a.size() == 1);
    REQUIRE(b.size() == 1);
    CHECK_THAT(a[0], WithinAbs(105.0, 1e-9));
    CHECK_THAT(b[0], WithinAbs(120.0, 1e-9));  // 100 + 5 + 10 + 5
}

TEST_CASE("Simultaneous starts every application row at the same offset", "[profiles]") {
    ProfileDef p;
    p.name = "P";
    p.start_time = "constant (100)";
    p.mode = OperationMode::Simultaneous;
    for (const char* name : {"ftp-a", "ftp-b"}) {
        ProfileAppRow r;
        r.name = name;
        r.start_offset = "constant (5)";
        r.duration = "constant (10)";
        r.repetitions = "constant (0)";
        p.apps.push_back(r);
    }
    AppScenario sc(ftp_options({p},
                               {ftp_app("ftp-a", "constant (10000)", "constant (1000)"),
                                ftp_app("ftp-b", "constant (10000)", "constant (1000)")},
                               {"P"}));
    sc.run(400);
    const auto a = starts(sc, 0);
    const auto b = starts(sc, 1);
    REQUIRE(a.size() == 1);
    REQUIRE(b.size() == 1);
    CHECK_THAT(a[0], WithinAbs(105.0, 1e-9));
    CHECK_THAT(b[0], WithinAbs(105.0, 1e-9));
}

TEST_CASE("application repeatability: Serial and Concurrent repetition patterns", "[profiles]") {
    // acceptance test 12
    auto build = [](RepetitionPattern pattern) {
        ProfileDef p;
        p.name = "P";
        p.start_time = "constant (100)";
        p.mode = OperationMode::Simultaneous;
        ProfileAppRow r;
        r.name = "ftp";
        r.start_offset = "constant (5)";
        r.duration = "constant (10)";
        r.repetitions = "constant (2)";
        r.inter_repetition_time = "constant (30)";
        r.pattern = pattern;
        p.apps.push_back(r);
        return p;
    };
    {
        AppScenario sc(ftp_options({build(RepetitionPattern::Serial)},
                                   {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P"}));
        sc.run(500);
        const auto s = starts(sc);
        REQUIRE(s.size() == 3);  // outcome + 1 runs
        CHECK_THAT(s[0], WithinAbs(105.0, 1e-9));
        CHECK_THAT(s[1], WithinAbs(145.0, 1e-9));  // 105 + duration 10 + inter-repetition 30
        CHECK_THAT(s[2], WithinAbs(185.0, 1e-9));
    }
    {
        AppScenario sc(ftp_options({build(RepetitionPattern::Concurrent)},
                                   {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P"}));
        sc.run(500);
        const auto s = starts(sc);
        REQUIRE(s.size() == 3);
        CHECK_THAT(s[0], WithinAbs(105.0, 1e-9));
        CHECK_THAT(s[1], WithinAbs(135.0, 1e-9));  // inter-repetition from the previous start
        CHECK_THAT(s[2], WithinAbs(165.0, 1e-9));
    }
}

TEST_CASE("Traffic Scaling Factor 2.5 creates three managers per spawn", "[profiles]") {
    // acceptance test 13
    Options o = ftp_options({one_app_profile("P", "ftp", "constant (100)", "constant (5)")},
                            {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P"});
    o.traffic_scaling = 2.5;
    AppScenario sc(o);
    sc.run(400);
    const auto s = starts(sc);
    REQUIRE(s.size() == 3);
    for (double t : s) CHECK_THAT(t, WithinAbs(105.0, 1e-9));
}

TEST_CASE("profile repeatability with Duration End of Last Application", "[profiles]") {
    // acceptance test 14: the profile ends when its last application instance closes, so the
    // next profile repetition is scheduled from that moment (105 + 10 + 30 = 145, and the
    // application's own offset of 5 puts its request at 150).
    ProfileDef p = one_app_profile("P", "ftp", "constant (100)", "constant (5)");
    p.apps[0].duration = "constant (10)";
    p.duration = "End of Last Application";
    p.repetitions = "constant (1)";
    p.inter_repetition_time = "constant (30)";
    p.pattern = RepetitionPattern::Serial;
    AppScenario sc(ftp_options({p}, {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P"}));
    sc.run(400);
    CHECK(sc.net().errors().empty());
    const auto s = starts(sc);
    REQUIRE(s.size() == 2);
    CHECK_THAT(s[0], WithinAbs(105.0, 1e-9));
    CHECK_THAT(s[1], WithinAbs(150.0, 1e-9));
}

TEST_CASE("a Start Time Offset of Never never starts the application", "[profiles]") {
    ProfileDef p = one_app_profile("P", "ftp", "constant (100)", "Never");
    AppScenario sc(ftp_options({p}, {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P"}));
    sc.run(400);
    CHECK(starts(sc).empty());
    CHECK(sc.net().errors().empty());
}

TEST_CASE("an unknown profile or application name is reported and skipped", "[profiles]") {
    Options o = ftp_options({one_app_profile("P", "nonexistent-app", "constant (100)")},
                            {ftp_app("ftp", "constant (10000)", "constant (1000)")}, {"P", "no-such-profile"});
    AppScenario sc(o);
    sc.run(200);
    int missing = 0;
    for (const auto& line : sc.net().logs())
        if (line.find("missing profile") != std::string::npos || line.find("missing application") != std::string::npos)
            ++missing;
    CHECK(missing == 2);
    CHECK(starts(sc).empty());
}
