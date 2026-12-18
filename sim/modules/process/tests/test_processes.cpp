// Process hierarchy: create/invoke/destroy, memories, invoker mode, registry, per-process RNG.
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <string>
#include <vector>

#include "testnet.hpp"

using namespace netlab;
using namespace netlab::process;
using namespace netlab::process::kp;
using namespace netlab::process::testing;

TEST_CASE("child processes: direct invocation, scheduled wake-up, self interrupts, destruction") {
    Network net({.seed = 1});
    std::vector<Event> child_log;
    auto parent = add_scripted(net, "parent");
    auto child = add_scripted(net, "child", &child_log);
    const ObjId pm = add_proc(net, "n", "p", "parent");

    int parmem = 1, argmem = 2;
    ProHandle child_h, parent_h;
    struct Seen {
        InvokeMode mode = InvokeMode::Error;
        ProHandle invoker;
        void* parmem = nullptr;
        void* argmem = nullptr;
        ProHandle parent;
        ProId id = kInvalidProId;
        bool valid = false;
        ObjId mod = kInvalidObjId;
        ProHandle root;
    } init_seen, wake_seen;
    bool live_after_destroy_checked = false;
    std::size_t live_after = 99;
    bool handle_invalid_after = false, destroy_root_fails = false, registry_found = false;

    child->on_init = [&](Process& p) {
        init_seen.mode = p.invoke_mode();
        init_seen.invoker = op_pro_invoker(op_pro_self().value(), nullptr).value_or(ProHandle{});
        init_seen.parmem = op_pro_parmem_access().value_or(nullptr);
        init_seen.argmem = op_pro_argmem_access().value_or(nullptr);
        init_seen.parent = op_pro_parent(op_pro_self().value()).value_or(ProHandle{});
        init_seen.id = op_pro_id(op_pro_self().value()).value_or(kInvalidProId);
        init_seen.valid = op_pro_valid(op_pro_self().value());
        init_seen.mod = op_pro_mod_objid(op_pro_self().value()).value_or(kInvalidObjId);
        init_seen.root = op_pro_root(op_pro_self().value()).value_or(ProHandle{});
        REQUIRE(op_pro_registry_register("child_proc"));
        REQUIRE(op_pro_registry_attr_set(op_pro_self().value(), "port", AttrValue{std::int64_t{5}}));
        REQUIRE(op_pro_tag_set(op_pro_self().value(), "kid"));
    };
    child->on_intrpt = [&](Process& p, const Interrupt& in) {
        InvokeMode mode = InvokeMode::Error;
        (void)op_pro_invoker(op_pro_self().value(), &mode);
        wake_seen.mode = mode;
        wake_seen.argmem = p.argmem();
        if (in.code == 9) {
            REQUIRE(op_intrpt_schedule_self(sec(2), 10));  // must come back to the child
        } else if (in.code == 10) {
            REQUIRE(op_pro_destroy(op_pro_self().value()));
        }
    };
    parent->on_init = [&](Process& p) {
        parent_h = p.self();
        child_h = *op_pro_create("child", &parmem);
        REQUIRE(op_pro_invoke(child_h, &argmem));
        REQUIRE(op_intrpt_schedule_process(child_h, sec(1), 9));
        REQUIRE(op_intrpt_schedule_self(sec(3), 0));
        auto found = op_pro_registry_discover("child_proc", {{"port", AttrValue{std::int64_t{5}}}});
        registry_found = found && found->size() == 1 && (*found)[0] == child_h;
        destroy_root_fails = !op_pro_destroy(op_pro_self().value()).has_value();
    };
    parent->on_intrpt = [&](Process& p, const Interrupt&) {
        live_after = p.module().live_processes();
        handle_invalid_after = !op_pro_valid(child_h) && !op_intrpt_schedule_process(child_h, sec(4), 1).has_value();
        live_after_destroy_checked = true;
    };
    REQUIRE(net.run_until(sec(5)));
    CHECK(net.errors().empty());
    CHECK(init_seen.mode == InvokeMode::Direct);
    CHECK(init_seen.invoker == parent_h);
    CHECK(init_seen.parmem == &parmem);
    CHECK(init_seen.argmem == &argmem);
    CHECK(init_seen.parent == parent_h);
    CHECK(init_seen.id == ((static_cast<ProId>(pm) << 20) | 1));
    CHECK(init_seen.valid);
    CHECK(init_seen.mod == pm);
    CHECK(init_seen.root == parent_h);
    CHECK(registry_found);
    CHECK(destroy_root_fails);
    REQUIRE(child_log.size() == 2);
    CHECK(child_log[0].type == IntrptType::Process);
    CHECK(child_log[0].code == 9);
    CHECK(child_log[0].time == sec(1));
    CHECK(child_log[1].type == IntrptType::Self);
    CHECK(child_log[1].code == 10);
    CHECK(child_log[1].time == sec(2));
    CHECK(wake_seen.mode == InvokeMode::Indirect);
    CHECK(wake_seen.argmem == nullptr);
    CHECK(live_after_destroy_checked);
    CHECK(live_after == 1);
    CHECK(handle_invalid_after);
    CHECK(net.registry().size() == 0);  // unregistered on destroy
    CHECK(net.module(pm)->live_processes() == 1);
}

