// Kernel integration: streams (scheduled/delayed/quiet/forced), access interrupts, statistic
// wires with triggers, self/remote/process/procedure interrupts, ICIs, regular/begsim/endsim/
// fail/recover, priorities, op_sim_end, FSM errors through the module, partitions.
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "testnet.hpp"

using namespace netlab;
using namespace netlab::process;
using namespace netlab::process::kp;
using namespace netlab::process::testing;

TEST_CASE("op_pk_send honours the stream delay; delayed adds; quiet deposits without interrupt") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto a = add_scripted(net, "a");
    add_scripted(net, "b", &log);
    const ObjId am = add_proc(net, "n", "a", "a");
    const ObjId bm = add_proc(net, "n", "b", "b");
    REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = ms(1)}));
    packet::PacketId p1 = 0, p2 = 0, pq = 0;
    bool sent_ok = true;
    a->on_init = [&](Process&) {
        auto k1 = op_pk_create(100);
        auto k2 = op_pk_create(200);
        auto kq = op_pk_create(300);
        p1 = k1->id();
        p2 = k2->id();
        pq = kq->id();
        sent_ok &= op_pk_send(std::move(*k1), 0).has_value();
        sent_ok &= op_pk_send_delayed(std::move(*k2), 0, ms(2)).has_value();
        sent_ok &= op_pk_send_quiet(std::move(*kq), 0).has_value();
        sent_ok &= !op_pk_send(*op_pk_create(1), 7).has_value();  // no such stream
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(sent_ok);
    CHECK(net.errors().empty());
    REQUIRE(log.size() == 2);
    CHECK(log[0].time == ms(1));
    CHECK(log[0].type == IntrptType::Stream);
    CHECK(log[0].strm == 0);
    CHECK(log[0].source == am);
    CHECK(log[0].pk == p1);
    CHECK(log[0].pk_bits == 100);
    // at 3 ms the interrupt for p2 arrives but op_pk_get pops the oldest packet: the quiet one
    CHECK(log[1].time == ms(3));
    CHECK(log[1].pk == pq);
    REQUIRE(net.module(bm)->in_streams().size() == 1);
    REQUIRE(net.module(bm)->in_streams()[0].queue.size() == 1);
    CHECK(net.module(bm)->in_streams()[0].queue.front().id() == p2);
}

TEST_CASE("forced sends invoke the destination at once, nested inside the sender's executive") {
    Network net({.seed = 1});
    std::vector<std::string> order;
    std::vector<Event> log;
    auto a = add_scripted(net, "a");
    auto b = add_scripted(net, "b", &log);
    const ObjId am = add_proc(net, "n", "a", "a");
    const ObjId bm = add_proc(net, "n", "b", "b");
    const ObjId cm = add_proc(net, "n", "c", "b");
    REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = ms(5)}));
    REQUIRE(net.add_stream(am, cm, StreamAttrs{.src_index = 1, .dest_index = 0, .delay = ms(5), .method = IntrptMethod::Forced}));
    // Act after every module's begsim: a nested delivery into a module that has not been
    // invoked yet would be consumed by its init state (as in OPNET).
    a->on_init = [&](Process&) { REQUIRE(op_intrpt_schedule_self(ms(100), 0)); };
    a->on_intrpt = [&](Process&, const Interrupt&) {
        order.push_back("a:before");
        (void)op_pk_send_forced(*op_pk_create(10), 0);  // explicit forced: delay ignored
        order.push_back("a:between");
        (void)op_pk_send(*op_pk_create(20), 1);  // stream attribute says forced
        order.push_back("a:after");
    };
    b->on_intrpt = [&](Process& p, const Interrupt&) { order.push_back(p.module().hname() + ":got"); };
    REQUIRE(net.run_until(sec(1)));
    CHECK(order == std::vector<std::string>{"a:before", "n.b:got", "a:between", "n.c:got", "a:after"});
    REQUIRE(log.size() == 2);
    CHECK(log[0].time == ms(100));
    CHECK(log[1].time == ms(100));
    CHECK(log[0].pk_bits == 10);
    CHECK(log[1].pk_bits == 20);
}

TEST_CASE("access interrupts pull packets out of a passive FIFO (pc_fifo) in order") {
    Network net({.seed = 3});
    models::register_std_models(net.models());
    std::vector<Event> log;
    auto src = add_scripted(net, "src");
    auto con = add_scripted(net, "con", &log);
    con->take_packets = false;
    const ObjId sm = add_proc(net, "n", "src", "src");
    const ObjId qm = add_proc(net, "n", "q", "pc_fifo", 0, ModuleKind::Queue);
    const ObjId cm = add_proc(net, "n", "con", "con");
    REQUIRE(net.add_stream(sm, qm, StreamAttrs{.src_index = 0, .dest_index = 0}));
    REQUIRE(net.add_stream(qm, cm, StreamAttrs{.src_index = 0, .dest_index = 0}));
    std::vector<std::uint64_t> sizes, got;
    bool empty_after = false, get_failed = false;
    src->on_init = [&](Process&) {
        for (std::uint64_t b : {10u, 20u, 30u}) {
            sizes.push_back(b);
            (void)op_pk_send(*op_pk_create(b), 0);
        }
    };
    con->on_init = [&](Process&) { (void)op_intrpt_schedule_self(sec(1), 0); };
    con->on_intrpt = [&](Process&, const Interrupt&) {
        for (int i = 0; i < 4; ++i) {
            REQUIRE(op_strm_access(0));
            auto pk = op_pk_get(0);
            if (pk) {
                got.push_back(pk->size_bits());
                (void)op_pk_destroy(*pk);
            } else {
                get_failed = pk.error() == KpError::EmptyStream;
            }
        }
        empty_after = op_strm_empty(0).value_or(false);
    };
    REQUIRE(net.run_until(sec(2)));
    CHECK(net.errors().empty());
    // pc_fifo has no begsim interrupt (the real model leaves it at its disabled default), so its
    // first invocation is spent entering the unforced initial state BRANCH: that arrival is not
    // processed and its packet waits in the input stream, which is OPNET's behaviour too.
    CHECK(got == std::vector<std::uint64_t>{10, 20});
    CHECK(get_failed);
    CHECK(empty_after);
    CHECK(net.module(qm)->subqueues()[0].empty());
    CHECK_FALSE(net.module(qm)->strm_empty(0).value_or(true));  // the third packet never got in
    CHECK(sizes.size() == 3);
    CHECK(net.module(qm)->subqueues()[0].stat(QStat::PkRemoved, {}) == 2.0);
}

