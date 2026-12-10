// The text scenario format: a scenario written and run without a line of C++, and every way of
// writing it wrong reported with the line it is on.
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "netlab/atm/scenario.hpp"

using namespace netlab;
using namespace netlab::atm;
using Catch::Matchers::WithinAbs;

namespace {

// One source, one switch, one sink. 2 cells a PDU, 500 PDUs a second, stopped before the end so
// everything has drained.
constexpr std::string_view kSimple = R"(
# A CBR connection across one switch.
seed 3
duration 1.2

switch sw ports=2 rate=155.52M buffer=2000 efci=1.0 epd0=1.1 epd1=1.1 ppd0=1.1 ppd1=1.1
host src rate=155.52M buffer=10000 epd0=1.1 epd1=1.1 ppd0=1.1 ppd1=1.1 efci=1.0
host dst rate=155.52M buffer=10000

link src:0 sw:0 delay=100us
link dst:0 sw:1 delay=100us

vc cbr1 host=src vpi=1 vci=40 category=cbr
xc sw in=0/1/40 out=1/2/140 category=cbr
term dst vpi=2 vci=140 category=cbr

source src vc=cbr1 interarrival=0.002 size=376 start=0 stop=1.005
sink dst
)";

std::unique_ptr<Scenario> ok(std::string_view text) {
    auto r = Scenario::parse(text);
    if (!r) {
        INFO("unexpected error: " << r.error().str());
        REQUIRE(r.has_value());
    }
    return std::move(*r);
}

ScenarioError bad(std::string_view text) {
    auto r = Scenario::parse(text);
    REQUIRE_FALSE(r.has_value());
    return r.error();
}

}  // namespace

TEST_CASE("a scenario written as text parses, runs and gives the numbers the C++ version gives") {
    clear_atm_setups();
    auto s = ok(kSimple);
    CHECK(s->seed() == 3);
    CHECK(s->partitions() == 1);
    CHECK(s->threads() == 1);
    CHECK_THAT(s->duration(), WithinAbs(1.2, 1e-12));
    CHECK(s->switch_names() == std::vector<std::string>{"sw"});
    CHECK(s->host_names() == std::vector<std::string>{"dst", "src"});

    CHECK(s->run() == 0);

    const AtmUniProcess* src = s->host_process("src");
    const AtmUniProcess* dst = s->host_process("dst");
    REQUIRE(src != nullptr);
    REQUIRE(dst != nullptr);
    // 47 octets of SDU -> 55 with the trailer -> 96 -> 2 cells, 503 PDUs at 2 ms from t = 0.
    CHECK(aal5_sizing(47).cells == 2);
    CHECK(src->sdus_sent() == 503);
    CHECK(src->cells_sent() == 1006);
    CHECK(dst->cells_received() == 1006);
    CHECK(dst->sdus_delivered() == 503);
    CHECK(dst->reassembly_errors() == 0);

    const AtmSwitchProcess* sw = s->switch_process("sw");
    REQUIRE(sw != nullptr);
    CHECK(sw->fabric().counters(0).cells_rcvd == 1006);
    CHECK(sw->fabric().counters(1).cells_sent == 1006);
    CHECK(sw->fabric().counters(0).cells_dropped == 0);
    CHECK(sw->fabric().counters(0).unknown_vc == 0);
    // The source stopped well before the end, so nothing is left anywhere.
    CHECK(sw->cells_in_flight() == 0);
    CHECK(sw->fabric().queues(1).used_cells() == 0);
    // The CBR class was offered every cell and lost none.
    CHECK(sw->fabric().clr().offered_count(ServiceCategory::Cbr) == 1006);
    CHECK(sw->fabric().clr().ratio(ServiceCategory::Cbr) == 0.0);

    // The sink saw every PDU.
    const process::ObjId sink = s->sink_module("dst");
    REQUIRE(sink != process::kInvalidObjId);
    const auto* rcvd = s->net().local_stat(sink, "Traffic Sink.Traffic Received (packets)");
    REQUIRE(rcvd != nullptr);
    CHECK(rcvd->size() == 503);
}