TEST_CASE("per-process RNG streams derive from (seed, node, module, process index), not creation order") {
    const std::uint64_t seed = 77;
    Network net({.seed = seed});
    auto parent = add_scripted(net, "parent");
    auto child = add_scripted(net, "child");
    const ObjId m1 = add_proc(net, "n", "m1", "parent");
    const ObjId m2 = add_proc(net, "n", "m2", "parent");
    const ObjId node = net.object(m1).parent;
    std::vector<std::pair<ObjId, std::array<std::uint64_t, 4>>> states;
    child->on_init = [&](Process& p) { states.emplace_back(p.module().objid(), p.rng().state()); };
    parent->on_init = [&](Process& p) {
        // m2 creates its children before m1 does (scheduling), so global creation order is m2, m2, m1, m1
        const SimTime at = p.module().objid() == m1 ? sec(2) : sec(1);
        REQUIRE(op_intrpt_schedule_self(at, 0));
        states.emplace_back(p.module().objid(), p.rng().state());
    };
    parent->on_intrpt = [&](Process&, const Interrupt&) {
        for (int i = 0; i < 2; ++i) {
            auto h = *op_pro_create("child", nullptr);
            REQUIRE(op_pro_invoke(h, nullptr));
        }
    };
    REQUIRE(net.run_until(sec(3)));
    REQUIRE(states.size() == 6);
    auto expect = [&](ObjId mod, std::uint64_t index) {
        return rng::Rng(seed, (static_cast<std::uint64_t>(node) << 32) | mod, index).state();
    };
    // roots (index 0) in module creation order, then children of m2 (indices 1,2), then m1 (1,2)
    CHECK(states[0] == std::make_pair(m1, expect(m1, 0)));
    CHECK(states[1] == std::make_pair(m2, expect(m2, 0)));
    CHECK(states[2] == std::make_pair(m2, expect(m2, 1)));
    CHECK(states[3] == std::make_pair(m2, expect(m2, 2)));
    CHECK(states[4] == std::make_pair(m1, expect(m1, 1)));
    CHECK(states[5] == std::make_pair(m1, expect(m1, 2)));
    // all six streams differ
    for (std::size_t i = 0; i < states.size(); ++i)
        for (std::size_t j = i + 1; j < states.size(); ++j) CHECK(states[i].second != states[j].second);
}

