// IEEE 802.3 clause 4.2.3.2.1: deference, and the two parts of the interframe gap.
//
// The gap is timed in two parts (clause 4.2.7.2 declares both lengths). A carrier that appears
// during `interFrameSpacingPart1` is deferred to, and the gap is timed again from the instant the
// medium next goes idle. A carrier that appears during `interFrameSpacingPart2`, the remainder, is
// NOT deferred to: the station finishes the gap and begins transmitting, and the collision that
// follows is handled by collision detection, the jam and the backoff. The last instant of Part 2
// is the instant the gap expires, so a carrier arriving at exactly that instant can never take the
// transmission away from the station.
//
// Part 1's length is not fixed by the standard - 4.2.7.2 allows 0 up to 2/3 of the gap - and our
// default is 0, so by default the whole gap is non-deferring. The tests below cover both ends of
// that range.
//
// Three levels of test, in this order:
//  1. the rule itself, against a synthetic carrier source, where every instant is exact;
//  2. the geometry that makes the rule matter - three stations on a line deferring to one frame;
//  3. the statistics of many forced collisions: the backoff window and the attempt distribution.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "netlab/ethernet/bus.hpp"
#include "netlab/ethernet/transceiver.hpp"
#include "test_helpers.hpp"

using namespace netlab;
using namespace netlab::ethernet;
using namespace netlab::ethernet::testing;

namespace {

using process::AttrValue;
using process::Binder;
using process::FsmDef;
using process::IntrptType;
using process::ObjId;
using process::Process;
using namespace process::kp;

// A synthetic source for the deference process's two input wires: it writes a 0/1 level to its
// own `carrier` and `frame waiting` statistics at instants given as attributes, and nothing else.
// Wired to the instats the deference process reads, it lets a test put a carrier edge at any
// instant inside the interframe gap - which no bus geometry can do, because on a line every
// station's gap ends exactly when the previously released station's carrier arrives (that is the
// identity test 2 relies on) - and lets it say whether the MAC has a frame in hand, which is what
// decides whether the end of the gap releases the station at all.
class WireDriver final : public Process {
public:
    static const FsmDef& table() {
        static const FsmDef def = [] {
            FsmDef d;
            d.model = "eth_test_wires";
            d.initial = "init";
            d.states = {{"init", true, "init", "", "register the two statistics, arm the schedule"},
                        {"run", false, "", "handle", "write the level at each scheduled instant"}};
            d.transitions = {{"init", "run", "default", "", "tr_0"}, {"run", "run", "", "", "tr_1"}};
            d.attributes = {
                {"t on", AttrValue{-1.0}, "s", "instant the carrier is asserted", {}},
                {"t off", AttrValue{-1.0}, "s", "instant it is deasserted", {}},
                {"t on again", AttrValue{-1.0}, "s", "instant it is asserted a second time", {}},
                {"t waiting", AttrValue{-1.0}, "s", "instant a frame starts waiting at the MAC", {}},
                {"t not waiting", AttrValue{-1.0}, "s", "instant it stops waiting", {}},
            };
            d.intrpts.begsim = true;
            d.doc = "Test wire source: writes a carrier and a frame-waiting level at chosen instants.";
            return d;
        }();
        return def;
    }
    const FsmDef& fsm() const override { return table(); }