TEST_CASE("a scenario is identical under 1, 2 and 4 partitions and 1 and 4 threads") {
    // The same claim as the C++ determinism test, but made through the file format, because the
    // file is what a user will actually write.
    auto signature = [](std::uint32_t parts, std::uint32_t threads) {
        clear_atm_setups();
        std::string text(kSimple);
        text += std::format("\npartitions {}\nthreads {}\n", parts, threads);
        auto s = ok(text);
        CHECK(s->run() == 0);
        const AtmUniProcess* dst = s->host_process("dst");
        const AtmSwitchProcess* sw = s->switch_process("sw");
        std::string sig = std::format("{}/{}/{}", dst->sdus_delivered(), dst->cells_received(),
                                      dst->reassembly_errors());
        for (std::size_t p = 0; p < sw->fabric().port_count(); ++p) {
            const auto& c = sw->fabric().counters(static_cast<PortId>(p));
            sig += std::format(";{}/{}/{}/{}", c.cells_rcvd, c.cells_sent, c.cells_dropped, c.upc_discards);
        }
        if (const auto* d = s->net().local_stat(dst->module().objid(), std::string(stat::cell_delay))) {
            for (const process::Sample& v : *d) sig += std::format(";{}={:a}", v.time.ps(), v.value);
        }
        return sig;
    };
    const std::string want = signature(1, 1);
    REQUIRE(want.size() > 10000);
    // The claim is only worth something if the nodes really are spread over the partitions, so
    // check that they are rather than assuming it.
    {
        clear_atm_setups();
        std::string text(kSimple);
        text += "\npartitions 3\n";
        auto s = ok(text);
        std::set<kernel::PartitionId> parts;
        for (const std::string& n : {std::string("sw"), std::string("src"), std::string("dst")}) {
            parts.insert(s->partition_of(n));
        }
        CHECK(parts.size() == 3);
    }
    for (std::uint32_t parts : {1u, 2u, 4u}) {
        for (std::uint32_t threads : {1u, 4u}) {
            INFO("partitions " << parts << " threads " << threads);
            CHECK(signature(parts, threads) == want);
        }
    }
}

TEST_CASE("comments, continuations and blank lines are handled, and the line numbers survive them") {
    clear_atm_setups();
    constexpr std::string_view text = R"(# a comment

switch sw \
    ports=2 \
    rate=155.52M     # a trailing comment after a continuation

host h          # another

link h:0 sw:0 delay=1ms
)";
    auto s = ok(text);
    CHECK(s->switch_names() == std::vector<std::string>{"sw"});
    CHECK(s->host_names() == std::vector<std::string>{"h"});

    // The same file with an error on the continued directive reports the line it began on.
    constexpr std::string_view broken = R"(# a comment

switch sw \
    ports=2 \
    rat=155.52M
)";
    const ScenarioError e = bad(broken);
    CHECK(e.line == 3);
    CHECK(e.message == "unknown key \"rat\"");
    CHECK(e.str() == "line 3: unknown key \"rat\"");
}