namespace {
// Source module writes a value sequence to statistic "Test.Level" inside its init executive.
std::vector<double> run_statwire(StatwireTriggers trig, SimTime delay, IntrptMethod method, bool disable_at_dest,
                                 std::vector<SimTime>* times = nullptr, double* last_read = nullptr) {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto s = add_scripted(net, "s");
    auto d = add_scripted(net, "d", &log);
    const ObjId sm = add_proc(net, "n", "s", "s");
    const ObjId dm = add_proc(net, "n", "d", "d");
    StatwireAttrs w;
    w.src_stat = "Test.Level";
    w.dest_index = 2;
    w.delay = delay;
    w.method = method;
    w.triggers = trig;
    REQUIRE(net.add_statwire(sm, dm, w));
    Stathandle h;
    s->on_init = [&](Process&) {
        h = *op_stat_reg("Test.Level", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        REQUIRE(op_intrpt_schedule_self(ms(100), 0));  // write after every begsim has run
    };
    s->on_intrpt = [&](Process&, const Interrupt&) {
        for (double v : {1.0, 1.0, 0.0, -1.0, 0.0, 5.0, 2.0}) REQUIRE(op_stat_write(h, v));
    };
    d->on_init = [&](Process&) {
        if (disable_at_dest) REQUIRE(op_intrpt_disable(OPC_INTRPT_STAT, 2));
    };
    d->on_intrpt = [&](Process&, const Interrupt& in) {
        if (last_read && in.type == IntrptType::Stat) *last_read = op_stat_local_read(2).value_or(-999);
    };
    REQUIRE(net.run_until(sec(1)));
    REQUIRE(net.errors().empty());
    std::vector<double> vals;
    for (const auto& e : log) {
        REQUIRE(e.type == IntrptType::Stat);
        REQUIRE(e.stat == 2);
        REQUIRE(e.source == sm);
        vals.push_back(e.stat_value);
        if (times) times->push_back(e.time);
    }
    return vals;
}
}  // namespace

TEST_CASE("statistic wires evaluate triggers against the previous value (initially 0)") {
    StatwireTriggers t;  // rising + falling (defaults)
    std::vector<SimTime> times;
    double last = 0;
    CHECK(run_statwire(t, ms(1), IntrptMethod::Scheduled, false, &times, &last) ==
          std::vector<double>{1.0, 0.0, -1.0, 0.0, 5.0, 2.0});
    for (SimTime tm : times) CHECK(tm == ms(101));
    CHECK(last == 2.0);

    StatwireTriggers rep{.rising = false, .falling = false, .repeated = true};
    CHECK(run_statwire(rep, {}, IntrptMethod::Scheduled, false) == std::vector<double>{1.0});

    StatwireTriggers zero{.rising = false, .falling = false, .zero_crossing = true};
    CHECK(run_statwire(zero, {}, IntrptMethod::Scheduled, false) == std::vector<double>{0.0, 0.0});

    StatwireTriggers high{.rising = false, .falling = false, .high = 3.0};
    CHECK(run_statwire(high, {}, IntrptMethod::Forced, false) == std::vector<double>{5.0});

    StatwireTriggers low{.rising = false, .falling = false, .low = 3.0};
    CHECK(run_statwire(low, {}, IntrptMethod::Forced, false) == std::vector<double>{2.0});

    // The threshold is crossed when the new value *reaches* it: the Ethernet MAC reads a boolean
    // collision statistic through a wire whose high threshold trigger is 1.0, and the only
    // transition there is 0 -> 1, so the boundary has to count (sequence 0,1,1,0,-1,0,5,2).
    StatwireTriggers bool_high{.rising = false, .falling = false, .high = 1.0};
    CHECK(run_statwire(bool_high, {}, IntrptMethod::Forced, false) == std::vector<double>{1.0, 5.0});
    StatwireTriggers bool_low{.rising = false, .falling = false, .low = 0.0};
    CHECK(run_statwire(bool_low, {}, IntrptMethod::Forced, false) == std::vector<double>{0.0});

    StatwireTriggers none{.rising = false, .falling = false};
    CHECK(run_statwire(none, {}, IntrptMethod::Scheduled, false).empty());

    // op_intrpt_disable(OPC_INTRPT_STAT, index) drops the deliveries
    CHECK(run_statwire(t, {}, IntrptMethod::Scheduled, true).empty());
}

TEST_CASE("op_stat_local_read is OPC_DBL_INVALID before any delivery") {
    Network net({.seed = 1});
    auto s = add_scripted(net, "s");
    auto d = add_scripted(net, "d");
    const ObjId sm = add_proc(net, "n", "s", "s");
    const ObjId dm = add_proc(net, "n", "d", "d");
    REQUIRE(net.add_statwire(sm, dm, StatwireAttrs{.src_stat = "X.Y", .dest_index = 0}));
    double v0 = 0;
    bool bad_index = false;
    d->on_init = [&](Process&) {
        v0 = op_stat_local_read(0).value_or(1.0);
        bad_index = !op_stat_local_read(5).has_value();
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(v0 == OPC_DBL_INVALID);
    CHECK(bad_index);
}

TEST_CASE("self interrupts carry codes; cancellation; past times are refused") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto a = add_scripted(net, "a", &log);
    add_proc(net, "n", "a", "a");
    bool pending_before = false, pending_after = true, cancel_twice_fails = false, past_refused = false, cur_ok = false;
    Evhandle keep;
    a->on_init = [&](Process&) {
        keep = *op_intrpt_schedule_self(sec(1), 7);
        auto h2 = *op_intrpt_schedule_self(sec(2), 8);
        pending_before = op_ev_pending(h2).value_or(false) && op_ev_valid(h2) && op_ev_code(h2) == 8 &&
                         op_ev_time(h2) == sec(2) && op_ev_type(h2) == IntrptType::Self;
        REQUIRE(op_ev_cancel(h2));
        pending_after = op_ev_pending(h2).value_or(true);
        cancel_twice_fails = !op_ev_cancel(h2).has_value();
        REQUIRE(op_ev_cancel_if_pending(h2));  // no-op on a cancelled handle
        past_refused = !op_intrpt_schedule_self(SimTime::from_ps(-1), 0).has_value();
    };
    a->on_intrpt = [&](Process&, const Interrupt&) {
        auto c = op_ev_current();
        cur_ok = c && op_ev_equal(*c, keep) && !op_ev_pending(*c).value_or(true);
    };
    REQUIRE(net.run_until(sec(3)));
    REQUIRE(log.size() == 1);
    CHECK(log[0].type == IntrptType::Self);
    CHECK(log[0].code == 7);
    CHECK(log[0].time == sec(1));
    CHECK(pending_before);
    CHECK(!pending_after);
    CHECK(cancel_twice_fails);
    CHECK(past_refused);
    CHECK(cur_ok);
    REQUIRE(net.errors().size() == 1);  // the past-time attempt is reported
    CHECK(net.errors()[0].kind == RunError::Kind::Kp);
}

TEST_CASE("remote interrupts carry the installed ICI and the source; forced remote is nested") {
    Network net({.seed = 1});
    REQUIRE(net.formats().add(packet::FormatDef{"cmd", {packet::FieldDef::int_("code", 32), packet::FieldDef::real("value")}}));
    std::vector<Event> log;
    std::vector<std::string> order;
    auto a = add_scripted(net, "a");
    auto b = add_scripted(net, "b", &log);
    const ObjId am = add_proc(net, "n", "a", "a");
    const ObjId bm = add_proc(net, "n", "b", "b");
    bool state_seen = false;
    int marker = 17;
    a->on_init = [&](Process&) {
        auto ici = *op_ici_create("cmd");
        REQUIRE(op_ici_attr_set_int32(ici, "code", 3));
        REQUIRE(op_ici_attr_set_dbl(ici, "value", 2.5));
        REQUIRE(op_ici_install(ici));
        REQUIRE(op_ev_state_install(&marker));
        REQUIRE(op_intrpt_schedule_remote(sec(0.5), 42, bm));
        REQUIRE(op_ici_install(std::nullopt));
        REQUIRE(op_ev_state_install(nullptr));
        REQUIRE(op_intrpt_schedule_remote(sec(0.7), 44, bm));  // no ICI any more
        REQUIRE(op_intrpt_schedule_self(sec(0.1), 0));          // after every begsim has run
    };
    a->on_intrpt = [&](Process&, const Interrupt&) {
        order.push_back("a:before");
        REQUIRE(op_intrpt_force_remote(43, bm));
        order.push_back("a:after");
    };
    b->on_intrpt = [&](Process&, const Interrupt& in) {
        order.push_back("b:" + std::to_string(in.code));
        if (in.code == 42) state_seen = op_intrpt_state_ptr_get().value_or(nullptr) == &marker;
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(order == std::vector<std::string>{"a:before", "b:43", "a:after", "b:42", "b:44"});
    REQUIRE(log.size() == 3);
    CHECK(log[0].type == IntrptType::Remote);
    CHECK(log[0].code == 43);
    CHECK(log[0].source == am);
    CHECK(log[0].time == sec(0.1));
    CHECK(log[1].code == 42);
    CHECK(log[1].had_ici);
    CHECK(log[1].ici_value == 2.5);
    CHECK(log[1].time == sec(0.5));
    CHECK(!log[2].had_ici);
    CHECK(state_seen);
}

TEST_CASE("a forced remote interrupt's receiver answers in the caller's own ICI") {
    // The synchronous request/status idiom: the caller installs an ICI, the receiver writes its
    // answer into that very ICI through op_intrpt_ici_mut, and the caller reads it back as soon
    // as op_intrpt_force_remote returns. A scheduled interrupt's ICI is only a snapshot, so
    // op_intrpt_ici_mut refuses it.
    Network net({.seed = 1});
    REQUIRE(net.formats().add(
        packet::FormatDef{"cmd", {packet::FieldDef::int_("code", 32), packet::FieldDef::real("value")}}));
    auto a = add_scripted(net, "a");
    auto b = add_scripted(net, "b");
    const ObjId bm = add_proc(net, "n", "b", "b");
    (void)add_proc(net, "n", "a", "a");

    std::int32_t answer_seen = -1;
    bool live_before_call = false, scheduled_refused = false, no_ici_refused = false;
    a->on_init = [&](Process&) {
        auto ici = *op_ici_create("cmd");
        REQUIRE(op_ici_attr_set_int32(ici, "code", 7));
        REQUIRE(op_ici_install(ici));
        // Outside a delivery there is no installer, so the mutable form is not available.
        live_before_call = op_intrpt_ici_mut().has_value();
        REQUIRE(op_intrpt_force_remote(1, bm));
        // The answer is in the module's installed ICI, which is the object the receiver wrote.
        const auto& installed = op_kp_module()->installed_ici();
        REQUIRE(installed.has_value());
        answer_seen = op_ici_attr_get_int32(*installed, "code").value_or(-1);
        // The ICI the caller still holds is a separate copy-on-write handle, so it kept its
        // own value: the answer travels through the installed slot, not through this handle.
        CHECK(op_ici_attr_get_int32(ici, "code").value_or(-1) == 7);
        REQUIRE(op_intrpt_schedule_remote(sec(0.5), 2, bm));
        REQUIRE(op_ici_install(std::nullopt));
        REQUIRE(op_intrpt_force_remote(3, bm));  // nothing installed any more
    };
    b->on_intrpt = [&](Process&, const Interrupt& in) {
        auto live = op_intrpt_ici_mut();
        if (in.code == 1) {
            REQUIRE(live);
            CHECK(op_ici_attr_get_int32(**live, "code").value_or(-1) == 7);
            REQUIRE(op_ici_attr_set_int32(**live, "code", 99));
        } else if (in.code == 2) {
            scheduled_refused = !live && live.error() == KpError::NotFound;
        } else if (in.code == 3) {
            no_ici_refused = !live && live.error() == KpError::NotFound;
        }
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK_FALSE(live_before_call);
    CHECK(answer_seen == 99);
    CHECK(scheduled_refused);
    CHECK(no_ici_refused);
}

TEST_CASE("op_intrpt_schedule_call runs a procedure with the interrupt attributes available") {
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    add_proc(net, "n", "a", "a");
    int arg = 0;
    IntrptType seen_type = IntrptType::Invalid;
    int seen_code = -1;
    SimTime seen_time{};
    a->on_init = [&](Process&) {
        REQUIRE(op_intrpt_schedule_call(sec(1), 5,
                                        [&](void* p) {
                                            *static_cast<int*>(p) = 99;
                                            seen_type = op_intrpt_type().value_or(IntrptType::Invalid);
                                            seen_code = op_intrpt_code().value_or(-1);
                                            seen_time = op_sim_time().value_or(SimTime{});
                                        },
                                        &arg));
    };
    REQUIRE(net.run_until(sec(2)));
    CHECK(arg == 99);
    CHECK(seen_type == IntrptType::Procedure);
    CHECK(seen_code == 5);
    CHECK(seen_time == sec(1));
}

TEST_CASE("begsim, regular, endsim, fail and recover interrupts") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto a = add_scripted(net, "a", &log);
    a->endsim = true;
    a->failure = FailMode::NetworkWide;
    a->recovery = FailMode::NetworkWide;
    a->interval = sec(1);
    const ObjId am = add_proc(net, "n", "a", "a");
    const ObjId node = net.object(am).parent;
    bool init_type_ok = false;
    a->on_init = [&](Process&) { init_type_ok = op_intrpt_type().value_or(IntrptType::Invalid) == IntrptType::BeginSim; };
    REQUIRE(net.fail(node, sec(1.5)));
    REQUIRE(net.recover(am, sec(2.5)));
    REQUIRE(net.post_remote(am, sec(0.25), 9));
    REQUIRE(net.run_until(sec(3.5)));
    CHECK(init_type_ok);
    std::vector<std::pair<IntrptType, double>> got;
    for (const auto& e : log) got.emplace_back(e.type, e.time.seconds());
    CHECK(got == std::vector<std::pair<IntrptType, double>>{{IntrptType::Remote, 0.25},
                                                           {IntrptType::Regular, 1.0},
                                                           {IntrptType::Fail, 1.5},
                                                           {IntrptType::Regular, 2.0},
                                                           {IntrptType::Recover, 2.5},
                                                           {IntrptType::Regular, 3.0},
                                                           {IntrptType::EndSim, 3.5}});
    CHECK(log[2].source == node);
    CHECK(log[0].code == 9);
    CHECK(net.finished());
    auto again = net.run_until(sec(4));
    REQUIRE(!again);
    CHECK(again.error() == KpError::SimEnded);
}

TEST_CASE("module priority orders simultaneous interrupts; super priority wins") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto lo = add_scripted(net, "lo", &log);
    auto hi = add_scripted(net, "hi", &log);
    auto sup = add_scripted(net, "sup", &log);
    hi->priority = 5;
    sup->priority = -100;
    add_proc(net, "n", "lo", "lo");
    add_proc(net, "n", "hi", "hi");
    ModuleAttrs sa;
    sa.process_model = "sup";
    InterruptSettings is;
    is.begsim = true;
    is.priority = -100;
    is.super_priority = true;
    sa.intrpts = is;
    REQUIRE(net.add_module(*net.find_child(0, ObjType::Node, "n"), "sup", ModuleKind::Processor, sa));
    auto arm = [](Process&) { REQUIRE(op_intrpt_schedule_self(sec(1), 0)); };
    lo->on_init = arm;
    hi->on_init = arm;
    sup->on_init = arm;
    REQUIRE(net.run_until(sec(2)));
    REQUIRE(log.size() == 3);
    CHECK(log[0].module == "n.sup");
    CHECK(log[1].module == "n.hi");
    CHECK(log[2].module == "n.lo");
}

TEST_CASE("op_sim_end stops processing; endsim still runs") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto a = add_scripted(net, "a", &log);
    a->endsim = true;
    add_proc(net, "n", "a", "a");
    a->on_init = [&](Process&) {
        REQUIRE(op_intrpt_schedule_self(sec(1), 1));
        REQUIRE(op_intrpt_schedule_self(sec(2), 2));
    };
    a->on_intrpt = [&](Process&, const Interrupt& in) {
        if (in.code == 1) REQUIRE(op_sim_end("done", "early"));
    };
    REQUIRE(net.run_until(sec(5)));
    CHECK(net.sim_ended());
    CHECK(net.end_message() == "done early");
    CHECK(net.end_time() == sec(1));
    REQUIRE(log.size() == 2);
    CHECK(log[0].code == 1);
    CHECK(log[1].type == IntrptType::EndSim);
    // endsim runs at the time the simulation ended, not at the horizon the kernel ran towards
    CHECK(log[1].time == sec(1));
}