    void bind(Binder& b) override {
        b.exec("init", &WireDriver::init_enter);
        b.exec("handle", &WireDriver::run_exit);
    }

private:
    void init_enter() {
        const ObjId self = op_id_self().value_or(process::kInvalidObjId);
        if (auto h = op_stat_reg("carrier", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) carrier_ = *h;
        if (auto h = op_stat_reg("frame waiting", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL)) waiting_ = *h;
        (void)op_stat_write(carrier_, 0.0);
        (void)op_stat_write(waiting_, 0.0);
        for (int code = 0; code < 5; ++code) {
            static const char* const names[] = {"t on", "t off", "t on again", "t waiting", "t not waiting"};
            double v = -1.0;
            (void)op_ima_obj_attr_get(self, names[code], v);
            if (v >= 0.0) (void)op_intrpt_schedule_self(SimTime::from_seconds(v), code);
        }
    }
    void run_exit() {
        const process::Interrupt& in = intrpt();
        if (in.type != IntrptType::Self) return;
        switch (in.code) {
            case 0:
            case 2: (void)op_stat_write(carrier_, 1.0); break;
            case 1: (void)op_stat_write(carrier_, 0.0); break;
            case 3: (void)op_stat_write(waiting_, 1.0); break;
            default: (void)op_stat_write(waiting_, 0.0); break;
        }
    }

    Stathandle carrier_{}, waiting_{};
};

// How the synthetic scenario drives the deference process's two wires. `t_waiting` is the instant
// a frame starts waiting at the (absent) MAC; -1 means the station never has anything to send,
// and then the end of an interframe gap releases nothing - which is the seven-state machine's
// central rule and is tested on its own below.
struct Drive {
    double t_on = -1.0;
    double t_off = -1.0;
    double t_on_again = -1.0;
    double t_waiting = -1.0;
    double t_not_waiting = -1.0;
    double run_s = 2e-3;
    std::int64_t part1_bits = static_cast<std::int64_t>(kIfsPart1Default);
};

// The deference process alone, driven by one synthetic wire source. Returns the samples of the
// process's own `deference` output statistic - the level the MAC reads.
std::vector<process::Sample> deference_series(const Drive& dr) {
    process::NetworkConfig cfg;
    cfg.seed = 1;
    process::Network net(cfg);
    (void)net.models().add<WireDriver>("eth_test_wires");
    (void)net.models().add<DeferProcess>("eth_defer_v2");
    const ObjId node = *net.add_node("n");
    process::ModuleAttrs drv_attrs;
    drv_attrs.process_model = "eth_test_wires";
    const ObjId drv = *net.add_module(node, "wires", process::ModuleKind::Processor, drv_attrs);
    net.set_attr(drv, "t on", AttrValue{dr.t_on});
    net.set_attr(drv, "t off", AttrValue{dr.t_off});
    net.set_attr(drv, "t on again", AttrValue{dr.t_on_again});
    net.set_attr(drv, "t waiting", AttrValue{dr.t_waiting});
    net.set_attr(drv, "t not waiting", AttrValue{dr.t_not_waiting});
    process::ModuleAttrs def_attrs;
    def_attrs.process_model = "eth_defer_v2";
    const ObjId def = *net.add_module(node, "defer", process::ModuleKind::Processor, def_attrs);
    net.set_attr(def, "data rate", AttrValue{kRate10M});
    net.set_attr(def, "interframe spacing part1", AttrValue{dr.part1_bits});
    (void)net.add_statwire(drv, def,
                           process::StatwireAttrs{"carrier", kDeferCarrierInstat, SimTime{},
                                                  process::IntrptMethod::Scheduled, {}});
    (void)net.add_statwire(drv, def,
                           process::StatwireAttrs{"frame waiting", kDeferFrameWaitingInstat, SimTime{},
                                                  process::IntrptMethod::Scheduled, {}});
    REQUIRE(net.run_until(SimTime::from_seconds(dr.run_s)).has_value());
    REQUIRE(net.errors().empty());
    const auto* s = net.local_stat(def, "deference");
    REQUIRE(s != nullptr);
    return std::vector<process::Sample>(s->begin(), s->end());
}

// The instant at which the deference level first falls back to 0 after having been raised, or
// `SimTime::max()` when it never does.
SimTime first_release(const std::vector<process::Sample>& s) {
    bool raised = false;
    for (const auto& sm : s) {
        if (sm.value > 0.0) raised = true;
        else if (raised) return sm.time;
    }
    return SimTime::max();
}

// `n` stations on one segment, tap i at `i * spacing` from the origin.
struct LineBus {
    Scenario s;
    BusNode bus;
    std::vector<CoaxStation> st;