TEST_CASE("module memory, tags, invalid handles, child slots are reused with new generations") {
    Network net({.seed = 1});
    auto parent = add_scripted(net, "parent");
    auto child = add_scripted(net, "child");
    const ObjId pm = add_proc(net, "n", "p", "parent");
    int mem = 5;
    bool modmem_ok = false, invalid_ok = false, slot_reused = false, gen_bumped = false, tag_ok = false;
    parent->on_init = [&](Process& p) {
        REQUIRE(op_pro_modmem_install(&mem));
        modmem_ok = op_pro_modmem_access().value_or(nullptr) == &mem;
        auto bogus = ProHandle{p.module().objid(), 42, 1};
        invalid_ok = !op_pro_valid(bogus) && !op_pro_invoke(bogus, nullptr).has_value() &&
                     !op_pro_destroy(bogus).has_value() && !op_pro_create("missing", nullptr).has_value();
        auto c1 = *op_pro_create("child", nullptr);
        REQUIRE(op_pro_tag_set(c1, "first"));
        tag_ok = p.module().process(c1)->tag() == "first";
        REQUIRE(op_pro_destroy(c1));
        auto c2 = *op_pro_create("child", nullptr);
        slot_reused = c2.slot == c1.slot;
        gen_bumped = c2.gen == c1.gen + 1 && !op_pro_valid(c1) && op_pro_valid(c2);
    };
    REQUIRE(net.run_until(sec(1)));
    CHECK(net.errors().size() == 1);  // the "missing" model is reported
    CHECK(modmem_ok);
    CHECK(invalid_ok);
    CHECK(tag_ok);
    CHECK(slot_reused);
    CHECK(gen_bumped);
    CHECK(net.module(pm)->live_processes() == 2);
}

TEST_CASE("a process that is already running cannot be entered again") {
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    auto b = add_scripted(net, "b");
    const ObjId am = add_proc(net, "n", "a", "a");
    const ObjId bm = add_proc(net, "n", "b", "b");
    // a -> b forced, b -> a forced: b's executive sends straight back into the running a
    REQUIRE(net.add_stream(am, bm, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Forced}));
    REQUIRE(net.add_stream(bm, am, StreamAttrs{0, 0, SimTime{}, IntrptMethod::Forced}));

    KpError self_invoke = KpError::NoContext;
    KpError pingpong = KpError::NoContext;
    bool self_invoke_seen = false, pingpong_seen = false;
    a->on_init = [&](Process&) { REQUIRE(op_intrpt_schedule_self(sec(1), 0)); };
    a->on_intrpt = [&](Process&, const Interrupt& in) {
        if (in.type != IntrptType::Self) return;
        // op_pro_invoke of the running process itself
        auto r = op_pro_invoke(*op_pro_self(), nullptr);
        self_invoke_seen = true;
        self_invoke = r ? KpError::Unimplemented : r.error();
        auto pk = op_pk_create(64);
        REQUIRE(pk);
        (void)op_pk_send_forced(std::move(*pk), 0);  // nests into b
    };
    b->on_intrpt = [&](Process&, const Interrupt& in) {
        if (in.type != IntrptType::Stream) return;
        auto pk = op_pk_create(64);
        REQUIRE(pk);
        auto r = op_pk_send_forced(std::move(*pk), 0);  // back into a, which is still running
        pingpong_seen = true;
        pingpong = r ? KpError::Unimplemented : r.error();
    };
    REQUIRE(net.run_until(sec(2)));
    CHECK(self_invoke_seen);
    CHECK(self_invoke == KpError::Reentrant);
    CHECK(pingpong_seen);
    CHECK(pingpong == KpError::Reentrant);
    const auto errs = net.errors();
    REQUIRE(errs.size() == 2);
    CHECK(errs[0].kind == RunError::Kind::Kp);
}