TEST_CASE("op_sim_end does not refuse interrupts of its own time") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto a = add_scripted(net, "a", &log);
    add_proc(net, "n", "a", "a");
    a->on_init = [&](Process&) { REQUIRE(op_intrpt_schedule_self(sec(1), 1)); };
    a->on_intrpt = [&](Process&, const Interrupt& in) {
        if (in.code != 1) return;
        REQUIRE(op_sim_end("done"));
        // same time as the end: still delivered (the end is a time, not a latch)
        REQUIRE(op_intrpt_schedule_self(sec(1), 7));
        // later than the end: accepted by the kernel, dropped on delivery
        REQUIRE(op_intrpt_schedule_self(sec(2), 8));
    };
    REQUIRE(net.run_until(sec(5)));
    REQUIRE(log.size() == 2);
    CHECK(log[0].code == 1);
    CHECK(log[1].code == 7);
    CHECK(log[1].time == sec(1));
}

// The end of the simulation is a simulation-time fact: every module sees the same cutoff
// (end time + NetworkConfig::end_lookahead, 0 here), whatever the partitioning. The chain below is
// built so that without the kernel's run-ahead cap the *upstream* partitions would execute their
// whole event list in the first window - nothing can reach them - and would still be delivering
// interrupts at 3 s and 5 s although the downstream module ended the run at 2 s.
namespace {
std::vector<std::pair<std::string, std::int64_t>> run_end_chain(std::uint32_t parts, std::uint32_t threads,
                                                                SimTime end_lookahead = SimTime{}) {
    Network net({.seed = 1, .partitions = parts, .threads = threads, .end_lookahead = end_lookahead});
    std::vector<Event> log;
    std::vector<ObjId> mods;
    Tally t;
    for (int i = 0; i < 4; ++i) {
        const std::string name = std::string(1, static_cast<char>('a' + i));
        auto h = add_scripted(net, name, &log);
        if (i < 3) {
            h->on_init = [&t](Process&) {
                for (int k : {1, 3, 4, 6, 10}) t.expect(op_intrpt_schedule_self(SimTime::from_ms(k * 500), k).has_value());
            };
        } else {
            h->on_init = [&t](Process&) { t.expect(op_intrpt_schedule_self(sec(2), 1).has_value()); };
            h->on_intrpt = [&t](Process&, const Interrupt& in) {
                if (in.code == 1) t.expect(op_sim_end("d is done").has_value());
            };
        }
        mods.push_back(add_proc(net, "n" + name, name, name, std::min<std::uint32_t>(static_cast<std::uint32_t>(i), parts - 1)));
    }
    for (std::size_t i = 0; i + 1 < mods.size(); ++i)
        REQUIRE(net.add_stream(mods[i], mods[i + 1], StreamAttrs{0, 0, ms(1), IntrptMethod::Scheduled}));
    REQUIRE(net.run_until(sec(9)));
    CHECK(t.fails() == 0);
    CHECK(net.end_time() == sec(2));
    CHECK(net.errors().empty());
    CHECK(net.late_cancels() == 0);
    canonicalise(log);
    std::vector<std::pair<std::string, std::int64_t>> out;
    for (const Event& e : log) out.emplace_back(e.module + ":" + std::to_string(e.code), e.time.ps());
    return out;
}
}  // namespace