    LineBus(int n, SimTime spacing, std::uint64_t seed = 1) : s(seed) {
        bus = s.build->add_bus("coax", n, kRate10M);
        for (int i = 0; i < n; ++i) {
            s.build->set_tap_offset(bus, i, SimTime::from_ps(static_cast<std::int64_t>(i) * spacing.ps()));
            st.push_back(add_test_coax_station(s, std::string("S") + std::to_string(i), bus, i));
        }
    }
};

std::vector<SimTime> starts_of(process::Network& net, ObjId tx) {
    std::vector<SimTime> out;
    for (const auto& sm : stat(net, tx, stat_name::kTxBusy))
        if (sm.value == 1.0) out.push_back(sm.time);
    return out;
}

const SimTime kGap = bit_time(kIfsSize, kRate10M);           // 9.6 us
const SimTime kMaxPart1 = bit_time(kIfsPart1Max, kRate10M);  // 6.4 us, the largest 802.3 allows
const SimTime kPs = SimTime::from_ps(1);

}  // namespace

// ---- level 1: the rule, with the carrier edge placed by hand ------------------------------------

TEST_CASE("the end of an interframe gap releases a station only if it has a frame waiting",
          "[bus][deference][802.3]") {
    // The rule the seven-state machine exists for, and the one the two-state machine it replaces
    // could not express. The deference process watches two wires: carrier sense, and the MAC's
    // `Frame Waiting`. One interframe gap after the medium goes idle it decides again, and it
    // lowers deference when a frame is waiting OR the medium is free - so a station holding a
    // frame is released even into a live carrier (IEEE 802.3 clause 4.2.3.2.1 a), the rule issue
    // E-V6 is about) and a station holding nothing is not released at all.
    const double idle = 1e-3;
    const SimTime due = SimTime::from_seconds(idle) + kGap;

    // A frame waiting from the start, a carrier from 0.5 ms to 1 ms and then back 8 us into the
    // gap: the station is released at the end of the gap with the carrier on.
    const auto waiting = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_on_again = idle + 8e-6,
                                           .t_waiting = 1e-6});
    CHECK(first_release(waiting) == due);

    // The same carrier with nothing waiting: the gap runs out, DEF_OFF finds the medium busy and
    // nothing of ours to send, and the station goes straight back to deferring without ever
    // publishing a 0. The level is a truthful statement about a busy medium either way.
    const auto nothing = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_on_again = idle + 8e-6});
    CHECK(first_release(nothing) == SimTime::max());
    for (const auto& sm : nothing) CHECK(sm.value == 1.0);

    // And with nothing waiting but a medium that really is free at the end of the gap, the
    // release happens anyway: "a frame is waiting OR the medium is free" is a disjunction.
    const auto nothing_but_free = deference_series({.t_on = 0.5e-3, .t_off = idle});
    CHECK(first_release(nothing_but_free) == due);
}

TEST_CASE("802.3 4.2.3.2.1: a carrier inside Part 1 of the interframe gap is deferred to",
          "[bus][deference][802.3]") {
    // Part 1 is zero by default (constants.hpp), so this case configures the largest value the
    // standard allows - 2/3 of the gap, 64 of the 96 bit times - and checks the rule there. The
    // medium goes idle at 1 ms, so the gap runs [1 ms, 1 ms + 9.6 us) and its Part 1 is the first
    // 6.4 us. A carrier reappearing anywhere in Part 1 must hold the station: the pending release
    // is dropped and the gap will be timed again when the medium next goes idle, which in this
    // scenario it never does. A frame waits throughout, so without the rule the station WOULD be
    // released - which is what makes this a test of the rule and not of the disjunction above.
    const double idle = 1e-3;
    const auto part1 = static_cast<std::int64_t>(kIfsPart1Max);
    for (double into_gap : {0.0, 1e-6, 6.4e-6 - 1e-12}) {
        const auto s = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_on_again = idle + into_gap,
                                         .t_waiting = 1e-6, .part1_bits = part1});
        INFO("carrier back " << into_gap * 1e6 << " us into the gap");
        CHECK(first_release(s) == SimTime::max());
    }

    // The boundary is exact to the picosecond, and one picosecond later is already Part 2.
    const SimTime due = SimTime::from_seconds(idle) + kGap;
    const auto just_before = deference_series({.t_on = 0.5e-3, .t_off = idle,
                                               .t_on_again = idle + (kMaxPart1 - kPs).seconds(),
                                               .t_waiting = 1e-6, .part1_bits = part1});
    CHECK(first_release(just_before) == SimTime::max());
    const auto just_after = deference_series({.t_on = 0.5e-3, .t_off = idle,
                                              .t_on_again = idle + kMaxPart1.seconds(),
                                              .t_waiting = 1e-6, .part1_bits = part1});
    CHECK(first_release(just_after) == due);
}

