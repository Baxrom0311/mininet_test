// The ageing timer over a running network: the sweep phase, the retry sequence of an
// unanswered request, resolved-entry expiry, and what the timer attributes change
// (spec-ethernet-arp.md 13.4 and acceptance tests 30, 31).
#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "arpnet.hpp"

using namespace netlab;
using namespace netlab::arp;
using namespace netlab::arp::testing;

namespace {

netaddr::Ipv4Address ip(const char* s) { return *netaddr::Ipv4Address::parse(s); }

// One host that talks to nobody: every request it broadcasts goes unanswered.
struct LoneHost {
    Fixture fx;
    Host* a = nullptr;
    Host* silent = nullptr;

    explicit LoneHost(std::optional<CacheConfig> params = std::nullopt) {
        fx.set_sim_efficiency(false);
        HostSpec sa;
        sa.name = "A";
        sa.ip = ip("10.0.0.1");
        sa.mac = 1;
        sa.arp_params = params;
        a = &fx.add_host(sa);
        // A second host so that the broadcast has somewhere to go; it owns no address that is
        // ever asked for, so it never answers.
        HostSpec sb;
        sb.name = "B";
        sb.ip = ip("10.0.0.2");
        sb.mac = 2;
        sb.arp_params = params;
        silent = &fx.add_host(sb);
        fx.connect_all(us(20));
    }
};

std::vector<double> request_times(const std::vector<MacFrame>& v) {
    std::vector<double> out;
    for (const auto& f : v)
        if (f.format == kFmtArpV2) out.push_back(f.at.seconds());
    return out;
}

}  // namespace

TEST_CASE("the sweeps fall on multiples of the granularity from time zero",
          "[arp][timer][acceptance]") {
    // Acceptance test 30's timer phase: the first sweep is scheduled by arp_init at time 0, so
    // the sweeps are at 0, 5, 10, ... and not offset by one granularity.
    LoneHost h;
    h.fx.script(*h.a, {});
    REQUIRE(h.fx.run(sec(20.0)));
    IpArpV4* a = h.fx.arp_of(*h.a);
    REQUIRE(a);
    // Sweeps at 0, 5, 10, 15, 20.
    CHECK(a->counters().sweeps == 5);
}

TEST_CASE("an unanswered request is retried on the sweep boundaries and then given up",
          "[arp][timer][acceptance]") {
    // Acceptance test 30: a request at t = 0 (here the first packet arrives at t = 0.25, so the
    // entry's wait of 5 first reaches zero on the sweep at t = 5) is retried at t = 5, 10 and 15
    // (attempts 2, 3 and 4) and the entry plus its packets are destroyed on the sweep at t = 20.
    LoneHost h;
    h.fx.script(*h.a, {IpRequest{sec(0.25), ip("10.0.0.9"), 800}});
    REQUIRE(h.fx.run(sec(25.0)));
    CHECK(h.fx.net().errors().empty());

    IpArpV4* a = h.fx.arp_of(*h.a);
    REQUIRE(a);
    CHECK(a->counters().requests_sent == 4);  // the first request plus three retries
    CHECK(a->counters().entries_failed == 1);
    CHECK(a->cache().empty());

    const std::vector<double> want = {0.25, 5.0, 10.0, 15.0};
    CHECK(request_times(h.a->mac_hooks->sent) == want);
}

TEST_CASE("a request issued between two sweeps is retried on the very next boundary",
          "[arp][timer][acceptance]") {
    // Corrects acceptance test 30's note, which claimed that a request issued at t = 3 is first
    // retried at t = 10. The sweep subtracts the granularity and retries as soon as the result
    // is not positive, so the sweep at t = 5 already takes the wait of 5 down to 0 and sends the
    // retry. A pending entry is therefore retried on the first boundary after it was created,
    // whatever the fraction of a granularity it has actually waited.
    LoneHost h;
    h.fx.script(*h.a, {IpRequest{sec(3.0), ip("10.0.0.9"), 800}});
    REQUIRE(h.fx.run(sec(12.0)));
    const std::vector<double> want = {3.0, 5.0, 10.0};
    CHECK(request_times(h.a->mac_hooks->sent) == want);
}

TEST_CASE("a longer wait time than granularity needs several sweeps per retry", "[arp][timer]") {
    // Wait 10, granularity 2: the age falls 10 -> 8 -> 6 -> 4 -> 2 -> 0, so a retry goes out
    // every fifth sweep, i.e. every 10 seconds.
    CacheConfig p;
    p.response_wait_time = 10.0;
    p.timer_granularity = 2.0;
    p.request_retry_limit = 3;
    LoneHost h(p);
    h.fx.script(*h.a, {IpRequest{sec(0.5), ip("10.0.0.9"), 800}});
    REQUIRE(h.fx.run(sec(40.0)));
    IpArpV4* a = h.fx.arp_of(*h.a);
    REQUIRE(a);
    CHECK(a->counters().requests_sent == 3);
    CHECK(a->counters().entries_failed == 1);
    const std::vector<double> want = {0.5, 10.0, 20.0};
    CHECK(request_times(h.a->mac_hooks->sent) == want);
    CHECK(a->cache().empty());
}