TEST_CASE("oms_pr_* process registry is scoped to a node") {
    using namespace netlab::process::oms;
    Network net({.seed = 1});
    auto a = add_scripted(net, "a");
    const ObjId ma = add_proc(net, "na", "ip", "a");
    const ObjId mb = add_proc(net, "nb", "ip", "a");
    const ObjId na = net.object(ma).parent;
    const ObjId nb = net.object(mb).parent;

    std::map<ObjId, ProHandle> registered;
    std::vector<std::size_t> own, all;
    std::vector<ObjId> own_modules;
    bool typed_ok = false, typed_mismatch = false, stringlist_refused = false, bad_node = false;
    a->on_init = [&](Process& p) {
        const ObjId self_mod = *op_id_self();
        const ObjId node = *op_topo_parent(self_mod);
        auto h = oms_pr_process_register(node, self_mod, p.self(), "ip_encap");
        REQUIRE(h);
        registered[self_mod] = *h;
        REQUIRE(oms_pr_attr_set(*h, "protocol", AttrValue{std::string("ip")}));
        REQUIRE(oms_pr_attr_set(*h, "module", AttrValue{self_mod}));
        REQUIRE(op_intrpt_schedule_self(sec(1), 0));
    };
    a->on_intrpt = [&](Process&, const Interrupt&) {
        const ObjId self_mod = *op_id_self();
        const ObjId node = *op_topo_parent(self_mod);
        auto mine = oms_pr_process_discover(node, "ip_encap");
        REQUIRE(mine);
        own.push_back(mine->size());
        for (ProHandle h : *mine) own_modules.push_back(h.module);
        auto every = oms_pr_process_discover(kInvalidObjId, "ip_encap");
        REQUIRE(every);
        all.push_back(every->size());
        auto v = oms_pr_attr_get(registered[self_mod], "protocol", OMSC_PR_STRING);
        typed_ok = v && std::get<std::string>(*v) == "ip";
        typed_mismatch = !oms_pr_attr_get(registered[self_mod], "protocol", OMSC_PR_INT32).has_value();
        stringlist_refused =
            oms_pr_attr_get(registered[self_mod], "protocol", OMSC_PR_STRINGLIST).error() == KpError::Unimplemented;
        bad_node = !oms_pr_process_discover(9999, "ip_encap").has_value();
        REQUIRE(oms_pr_print_registry(node));
    };
    REQUIRE(net.run_until(sec(2)));
    CHECK(net.registry().size() == 2);
    CHECK(own == std::vector<std::size_t>{1, 1});          // one process per node
    CHECK(all == std::vector<std::size_t>{2, 2});          // the whole network when unscoped
    CHECK(own_modules == std::vector<ObjId>{ma, mb});      // each node found its own
    CHECK(typed_ok);
    CHECK(typed_mismatch);
    CHECK(stringlist_refused);
    CHECK(bad_node);
    CHECK(net.logs().size() == 2);
    CHECK(net.registry().entries()[0].node == na);
    CHECK(net.registry().entries()[1].node == nb);
}