TEST_CASE("802.3 4.2.7.2: Part 1 is a parameter, it is 0 by default, and its range is checked",
          "[bus][deference][802.3]") {
    // With Part 1 at its default of zero the WHOLE gap is non-deferring, which is the
    // configuration the studied installation uses - it switches both of its statistic wires off
    // for the whole gap - and the one every other test here runs under. A carrier arriving one
    // picosecond after the medium went idle cannot stop the release.
    const double idle = 1e-3;
    const SimTime due = SimTime::from_seconds(idle) + kGap;
    for (double into_gap : {1e-12, 1e-6, 6.4e-6, 9.6e-6}) {
        const auto s = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_on_again = idle + into_gap,
                                         .t_waiting = 1e-6});
        INFO("carrier back " << into_gap * 1e6 << " us into the gap, Part 1 = 0");
        CHECK(first_release(s) == due);
    }
    CHECK(kIfsPart1Default == 0);
    CHECK(kIfsPart1Max == 64);

    // A value outside 802.3's range is refused rather than silently clamped. The check lives in
    // INIT, and INIT runs on the process's first interrupt rather than at t = 0 (the model has no
    // begin-simulation interrupt, exactly as the reference has none), so the scenario has to
    // deliver one before the check can fire at all.
    process::NetworkConfig cfg;
    process::Network net(cfg);
    (void)net.models().add<WireDriver>("eth_test_wires");
    (void)net.models().add<DeferProcess>("eth_defer_v2");
    const ObjId node = *net.add_node("n");
    process::ModuleAttrs drv_attrs;
    drv_attrs.process_model = "eth_test_wires";
    const ObjId drv = *net.add_module(node, "wires", process::ModuleKind::Processor, drv_attrs);
    net.set_attr(drv, "t on", AttrValue{1e-6});
    process::ModuleAttrs def_attrs;
    def_attrs.process_model = "eth_defer_v2";
    const ObjId def = *net.add_module(node, "defer", process::ModuleKind::Processor, def_attrs);
    net.set_attr(def, "interframe spacing part1", AttrValue{std::int64_t{65}});
    (void)net.add_statwire(drv, def,
                           process::StatwireAttrs{"carrier", kDeferCarrierInstat, SimTime{},
                                                  process::IntrptMethod::Scheduled, {}});
    (void)net.run_until(SimTime::from_seconds(1e-5));
    CHECK(net.sim_ended());
}

TEST_CASE("802.3 4.2.3.2.1: a carrier inside Part 2 of the interframe gap is NOT deferred to",
          "[bus][deference][802.3]") {
    // Part 2 is the last third of the gap, which begins exactly 64 bit times in. A carrier that
    // appears there - at the first instant of Part 2, in the middle of it, or at the very instant
    // the gap expires, which is the case issue E-V6 is about - cannot stop the release, and the
    // release lands at the end of the whole gap and nowhere else.
    const double idle = 1e-3;
    const SimTime due = SimTime::from_seconds(idle) + kGap;
    const auto part1 = static_cast<std::int64_t>(kIfsPart1Max);
    for (double into_gap : {6.4e-6, 8e-6, 9.6e-6}) {
        const auto s = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_on_again = idle + into_gap,
                                         .t_waiting = 1e-6, .part1_bits = part1});
        INFO("carrier back " << into_gap * 1e6 << " us into the gap");
        CHECK(first_release(s) == due);
    }
}