TEST_CASE("every way of writing a scenario wrong is reported, with its line") {
    clear_atm_setups();
    struct Case {
        std::string_view text;
        int line;
        std::string_view message;
    };
    // Each case is one line of prelude plus the offending line, so the expected line number is
    // part of what is checked rather than always 1.
    const Case cases[] = {
        {"switch sw ports=2\nhost h\nwobble h\n", 3, "unknown directive \"wobble\""},
        {"switch sw\n", 1, "\"switch\" requires ports="},
        {"switch sw ports=0\n", 1, "a switch needs at least one port"},
        {"switch sw ports=two\n", 1, "ports=\"two\" is not a non-negative number"},
        {"switch sw ports=2 rate=fast\n", 1, "rate=\"fast\" is not a rate in bits/s"},
        {"switch sw ports=2 scheme=fifo\n", 1, "scheme=\"fifo\" is not rr or wrr"},
        {"switch sw ports=2\nswitch sw ports=2\n", 2, "\"sw\" is already the name of a node"},
        {"host h\nswitch h ports=1\n", 2, "\"h\" is already the name of a node"},
        {"switch\n", 1, "\"switch\" needs a name"},
        {"host h extra\n", 1, "\"extra\" is not a key=value"},
        {"host h rate=1M rate=2M\n", 1, "key \"rate\" given twice"},
        {"host h strict_mapping=maybe\n", 1, "strict_mapping=\"maybe\" is not yes or no"},
        {"link a:0 b:0\n", 1, "no switch or host called \"a\""},
        {"host h\nlink h sw:0\n", 2, "\"h\" is not NAME:PORT"},
        {"switch sw ports=2\nhost h\nlink h:1 sw:0\n", 3, "host \"h\" has only port 0"},
        {"switch sw ports=2\nhost h\nlink h:0 sw:5\n", 3, "switch \"sw\" has no port 5"},
        {"host h\nlink h:0\n", 2, "\"link\" needs two endpoints"},
        {"vc v host=h vpi=1 vci=40\n", 1, "no host called \"h\""},
        {"host h\nvc v host=h vci=40\n", 2, "\"vc\" requires vpi="},
        {"host h\nvc v host=h vpi=1 vci=40 category=magic\n", 2,
         "category=\"magic\" is not a service category"},
        {"host h\nvc v host=h vpi=1 vci=40 pcr=lots\n", 2, "pcr=\"lots\" is not a rate in cells/s"},
        {"host h\nvc v host=h vpi=1 vci=40 next_hop=300.1.1.1\n", 2,
         "next_hop=\"300.1.1.1\" is not an IPv4 address"},
        {"host h\nvc v host=h vpi=1 vci=40\nvc v host=h vpi=1 vci=41\n", 3,
         "\"v\" is already the name of a vc"},
        {"host h\nvc v host=h vpi=1 vci=40\nvc w host=h vpi=1 vci=40\n", 3,
         "the connection could not be added (a duplicate, or a bad VPI/VCI)"},
        {"host h\nvc v host=h vpi=300 vci=40\n", 2,
         "the connection could not be added (a duplicate, or a bad VPI/VCI)"},
        {"xc sw in=0/1/40 out=1/2/140\n", 1, "no switch called \"sw\""},
        {"switch sw ports=2\nxc sw in=0/1 out=1/2/140\n", 2, "in=\"0/1\" is not PORT/VPI/VCI"},
        {"switch sw ports=2\nxc sw in=0/1/40 out=9/2/140\n", 2, "switch \"sw\" has 2 ports"},
        {"switch sw ports=2\nxc sw out=1/2/140\n", 2, "\"xc\" requires in="},
        {"term h vpi=1 vci=40\n", 1, "no host called \"h\""},
        {"host h\nsource h vc=v interarrival=0.1 size=100\n", 2, "no vc called \"v\""},
        {"host h\nhost g\nvc v host=g vpi=1 vci=40\nsource h vc=v interarrival=0.1 size=100\n", 4,
         "vc \"v\" belongs to host \"g\""},
        {"host h\nvc v host=h vpi=1 vci=40\nsource h vc=v interarrival=0 size=100\n", 3,
         "interarrival=\"0\" is not a positive time"},
        {"host h\nvc v host=h vpi=1 vci=40\nsource h vc=v interarrival=0.1 size=0\n", 3,
         "size must be at least one bit"},
        {"sink h\n", 1, "no host called \"h\""},
        {"host h\nsink h\nsink h\n", 3, "host \"h\" already has a sink"},
        {"seed\n", 1, "\"seed\" takes exactly one value"},
        {"seed 1 2\n", 1, "\"seed\" takes exactly one value"},
        {"partitions 0\n", 1, "partitions must be at least 1"},
        {"threads 0\n", 1, "threads must be at least 1"},
        {"duration 0\n", 1, "duration must be positive"},
        {"duration soon\n", 1, "\"soon\" is not a number"},
        {"link a:0 b:0 delay=soon\n", 1, "no switch or host called \"a\""},
        {"host h\nswitch sw ports=2\nlink h:0 sw:0 delay=5fortnights\n", 3,
         "delay=\"5fortnights\" is not a time"},
        // A negative or non-finite value never reaches a narrowing cast or SimTime, because
        // every one of those would be undefined behaviour rather than a wrong answer.
        {"switch sw ports=2 buffer=-5\n", 1, "buffer=\"-5\" is not a number of cells"},
        {"switch sw ports=2 rate=-1M\n", 1, "rate=\"-1M\" is not a rate in bits/s"},
        {"switch sw ports=2 rate=inf\n", 1, "rate=\"inf\" is not a rate in bits/s"},
        {"switch sw ports=2 rate=nan\n", 1, "rate=\"nan\" is not a rate in bits/s"},
        {"switch sw ports=-1\n", 1, "ports=\"-1\" is not a non-negative number"},
        {"host h\nvc v host=h vpi=1 vci=40 weight=-2\n", 2, "weight=\"-2\" is not a number"},
        {"host h\nvc v host=h vpi=1 vci=40 cdvt=-0.5\n", 2, "cdvt=\"-0.5\" is not a time in seconds"},
        {"host h\nswitch sw ports=2\nlink h:0 sw:0 delay=-1ms\n", 3, "delay=\"-1ms\" is not a time"},
        {"duration inf\n", 1, "\"inf\" is not a number"},
        {"seed -1\n", 1, "seed must not be negative"},
        {"host h\nvc v host=h vpi=1 vci=40\nsource h vc=v interarrival=inf size=100\n", 3,
         "interarrival=\"inf\" is not a positive time"},
    };
    for (const Case& c : cases) {
        clear_atm_setups();
        INFO("scenario:\n" << c.text);
        const ScenarioError e = bad(c.text);
        CHECK(e.line == c.line);
        CHECK(e.message == c.message);
    }
}