// ---- op_stat_obj_reg -------------------------------------------------------------------------
// An object statistic belongs to a topology object, not to the module that registered it: the
// MPLS and RSVP LSP statistics are all registered against an LSP path object this way.
TEST_CASE("op_stat_obj_reg owns its samples through the object, not the module") {
    Network net({.seed = 1});
    auto h = add_scripted(net, "owner");
    const ObjId m = add_proc(net, "n", "p", "owner");
    const ObjId other = add_proc(net, "n", "q", "owner");
    Stathandle first{}, again{}, module_wide{};
    bool bad_object = false;
    h->on_init = [&](Process& p) {
        if (p.module().objid() != m) return;
        auto a = op_stat_obj_reg(other, "LSP.Traffic In (bits/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        REQUIRE(a);
        first = *a;
        // The same (object, name, index, scope) returns the same handle.
        auto b = op_stat_obj_reg(other, "LSP.Traffic In (bits/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        REQUIRE(b);
        again = *b;
        // The module's own statistic of the same name is a different one.
        auto c = op_stat_reg("LSP.Traffic In (bits/sec)", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL);
        REQUIRE(c);
        module_wide = *c;
        bad_object = !op_stat_obj_reg(9999, "A.B", OPC_STAT_INDEX_NONE, OPC_STAT_LOCAL).has_value();
        REQUIRE(op_stat_write(first, 1000.0));
        REQUIRE(op_stat_write(module_wide, 7.0));
    };
    REQUIRE(net.run_until(sec(1)));

    CHECK(first == again);
    CHECK_FALSE(first == module_wide);
    CHECK(bad_object);
    // The object statistic is reachable through the object it names and invisible to the
    // module-owned lookup.
    const std::vector<Sample>* obj = net.object_stat(m, other, "LSP.Traffic In (bits/sec)");
    REQUIRE(obj != nullptr);
    REQUIRE(obj->size() == 1);
    CHECK((*obj)[0].value == 1000.0);
    const std::vector<Sample>* mod = net.local_stat(m, "LSP.Traffic In (bits/sec)");
    REQUIRE(mod != nullptr);
    REQUIRE(mod->size() == 1);
    CHECK((*mod)[0].value == 7.0);
    CHECK(net.object_stat(m, m, "LSP.Traffic In (bits/sec)") == nullptr);
}

TEST_CASE("K8: a procedure interrupt runs as the process that scheduled it") {
    // The reference's procedure callbacks take no state pointer -- `tcp/tcp_conn_v3.pr.c:2487`
    // declares both parameters `PRG_ARG_UNUSED` and `:2413` schedules the handler with `OPC_NIL`
    // -- yet the body reaches the connection's state vector through the
    // `#define tcb_ptr op_sv_ptr->tcb_ptr` family at `:646-655`. The only thing that explains it
    // is that the scheduling process is current while the callback runs. Ours ran with no current
    // process at all, so `op_pro_self` and `op_dist_outcome` both answered NoContext and
    // `op_intrpt_schedule_self` silently targeted the ROOT process instead of the scheduler.
    Network net({.seed = 1});
    auto parent = add_scripted(net, "parent");
    auto child = add_scripted(net, "child");
    add_proc(net, "n", "p", "parent");

    ProHandle child_h, parent_h, seen_self, self_target;
    bool dist_ok = false;
    bool ran = false;
    int self_code = -1;

    bool self_armed = false;
    bool call_armed = false;
    child->on_init = [&](Process& p) {
        child_h = p.self();
        call_armed = op_intrpt_schedule_call(sec(1), 7,
                                             [&](void*) {
                                                 ran = true;
                                                 // The scheduling process is current, so this
                                                 // names the CHILD, not nothing.
                                                 seen_self = op_pro_self().value_or(ProHandle{});
                                                 // A draw works too: a draw needs a process to
                                                 // own the stream it comes from.
                                                 auto d = op_dist_load("constant", 1.0);
                                                 dist_ok = d && op_dist_outcome(*d).has_value();
                                                 // And a self interrupt comes back to the child.
                                                 self_armed = op_intrpt_schedule_self(sec(2), 11).has_value();
                                             },
                                             nullptr)
                         .has_value();
    };
    child->on_intrpt = [&](Process& p, const Interrupt& in) {
        if (in.code == 11) {
            self_target = p.self();
            self_code = in.code;
        }
    };
    parent->on_init = [&](Process& p) {
        parent_h = p.self();
        child_h = *op_pro_create("child", nullptr);
        REQUIRE(op_pro_invoke(child_h, nullptr));
    };

    REQUIRE(net.run_until(sec(4)));
    CHECK(net.errors().empty());
    CHECK(call_armed);
    CHECK(ran);
    CHECK(self_armed);
    CHECK(seen_self == child_h);
    CHECK_FALSE(seen_self == parent_h);  // not the root, which is what it silently was before
    CHECK(dist_ok);
    CHECK(self_code == 11);
    CHECK(self_target == child_h);
}