TEST_CASE("the deference level tells the truth again as soon as it is released into a carrier",
          "[bus][deference][802.3]") {
    // Carrier sense is a LEVEL in our medium - 1 while anything is audible at the tap - and not,
    // as in the reference, a count of the receptions overlapping there. So a station released
    // under Part 2 into a live carrier gets NO further rising edge for as long as that carrier
    // lasts, and a deference level left at 0 would still read "medium free" when this station's
    // BACKOFF expires later in the same busy period. 802.3 clause 4.2.3.2.1 requires it to defer
    // then. tr_3 is what makes it: DEF_OFF writes the 0 that releases the MAC and hands straight
    // back to DEF_ON, which writes 1 again at the same instant and starts a fresh interval. The
    // MAC has already been released by the 0 - one statistic interrupt earlier - so this cannot
    // take the transmission away from it.
    const double idle = 1e-3;
    const auto s = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_on_again = idle + 8e-6,
                                     .t_waiting = 1e-6});
    const SimTime due = SimTime::from_seconds(idle) + kGap;
    REQUIRE(s.size() == 4);
    // 0 as soon as a frame starts waiting on a free medium, 1 when the carrier arrives, 0 at the
    // end of the gap, and 1 again at once because the carrier is still there.
    CHECK(s[0].value == 0.0);
    CHECK(s[0].time == SimTime::from_seconds(1e-6));
    CHECK(s[1].value == 1.0);
    CHECK(s[1].time == SimTime::from_seconds(0.5e-3));
    CHECK(s[2].value == 0.0);
    CHECK(s[2].time == due);
    CHECK(s[3].value == 1.0);
    CHECK(s[3].time == due);

    // The control: when the medium really is idle at the end of the gap, the release is final.
    const auto idle_at_end = deference_series({.t_on = 0.5e-3, .t_off = idle, .t_waiting = 1e-6});
    REQUIRE(idle_at_end.size() == 3);
    CHECK(idle_at_end[2].value == 0.0);
    CHECK(idle_at_end[2].time == due);
}

// ---- level 2: the geometry that makes the rule matter -------------------------------------------