TEST_CASE("op_sim_end delivers the same interrupts for every partition and thread count") {
    const auto one = run_end_chain(1, 1);
    // a, b and c ran their 0.5 s, 1.5 s and 2 s interrupts; their 3 s and 5 s ones were cut off by
    // d's end at 2 s, and d's own interrupt of exactly the end time ran.
    REQUIRE(one.size() == 10);
    CHECK(one[0] == std::pair{std::string("na.a:1"), ms(500).ps()});
    CHECK(one[3] == std::pair{std::string("na.a:3"), ms(1500).ps()});
    CHECK(one[6] == std::pair{std::string("na.a:4"), sec(2).ps()});
    CHECK(one[9] == std::pair{std::string("nd.d:1"), sec(2).ps()});
    for (std::uint32_t parts : {1u, 2u, 4u})
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            INFO("partitions " << parts << " threads " << threads);
            CHECK(run_end_chain(parts, threads) == one);
        }
}

TEST_CASE("a positive end lookahead widens the cutoff by the same amount for every partitioning") {
    // end_lookahead = 1.1 s: the 3 s interrupts now fall inside the cutoff (2 s + 1.1 s), the 5 s
    // ones still do not - for one partition exactly as for four, which is the point of making the
    // lookahead a model constant instead of deriving it from the partition graph.
    const auto one = run_end_chain(1, 1, SimTime::from_ms(1100));
    REQUIRE(one.size() == 13);
    CHECK(one[12] == std::pair{std::string("nc.c:6"), sec(3).ps()});
    for (std::uint32_t parts : {1u, 2u, 4u})
        for (std::uint32_t threads : {1u, 2u, 4u, 8u}) {
            INFO("partitions " << parts << " threads " << threads);
            CHECK(run_end_chain(parts, threads, SimTime::from_ms(1100)) == one);
        }
}