TEST_CASE("times and rates accept the suffixes the format documents") {
    clear_atm_setups();
    constexpr std::string_view text = R"(
switch a ports=2 rate=155.52M vc_lookup=6us vp_lookup=2000ns
switch b ports=2 rate=622080k
switch c ports=2 rate=44736000
host h rate=1.5G reassembly_timeout=600s
link h:0 a:0 delay=1ms
link a:1 b:0 delay=500us
link b:1 c:0 delay=1000000ps
)";
    auto s = ok(text);
    const AtmSwitchProcess* a = s->switch_process("a");
    const AtmSwitchProcess* b = s->switch_process("b");
    const AtmSwitchProcess* c = s->switch_process("c");
    REQUIRE(a != nullptr);
    // The run has to start before the processes exist, so check the rates through the cell time.
    CHECK(s->run() == 0);
    CHECK_THAT(a->fabric().cell_transmit_time(0).seconds(), WithinAbs(424.0 / 155.52e6, 1e-12));
    CHECK_THAT(b->fabric().cell_transmit_time(0).seconds(), WithinAbs(424.0 / 622.08e6, 1e-12));
    CHECK_THAT(c->fabric().cell_transmit_time(0).seconds(), WithinAbs(424.0 / 44.736e6, 1e-12));
    // The VC lookup is the dearer of the two, as the reference has it.
    CHECK(a->fabric().lookup_delay(0, 1, 40) == SimTime::from_us(6));
}

TEST_CASE("a scenario file that cannot be read is reported without a line number") {
    auto r = Scenario::load("/nonexistent/atm/scenario/file.atm");
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().line == 0);
    CHECK(r.error().message.starts_with("cannot open "));
    CHECK(r.error().str() == r.error().message);
}

TEST_CASE("a two-class scenario in text form shows UBR giving up the slack to CBR") {
    clear_atm_setups();
    // The same operating point as the C++ test, written as a file: a 4 Mbit/s egress port with a
    // 1000 cell/s CBR flow and a 16000 cell/s UBR flow.
    constexpr std::string_view text = R"(
duration 1.0
switch sw ports=3 rate=4M buffer=2000 efci=1.0 epd0=1.1 epd1=1.1 ppd0=1.1 ppd1=1.1
host c rate=155.52M buffer=10000 epd0=1.1 epd1=1.1 ppd0=1.1 ppd1=1.1 efci=1.0
host u rate=155.52M buffer=10000 epd0=1.1 epd1=1.1 ppd0=1.1 ppd1=1.1 efci=1.0
host d rate=155.52M buffer=10000
link c:0 sw:0 delay=100us
link u:0 sw:1 delay=100us
link d:0 sw:2 delay=100us
vc vcbr host=c vpi=1 vci=40 category=cbr
vc vubr host=u vpi=2 vci=50 category=ubr
xc sw in=0/1/40 out=2/3/140 category=cbr
xc sw in=1/2/50 out=2/4/150 category=ubr
term d vpi=3 vci=140 category=cbr
term d vpi=4 vci=150 category=ubr
source c vc=vcbr interarrival=0.002 size=376 start=0 stop=0.9
source u vc=vubr interarrival=0.0005 size=3000 start=0 stop=0.9
sink d
)";
    auto s = ok(text);
    CHECK(s->run() == 0);
    const AtmSwitchProcess* sw = s->switch_process("sw");
    REQUIRE(sw != nullptr);
    CHECK(sw->fabric().counters(2).cells_dropped > 0);
    CHECK(sw->fabric().clr().ratio(ServiceCategory::Cbr) == 0.0);
    CHECK(sw->fabric().clr().ratio(ServiceCategory::Ubr) > 0.3);

    // Every cell that arrived was forwarded, dropped or is still queued. A cell the egress port
    // is in the middle of clocking out is already counted in cells_sent, which is why it does
    // not appear a second time here - and the port really is mid-cell at the end of this run.
    CHECK(sw->cells_in_flight() == 1);
    const std::uint64_t in =
        sw->fabric().counters(0).cells_rcvd + sw->fabric().counters(1).cells_rcvd;
    const auto& egress = sw->fabric().counters(2);
    CHECK(in == egress.cells_sent + egress.cells_dropped + sw->fabric().queues(2).used_cells());
}