TEST_CASE("three stations on a line: both deferring stations transmit and collide",
          "[bus][deference][collision][802.3]") {
    // S0 (tap 0) transmits; S1 (tap 1) and S2 (tap 2) are handed a frame in the middle of that
    // transmission, so both find the medium busy and both defer. With d the tap-to-tap delay, F
    // the frame time and g the gap:
    //
    //   * the carrier leaves S1's tap at F + d and S2's at F + 2d, so S1 is released at F + d + g
    //     and S2 at F + 2d + g;
    //   * S1 transmits at its release and its carrier needs d to reach S2's tap, arriving at
    //     F + d + g + d = F + 2d + g - exactly when S2's gap expires.
    //
    // Every instant below is that arithmetic and nothing else. Before the 802.3 Part 2 rule S2
    // deferred a second time here and the pair never collided, which is the whole of issue E-V6.
    const SimTime d = SimTime::from_seconds(1.5e-7);
    const std::uint64_t payload = 8000;
    const SimTime frame = bit_time(payload + kMacHeaderSize, kRate10M);
    LineBus b(3, d);
    for (int i = 0; i < 3; ++i)
        set_injector(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if, payload, (i + 1) % 3, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(b.s.n(), b.st[0].mac_if, t0, 1);
    inject(b.s.n(), b.st[1].mac_if, t0 + SimTime::from_seconds(4e-4), 1);
    inject(b.s.n(), b.st[2].mac_if, t0 + SimTime::from_seconds(4e-4), 1);
    REQUIRE(b.s.n().run_until(SimTime::from_seconds(1.1)).has_value());
    REQUIRE(b.s.n().errors().empty());

    const SimTime end = t0 + frame;
    const auto s0 = starts_of(b.s.n(), b.st[0].tx);
    const auto s1 = starts_of(b.s.n(), b.st[1].tx);
    const auto s2 = starts_of(b.s.n(), b.st[2].tx);
    REQUIRE(s0.size() == 1);
    CHECK(s0[0] == t0);
    REQUIRE(s1.size() >= 1);
    REQUIRE(s2.size() >= 1);
    CHECK(s1[0] == end + d + kGap);
    CHECK(s2[0] == end + SimTime::from_ps(2 * d.ps()) + kGap);

    // Both deferring stations took part in the collision; the transmitter never did.
    CHECK(stat_sum(b.s.n(), b.st[0].mac, "Ethcoax.Collision Count") == 0.0);
    CHECK(stat_sum(b.s.n(), b.st[1].mac, "Ethcoax.Collision Count") >= 1.0);
    CHECK(stat_sum(b.s.n(), b.st[2].mac, "Ethcoax.Collision Count") >= 1.0);
    // And both frames still get through: a collision costs attempts, never a frame.
    CHECK(llc_of(b.s.n(), b.st[1].mac_if)->received().size() == 1);  // S0 -> S1
    CHECK(llc_of(b.s.n(), b.st[2].mac_if)->received().size() == 1);  // S1 -> S2
    CHECK(llc_of(b.s.n(), b.st[0].mac_if)->received().size() == 1);  // S2 -> S0
}

TEST_CASE("co-located taps: two stations deferring to the same frame start together and collide",
          "[bus][deference][collision][802.3]") {
    // The degenerate case of the same geometry: with d = 0 the two deferring stations are released
    // at the same instant, and each one's carrier is at the other's tap the moment it is emitted -
    // so under the old behaviour each suppressed the other and neither transmitted on time.
    const std::uint64_t payload = 8000;
    const SimTime frame = bit_time(payload + kMacHeaderSize, kRate10M);
    LineBus b(3, SimTime{});
    for (int i = 0; i < 3; ++i)
        set_injector(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if, payload, (i + 1) % 3, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(b.s.n(), b.st[0].mac_if, t0, 1);
    inject(b.s.n(), b.st[1].mac_if, t0 + SimTime::from_seconds(4e-4), 1);
    inject(b.s.n(), b.st[2].mac_if, t0 + SimTime::from_seconds(4e-4), 1);
    REQUIRE(b.s.n().run_until(SimTime::from_seconds(1.1)).has_value());
    REQUIRE(b.s.n().errors().empty());

    const auto s1 = starts_of(b.s.n(), b.st[1].tx);
    const auto s2 = starts_of(b.s.n(), b.st[2].tx);
    REQUIRE(s1.size() >= 1);
    REQUIRE(s2.size() >= 1);
    CHECK(s1[0] == t0 + frame + kGap);
    CHECK(s2[0] == s1[0]);
    CHECK(stat_sum(b.s.n(), b.st[1].mac, "Ethcoax.Collision Count") >= 1.0);
    CHECK(stat_sum(b.s.n(), b.st[2].mac, "Ethcoax.Collision Count") >= 1.0);
}

TEST_CASE("a station that starts transmitting into a tap already in collision detects it",
          "[bus][collision][802.3]") {
    // Four stations on a line, 1 us of cable apart, all with a frame in the middle of S0's
    // transmission. The three deferring stations are released 1 us apart and all three transmit,
    // because each one's gap expires exactly as the previous one's carrier arrives. The last of
    // them starts into a tap where TWO foreign carriers already overlap, so the tap's collision
    // level is already high and there is no edge left for it: 802.3 detects a collision while its
    // own transmission overlaps another signal, which it does from its first bit.
    const SimTime d = SimTime::from_seconds(1e-6);
    const std::uint64_t payload = 8000;
    LineBus b(4, d);
    for (int i = 0; i < 4; ++i)
        set_injector(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if, payload, (i + 1) % 4, kProtoIp);
    const SimTime t0 = SimTime::from_seconds(1.0);
    inject(b.s.n(), b.st[0].mac_if, t0, 1);
    for (int i = 1; i < 4; ++i) inject(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if, t0 + SimTime::from_seconds(4e-4), 1);
    REQUIRE(b.s.n().run_until(SimTime::from_seconds(1.2)).has_value());
    REQUIRE(b.s.n().errors().empty());
    for (int i = 1; i < 4; ++i) {
        INFO("station " << i);
        CHECK(stat_sum(b.s.n(), b.st[static_cast<std::size_t>(i)].mac, "Ethcoax.Collision Count") >= 1.0);
    }
    // No frame is lost to it: all four are delivered after the backoffs separate the stations.
    std::size_t delivered = 0;
    for (int i = 0; i < 4; ++i) delivered += llc_of(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if)->received().size();
    CHECK(delivered == 4);
}

// ---- level 3: many forced collisions, and what the attempts look like --------------------------

TEST_CASE("forced collisions: the attempt distribution matches the truncated binary backoff",
          "[bus][backoff][802.3]") {
    // Two stations whose generators fire at the same instants, 10 ms apart, so every period is one
    // forced collision between exactly two stations and nothing else. When two stations start
    // together they collide; each then waits `uniform{0 .. 2^k - 1}` slots after its k-th attempt
    // and they collide again exactly when they draw the same number. So the number of collision
    // samples one of them writes per frame is
    //
    //   1 + 1/2 + (1/2)(1/4) + (1/2)(1/4)(1/8) + ... = 1.6416,
    //
    // the probability that a frame takes exactly n attempts is 1/2 for n = 2, 3/8 for n = 3 and
    // so on, and the mean attempts per frame is 1 + 1.6416 = 2.6416. A model that never collided
    // would read 1.0; one whose window did not double would read a geometric distribution with
    // the wrong tail.
    const int periods = 400;
    const double interval = 0.01;
    LineBus b(2, SimTime::from_seconds(1.5e-7), 7);
    for (int i = 0; i < 2; ++i) {
        set_injector(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if, 8000, (i + 1) % 2, kProtoIp);
        for (int k = 0; k < periods; ++k)
            inject(b.s.n(), b.st[static_cast<std::size_t>(i)].mac_if,
                   SimTime::from_seconds(0.1 + k * interval), 1);
    }
    REQUIRE(b.s.n().run_until(SimTime::from_seconds(0.1 + periods * interval + 0.01)).has_value());
    REQUIRE(b.s.n().errors().empty());

    for (int i = 0; i < 2; ++i) {
        const auto& st = b.st[static_cast<std::size_t>(i)];
        const auto attempts = stat(b.s.n(), st.mac, "Ethcoax.Transmission Attempts");
        REQUIRE(attempts.size() >= static_cast<std::size_t>(periods - 1));
        double sum = 0;
        std::size_t two_or_more = 0, exactly_two = 0, over_eight = 0;
        for (const auto& sm : attempts) {
            sum += sm.value;
            if (sm.value >= 2.0) ++two_or_more;
            if (sm.value == 2.0) ++exactly_two;
            if (sm.value > 8.0) ++over_eight;
        }
        const double n = static_cast<double>(attempts.size());
        const double mean = sum / n;
        INFO("station " << i << ": " << n << " frames, mean attempts " << mean << ", "
                        << static_cast<double>(exactly_two) / n << " took exactly two");
        // Every frame collides at least once, so no frame can complete in one attempt.
        CHECK(two_or_more == attempts.size());
        // 1 + 1.6416 = 2.6416 expected; the band is three standard errors of a distribution whose
        // own standard deviation is about 1.1 over 400 frames, rounded up.
        CHECK(std::fabs(mean - 2.6416) < 0.25);
        // Half of the frames separate on the first retry: the two stations draw different numbers
        // out of {0, 1}. Binomial over 400 draws, so 3 sigma is 0.075.
        CHECK(std::fabs(static_cast<double>(exactly_two) / n - 0.5) < 0.08);
        // The window doubles, so the tail is thin: P(more than 8 attempts) is about 0.004.
        CHECK(static_cast<double>(over_eight) / n < 0.05);
        // And the collision samples per frame are the 1.6416 of the derivation above.
        const double collisions = stat_sum(b.s.n(), st.mac, "Ethcoax.Collision Count");
        CHECK(std::fabs(collisions / n - 1.6416) < 0.25);
        CHECK(std::fabs(collisions / n - (mean - 1.0)) < 1e-9);  // one collision per extra attempt
    }
}