TEST_CASE("the queued packets go with the entry when it is given up", "[arp][timer]") {
    CacheConfig p;
    p.maximum_queue_size = 4;
    LoneHost h(p);
    std::vector<IpRequest> s;
    for (int i = 0; i < 6; ++i)
        s.push_back(IpRequest{sec(0.25) + SimTime::from_ms(i), ip("10.0.0.9"), 800});
    h.fx.script(*h.a, s);
    REQUIRE(h.fx.run(sec(25.0)));
    IpArpV4* a = h.fx.arp_of(*h.a);
    REQUIRE(a);
    CHECK(a->counters().queued == 4);
    CHECK(a->counters().queue_drops == 2);
    CHECK(a->counters().entries_failed == 1);
    CHECK(a->cache().empty());
    // Only ARP requests ever reached the medium; the six IP packets were all destroyed.
    for (const auto& f : h.a->mac_hooks->sent) CHECK(f.format == kFmtArpV2);
    CHECK(h.a->ip_hooks->up.empty());
}

TEST_CASE("a resolved entry expires at the Age Timeout and resolution starts again",
          "[arp][timer][acceptance]") {
    // Acceptance test 31 with a short timeout so the run stays small: age 20, granularity 5, so
    // the entry created at t = 1 is removed on the sweep at t = 25 (ages 15, 10, 5, 0 at the
    // sweeps 10, 15, 20, 25) and the next packet has to resolve again.
    CacheConfig p;
    p.age_timeout = 20.0;
    Fixture fx;
    fx.set_sim_efficiency(false);
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    sa.arp_params = p;
    HostSpec sb = sa;
    sb.name = "B";
    sb.ip = ip("10.0.0.2");
    sb.mac = 2;
    Host& a = fx.add_host(sa);
    Host& b = fx.add_host(sb);
    fx.connect_all(us(20));
    fx.script(a, {IpRequest{sec(1.0), ip("10.0.0.2"), 800}, IpRequest{sec(30.5), ip("10.0.0.2"), 800}});
    fx.script(b, {});
    REQUIRE(fx.run(sec(40.0)));
    CHECK(fx.net().errors().empty());

    IpArpV4* aa = fx.arp_of(a);
    REQUIRE(aa);
    // Created at t = 1 with age 20, aged by the sweeps at 5, 10 and 15, removed at t = 20.
    CHECK(aa->counters().entries_expired == 1);
    CHECK(aa->counters().requests_sent == 2);  // one before the expiry, one after
    CHECK(aa->counters().resolutions == 2);
    const std::vector<double> want = {1.0, 30.5};
    CHECK(request_times(a.mac_hooks->sent) == want);
    // B's entry for A expired at t = 20 too, so the second request made it build a new one.
    IpArpV4* bb = fx.arp_of(b);
    REQUIRE(bb);
    CHECK(bb->counters().entries_expired == 1);
    CHECK(bb->counters().replies_sent == 2);
    REQUIRE(bb->cache().size() == 1);
    CHECK(bb->cache().at(0).ip_addr == ip("10.0.0.1"));
}

TEST_CASE("a request issued in the same instant as a sweep is retried at once", "[arp][timer]") {
    // Not a special rule but a consequence of two events sharing a timestamp: the pending entry
    // is created with a wait of 5 and the sweep of that same instant takes it straight to 0, so
    // a second request goes out immediately. Which of the two events runs first is fixed by the
    // kernel's total order (time, priority, source module, sequence), so the outcome is the same
    // in every run and for every partition count - but it is not the FIFO-by-scheduling order
    // the reference simulator uses, where the sweep would run first and only one request would
    // go out. Recorded as a deviation in the spec.
    LoneHost h;
    h.fx.script(*h.a, {IpRequest{sec(10.0), ip("10.0.0.9"), 800}});
    REQUIRE(h.fx.run(sec(12.0)));
    const std::vector<double> want = {10.0, 10.0};
    CHECK(request_times(h.a->mac_hooks->sent) == want);
    IpArpV4* a = h.fx.arp_of(*h.a);
    REQUIRE(a);
    REQUIRE(a->cache().size() == 1);
    CHECK(a->cache().at(0).num_attempts == 2);
}

TEST_CASE("with efficiency enabled no sweep is ever scheduled", "[arp][timer]") {
    Fixture fx;  // the sim attribute defaults to Enabled
    HostSpec sa;
    sa.name = "A";
    sa.ip = ip("10.0.0.1");
    sa.mac = 1;
    Host& a = fx.add_host(sa);
    fx.connect_all(us(20));
    fx.script(a, {});
    REQUIRE(fx.run(sec(100.0)));
    IpArpV4* aa = fx.arp_of(a);
    REQUIRE(aa);
    CHECK(aa->sim_efficiency());
    CHECK(aa->counters().sweeps == 0);
}