TEST_CASE("an FSM error inside a module is reported and the process stops") {
    Network net({.seed = 1});
    struct DeadEnd final : Process {
        const FsmDef& fsm() const override {
            static const FsmDef d = [] {
                FsmDef x;
                x.model = "deadend";
                x.states = {{"init", true, "init", "", ""}, {"wait", false, "", "", ""}};
                x.transitions = {{"init", "wait", "default", "", ""}};
                x.intrpts.begsim = true;
                return x;
            }();
            return d;
        }
        void bind(Binder& b) override {
            b.exec("init", [] {
                REQUIRE(op_intrpt_schedule_self(sec(1), 0));
                REQUIRE(op_intrpt_schedule_self(sec(2), 0));
            });
        }
    };
    REQUIRE(net.models().add<DeadEnd>("deadend"));
    const ObjId m = add_proc(net, "n", "d", "deadend");
    REQUIRE(net.run_until(sec(3)));
    REQUIRE(net.errors().size() == 1);
    CHECK(net.errors()[0].kind == RunError::Kind::Fsm);
    CHECK(net.errors()[0].module == m);
    CHECK(net.module(m)->process(net.module(m)->root())->engine().failed());
    CHECK(net.module(m)->interrupts_handled() == 3);  // begsim + two self interrupts (second ignored)
}

TEST_CASE("unknown model, duplicate names and structural changes while running are refused") {
    Network net({.seed = 1});
    add_scripted(net, "a");
    auto n = *net.add_node("n");
    CHECK(!net.add_node("n"));
    ModuleAttrs bad;
    bad.process_model = "nope";
    auto r = net.add_module(n, "m", ModuleKind::Processor, bad);
    REQUIRE(!r);
    CHECK(r.error() == KpError::NotFound);
    const ObjId am = add_proc(net, "n", "a", "a");
    const ObjId bm = add_proc(net, "n", "b", "a");
    REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0}));
    auto dup = net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 1});
    REQUIRE(!dup);
    CHECK(dup.error() == KpError::Duplicate);
    REQUIRE(net.run_until(sec(1), false));
    CHECK(!net.add_node("late"));
    CHECK(!net.add_stream(am, bm, StreamAttrs{.src_index = 1, .dest_index = 1}));
    REQUIRE(net.run_until(sec(2)));
}

TEST_CASE("partitions: cross-partition streams need a delay, forced delivery is refused") {
    Network net({.seed = 1, .partitions = 2, .threads = 2});
    std::vector<Event> log;
    auto a = add_scripted(net, "a");
    add_scripted(net, "b", &log);
    const ObjId am = add_proc(net, "na", "a", "a", 0);
    const ObjId bm = add_proc(net, "nb", "b", "b", 1);
    auto zero = net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0});
    REQUIRE(!zero);
    CHECK(zero.error() == KpError::CrossPartition);
    REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = ms(1)}));
    Tally t;
    bool forced_refused = false, remote_ok = false;
    a->on_init = [&](Process&) {
        auto f = op_pk_send_forced(*op_pk_create(1), 0);
        forced_refused = !f && f.error() == KpError::CrossPartition;
        t.expect(op_pk_send(*op_pk_create(64), 0).has_value());
        auto h = op_intrpt_schedule_remote(sec(0.5), 11, bm);
        // The handle is a cross-partition one and the event is pending (and cancellable).
        remote_ok = h.has_value() && h->cross_partition && op_ev_pending(*h).value_or(false);
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(t.fails() == 0);
    CHECK(forced_refused);
    CHECK(remote_ok);
    CHECK(net.remote_cancels() == 0);
    canonicalise(log);
    REQUIRE(log.size() == 2);
    CHECK(log[0].type == IntrptType::Stream);
    CHECK(log[0].time == ms(1));
    CHECK(log[0].pk_bits == 64);
    CHECK(log[1].type == IntrptType::Remote);
    CHECK(log[1].code == 11);
    CHECK(log[1].time == sec(0.5));
}

// op_ev_cancel works no matter which partition the event lives in (the kernel revokes a
// handed-over event with an anti-message). A cancellation respects the same lookahead as the event
// itself, so a model that cancels at least one link lookahead ahead of the event behaves
// identically for any partitioning - which is what this test pins down.
TEST_CASE("a cross-partition interrupt can be cancelled through the KP layer and never fires") {
    auto run = [](std::uint32_t parts) {
        Network net({.seed = 1, .partitions = parts, .threads = parts});
        std::vector<Event> log;
        auto a = add_scripted(net, "a");
        add_scripted(net, "b", &log);
        const ObjId am = add_proc(net, "na", "a", "a", 0);
        const ObjId bm = add_proc(net, "nb", "b", "b", parts > 1 ? 1 : 0);
        REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = ms(1)}));
        Tally t;
        bool kinds = false, pending_before = false, cancelled = false, pending_after = true,
             second_pending = false, recancel_refused = false, stale_pending = true;
        a->on_init = [&](Process&) {
            auto doomed = op_intrpt_schedule_remote(sec(0.5), 11, bm);
            auto keeper = op_intrpt_schedule_remote(sec(0.6), 12, bm);
            t.expect(doomed.has_value() && keeper.has_value());
            if (!doomed || !keeper) return;
            kinds = doomed->cross_partition == (parts > 1) && keeper->cross_partition == (parts > 1);
            pending_before = op_ev_pending(*doomed).value_or(false);
            cancelled = op_ev_cancel(*doomed).has_value();
            pending_after = op_ev_pending(*doomed).value_or(false);
            second_pending = op_ev_pending(*keeper).value_or(false);
            recancel_refused = !op_ev_cancel(*doomed).has_value();  // stale handle: normal, not fatal
            stale_pending = op_ev_valid(*doomed) && op_ev_pending(*doomed).value_or(false);
        };
        REQUIRE(net.run_until(sec(1)));
        CHECK(t.fails() == 0);
        CHECK(kinds);
        CHECK(pending_before);
        CHECK(cancelled);
        CHECK(!pending_after);
        CHECK(second_pending);
        CHECK(recancel_refused);
        CHECK(!stale_pending);
        CHECK(net.late_cancels() == 0);
        CHECK(net.errors().empty());
        canonicalise(log);
        std::vector<std::pair<int, std::int64_t>> out;
        for (const Event& e : log) out.emplace_back(e.code, e.time.ps());
        return out;
    };
    const auto one = run(1);
    // only the uncancelled interrupt arrived
    REQUIRE(one.size() == 1);
    CHECK(one[0] == std::pair{12, sec(0.6).ps()});
    CHECK(run(2) == one);
}

TEST_CASE("a cross-partition cancellation later than the lookahead is refused, not raced") {
    Network net({.seed = 1, .partitions = 2, .threads = 2});
    std::vector<Event> log;
    auto a = add_scripted(net, "a");
    add_scripted(net, "b", &log);
    const ObjId am = add_proc(net, "na", "a", "a", 0);
    const ObjId bm = add_proc(net, "nb", "b", "b", 1);
    REQUIRE(net.add_stream(am, bm, StreamAttrs{.src_index = 0, .dest_index = 0, .delay = ms(10)}));
    Evhandle h;
    Tally t;
    bool late_refused = false, late_pending = true;
    a->on_init = [&](Process&) {
        t.expect(op_intrpt_schedule_self(ms(95), 1).has_value());
        auto r = op_intrpt_schedule_remote(ms(100), 11, bm);  // 10 ms lookahead: cancellable to 90 ms
        t.expect(r.has_value());
        if (r) h = *r;
    };
    a->on_intrpt = [&](Process&, const Interrupt&) {
        late_pending = op_ev_pending(h).value_or(false);  // 95 ms + 10 ms > 100 ms
        late_refused = !op_ev_cancel(h).has_value();
    };
    REQUIRE(net.run_until(ms(200)));
    CHECK(t.fails() == 0);
    CHECK(late_refused);
    CHECK(!late_pending);
    CHECK(net.late_cancels() == 1);  // the refused cancel is counted (a pending query is not)
    CHECK(net.remote_cancels() == 0);
    canonicalise(log);
    REQUIRE(log.size() == 1);  // the event the model failed to cancel still fires
    CHECK(log[0].code == 11);
    CHECK(log[0].time == ms(100));
}

TEST_CASE("acb_fifo without a begsim interrupt serves the first arrival (tr_1)") {
    auto run = [](bool begsim) {
        Network net({.seed = 5});
        models::register_std_models(net.models());
        std::vector<Event> log;
        auto src = add_scripted(net, "src");
        auto con = add_scripted(net, "con", &log);
        const ObjId sm = add_proc(net, "n", "src", "src");
        ModuleAttrs qa;
        qa.process_model = "acb_fifo";
        InterruptSettings qi;  // defaults: no begsim, no endsim, no failure interrupts
        qi.begsim = begsim;
        qa.intrpts = qi;
        const ObjId qm = *net.add_module(*net.find_child(0, ObjType::Node, "n"), "q", ModuleKind::Queue, qa);
        const ObjId cm = add_proc(net, "n", "con", "con");
        net.set_attr(qm, "service_rate", AttrValue{9600.0});
        REQUIRE(net.add_stream(sm, qm, StreamAttrs{.src_index = 0, .dest_index = 0}));
        REQUIRE(net.add_stream(qm, cm, StreamAttrs{.src_index = 0, .dest_index = 0}));
        src->on_init = [](Process&) {
            for (int i = 0; i < 3; ++i) (void)op_pk_send_delayed(*op_pk_create(960), 0, SimTime::from_ms(200 * i));
        };
        REQUIRE(net.run_until(sec(3)));
        std::vector<std::uint64_t> got;
        for (const Event& e : log) got.push_back(e.pk_bits);
        return got;
    };
    // with begsim the queue is idle when the first packet arrives; without it the forced init
    // state falls through tr_1 into `arrival`, so the first packet is served just the same
    CHECK(run(true) == std::vector<std::uint64_t>{960, 960, 960});
    CHECK(run(false) == std::vector<std::uint64_t>{960, 960, 960});
}

TEST_CASE("failure interrupts: disabled, local only and network wide") {
    auto run = [](FailMode mode) {
        Network net({.seed = 1});
        std::vector<Event> log;
        auto a = add_scripted(net, "a", &log);
        a->failure = mode;
        a->recovery = mode;
        add_scripted(net, "b");  // the other node's module hears nothing (failure interrupts off)
        const ObjId am = add_proc(net, "na", "a", "a");
        add_proc(net, "nb", "b", "b");
        const ObjId nb = *net.find_child(0, ObjType::Node, "nb");
        const ObjId na = net.object(am).parent;
        // a's attribute is visible to models through the ordinary attribute layer
        CHECK(*net.attr(am, "failure intrpts") == AttrValue{std::string(to_string(mode))});
        REQUIRE(net.fail(na, sec(1)));      // a's own node
        REQUIRE(net.fail(nb, sec(2)));      // the other node
        REQUIRE(net.recover(nb, sec(3)));
        REQUIRE(net.run_until(sec(4)));
        std::vector<std::pair<std::string, double>> got;
        for (const Event& e : log)
            if (e.type == IntrptType::Fail || e.type == IntrptType::Recover)
                got.emplace_back(e.module + "<-" + net.hname(e.source), e.time.seconds());
        return got;
    };
    CHECK(run(FailMode::Disabled).empty());
    CHECK(run(FailMode::LocalOnly) == std::vector<std::pair<std::string, double>>{{"na.a<-na", 1.0}});
    CHECK(run(FailMode::NetworkWide) == std::vector<std::pair<std::string, double>>{
                                            {"na.a<-na", 1.0}, {"na.a<-nb", 2.0}, {"na.a<-nb", 3.0}});
}

TEST_CASE("module interrupt settings are readable as attributes") {
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    a->endsim = true;
    a->interval = sec(2);
    a->failure = FailMode::LocalOnly;
    a->priority = 3;
    const ObjId am = add_proc(net, "n", "a", "a");
    CHECK(*net.attr(am, "begsim intrpt") == AttrValue{std::int64_t{1}});
    CHECK(*net.attr(am, "endsim intrpt") == AttrValue{std::int64_t{1}});
    CHECK(*net.attr(am, "failure intrpts") == AttrValue{std::string("local only")});
    CHECK(*net.attr(am, "recovery intrpts") == AttrValue{std::string("disabled")});
    CHECK(*net.attr(am, "intrpt interval") == AttrValue{2.0});
    CHECK(*net.attr(am, "priority") == AttrValue{std::int64_t{3}});
    CHECK(*net.attr(am, "super priority") == AttrValue{std::int64_t{0}});
    // a module without a regular interrupt stores the "disabled" sentinel, not zero
    auto b = add_scripted(net, "b");
    b->begsim = false;
    const ObjId bm = add_proc(net, "n", "b", "b");
    CHECK(*net.attr(bm, "intrpt interval") == AttrValue{kDisabledDouble});
    CHECK(*net.attr(bm, "begsim intrpt") == AttrValue{std::int64_t{0}});
    (void)b;
}

TEST_CASE("statistic-wire triggers are attributes of the wire and can be rewritten at run time") {
    Network net({.seed = 1});
    std::vector<Event> log;
    auto s = add_scripted(net, "s");
    auto d = add_scripted(net, "d", &log);
    const ObjId sm = add_proc(net, "n", "s", "s");
    const ObjId dm = add_proc(net, "n", "d", "d");
    // defaults: rising + falling on, the rest off, both thresholds at the disabled sentinel
    const ObjId wire = *net.add_statwire(sm, dm, StatwireAttrs{.src_stat = "Test.Level", .dest_index = 1});
    CHECK(*net.attr(wire, "rising edge trigger") == AttrValue{std::string("enabled")});
    CHECK(*net.attr(wire, "repeated value trigger") == AttrValue{std::string("disabled")});
    CHECK(*net.attr(wire, "low threshold trigger") == AttrValue{kDisabledDouble});
    CHECK(*net.attr(wire, "high threshold trigger") == AttrValue{kDisabledDouble});
    CHECK(*net.attr(wire, "src stat") == AttrValue{std::string("Test.Level")});
    CHECK(*net.attr(wire, "dest stat") == AttrValue{std::string("instat [1]")});

    Stathandle h;
    s->on_init = [&](Process&) {
        h = *op_stat_reg("Test.Level", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        // the destination configures the wire it reads, as the WLAN and Ethernet MACs do
        double before = 0;
        REQUIRE(op_ima_obj_attr_get(wire, "high threshold trigger", before));
        CHECK(before == OPC_DBL_INVALID);
        REQUIRE(op_ima_obj_attr_set_str(wire, "rising edge trigger", "disabled"));
        REQUIRE(op_ima_obj_attr_set_str(wire, "falling edge trigger", "disabled"));
        REQUIRE(op_ima_obj_attr_set_dbl(wire, "high threshold trigger", 1.0));
        REQUIRE(op_intrpt_schedule_self(ms(100), 0));
    };
    s->on_intrpt = [&](Process&, const Interrupt&) {
        for (double v : {0.0, 1.0, 1.0, 0.0}) REQUIRE(op_stat_write(h, v));
    };
    REQUIRE(net.run_until(sec(1)));
    REQUIRE(net.errors().empty());
    std::vector<double> vals;
    for (const Event& e : log)
        if (e.type == IntrptType::Stat) vals.push_back(e.stat_value);
    CHECK(vals == std::vector<double>{1.0});  // exactly one crossing of the boolean threshold
    CHECK(*net.attr(wire, "high threshold trigger") == AttrValue{1.0});
}

TEST_CASE("a packet whose stream interrupt is disabled is still deposited in the stream") {
    for (bool forced : {false, true}) {
        Network net({.seed = 1});
        std::vector<Event> log;
        auto src = add_scripted(net, "s");
        auto dst = add_scripted(net, "d", &log);
        const ObjId sm = add_proc(net, "n", "s", "s");
        const ObjId dm = add_proc(net, "n", "d", "d");
        REQUIRE(net.add_stream(sm, dm, StreamAttrs{.src_index = 0,
                                                   .dest_index = 1,
                                                   .delay = forced ? SimTime{} : ms(1),
                                                   .method = forced ? IntrptMethod::Forced
                                                                    : IntrptMethod::Scheduled}));
        std::uint64_t pulled_bits = 0;
        bool empty_before = false;
        dst->on_init = [&](Process&) {
            REQUIRE(op_intrpt_disable(OPC_INTRPT_STRM, 1));
            empty_before = op_strm_empty(1).value_or(false);
            REQUIRE(op_intrpt_schedule_self(sec(1), 0));
        };
        dst->on_intrpt = [&](Process&, const Interrupt& in) {
            if (in.type != IntrptType::Self) return;
            if (auto pk = op_pk_get(1)) {
                pulled_bits = pk->size_bits();
                (void)op_pk_destroy(*pk);
            }
        };
        src->on_init = [&](Process&) { REQUIRE(op_intrpt_schedule_self(ms(500), 0)); };
        src->on_intrpt = [&](Process&, const Interrupt& in) {
            if (in.type != IntrptType::Self) return;
            auto pk = op_pk_create(48);
            REQUIRE(pk);
            REQUIRE(op_pk_send(std::move(*pk), 0));
        };
        REQUIRE(net.run_until(sec(2)));
        CHECK(empty_before);
        CHECK(pulled_bits == 48);  // no stream interrupt, but the packet was there to be read
        std::size_t stream_intrpts = 0;
        for (const Event& e : log)
            if (e.type == IntrptType::Stream) ++stream_intrpts;
        CHECK(stream_intrpts == 0);
    }
}
