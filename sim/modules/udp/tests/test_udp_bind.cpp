// CREATE_PORT: the port table, the ephemeral-port sequence and the status codes.
// Acceptance test 1 of sim/docs/spec-udp-apps.md section 19.
#include <catch2/catch_test_macros.hpp>

#include <vector>

#include "harness.hpp"
#include "netlab/udp/formats.hpp"

using namespace netlab;
using namespace netlab::udp;
using namespace netlab::udp::testing;
using namespace netlab::process;
using namespace netlab::process::kp;

namespace {
// Issues one CREATE_PORT on the node's udp module and returns the status UDP answered with
// plus the port and stream index it left in the ICI.
struct BindResult {
    int status = UDPC_IND_NONE;
    int port = UDPC_PORT_UNSPEC;
    int strm = UDPC_STRM_INDEX_UNSPEC;
};

BindResult create_port(ObjId udp_module, int local_port, int strm_index = UDPC_STRM_INDEX_UNSPEC,
                       bool inet = true) {
    BindResult r;
    auto ici = op_ici_create(inet ? formats::udp_command_inet_name : formats::udp_command_v3_name);
    if (!ici) return r;
    (void)op_ici_attr_set_int64(*ici, "local_port", local_port);
    (void)op_ici_attr_set_int64(*ici, "strm_index", strm_index);
    (void)op_ici_attr_set_int64(*ici, "inet_support", inet ? 1 : 0);
    (void)op_ici_attr_set_int64(*ici, "status", UDPC_IND_NONE);
    (void)op_ici_install(*ici);
    if (!op_intrpt_force_remote(UDPC_COMMAND_CREATE_PORT, udp_module)) return r;
    const auto& answered = op_kp_module()->installed_ici();
    if (!answered) return r;
    r.status = static_cast<int>(op_ici_attr_get_int64(*answered, "status").value_or(UDPC_IND_NONE));
    r.port = static_cast<int>(op_ici_attr_get_int64(*answered, "local_port").value_or(UDPC_PORT_UNSPEC));
    r.strm = static_cast<int>(op_ici_attr_get_int64(*answered, "strm_index").value_or(UDPC_STRM_INDEX_UNSPEC));
    return r;
}

// The udp process of a module, for white-box checks.
const UdpProcess* udp_process(Network& net, ObjId module) {
    auto* m = net.module(module);
    if (m == nullptr) return nullptr;
    return dynamic_cast<const UdpProcess*>(m->process(m->root()));
}
}  // namespace

TEST_CASE("the ephemeral port sequence is 256, 258, 260 and an explicit port is honoured") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<BindResult> binds;
    auto hooks = std::make_shared<AppHooks>();
    ObjId udp_mod = kInvalidObjId;
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process&) {
        // Three unspecified ports, then the quirks the reference leaves behind.
        binds.push_back(create_port(udp_mod, UDPC_PORT_UNSPEC));
        binds.push_back(create_port(udp_mod, UDPC_PORT_UNSPEC));
        binds.push_back(create_port(udp_mod, UDPC_PORT_UNSPEC));
        binds.push_back(create_port(udp_mod, 258));   // already taken by the second bind
        binds.push_back(create_port(udp_mod, 5000));  // free
        binds.push_back(create_port(udp_mod, 5000));  // now taken
    };
    register_test_models(net, "app", hooks);
    auto n = add_udp_node(net, "host", "10.0.0.1", "app", 0, /*with_ip=*/false);
    udp_mod = n.udp;

    REQUIRE(net.run_until(SimTime::from_seconds(2)));
    REQUIRE(binds.size() == 6);

    CHECK(binds[0].status == UDPC_IND_SUCCESS);
    CHECK(binds[1].status == UDPC_IND_SUCCESS);
    CHECK(binds[2].status == UDPC_IND_SUCCESS);
    CHECK(binds[3].status == UDPC_IND_EADDRINUSE);
    CHECK(binds[4].status == UDPC_IND_SUCCESS);
    CHECK(binds[5].status == UDPC_IND_EADDRINUSE);
    // An assigned port is never written back into the ICI: `local_port` still reads -1, so an
    // application that asks for any port cannot learn which one it got (spec section 4.3).
    CHECK(binds[0].port == UDPC_PORT_UNSPEC);
    CHECK(binds[4].port == 5000);  // an explicit port is of course still there

    // The port table shows the sequence: 256, 258, 260, then the explicit 5000. The refused
    // binds created nothing.
    const UdpProcess* p = udp_process(net, n.udp);
    REQUIRE(p != nullptr);
    REQUIRE(p->tcbs().size() == 4);
    CHECK(p->tcbs()[0].local_port == 256);
    CHECK(p->tcbs()[1].local_port == 258);
    CHECK(p->tcbs()[2].local_port == 260);
    CHECK(p->tcbs()[3].local_port == 5000);
    CHECK(p->tcb_from_port(257) == nullptr);

    // A "port in use" log entry was written for each refusal, and for nothing else.
    std::size_t refusals = 0;
    for (const auto& line : net.logs())
        if (line.find("already exists") != std::string::npos) ++refusals;
    CHECK(refusals == 2);
}

TEST_CASE("an unspecified stream index is discovered and written back") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    BindResult unspec, explicit_strm;
    auto hooks = std::make_shared<AppHooks>();
    ObjId udp_mod = kInvalidObjId;
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process&) {
        unspec = create_port(udp_mod, 4000, UDPC_STRM_INDEX_UNSPEC);
        explicit_strm = create_port(udp_mod, 4001, 0);
    };
    register_test_models(net, "app", hooks);
    auto n = add_udp_node(net, "host", "10.0.0.1", "app", 0, false);
    udp_mod = n.udp;
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    // The only stream from udp to the application is udp's output index 0.
    CHECK(unspec.status == UDPC_IND_SUCCESS);
    CHECK(unspec.strm == 0);
    const UdpProcess* p = udp_process(net, n.udp);
    REQUIRE(p != nullptr);
    REQUIRE(p->tcb_from_port(4000) != nullptr);
    CHECK(p->tcb_from_port(4000)->strm_index == 0);
    CHECK(p->tcb_from_port(4000)->app_objid == n.app);
    CHECK(p->tcb_from_port(4000)->inet_address_supported);
    CHECK(explicit_strm.status == UDPC_IND_SUCCESS);
}

// The port the counter hands out is one past the last port it *tested*, so the assigned port is
// itself never tested for being free. With low ports already bound by hand, an automatic
// assignment therefore collides with one of them and a second control block appears on the same
// port; since a lookup returns the first match, the second one can never receive anything.
// This is a defect of the reference model that a 1:1 rebuild has to keep.
TEST_CASE("an assigned port is never itself tested, so it can duplicate a bound port") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    std::vector<BindResult> binds;
    auto hooks = std::make_shared<AppHooks>();
    ObjId udp_mod = kInvalidObjId;
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process&) {
        // Take 256 and 257 by hand first: the counter then has to skip both.
        binds.push_back(create_port(udp_mod, 256));
        binds.push_back(create_port(udp_mod, 257));
        binds.push_back(create_port(udp_mod, UDPC_PORT_UNSPEC));
        binds.push_back(create_port(udp_mod, UDPC_PORT_UNSPEC));
    };
    register_test_models(net, "app", hooks);
    auto n = add_udp_node(net, "host", "10.0.0.1", "app", 0, false);
    udp_mod = n.udp;
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    REQUIRE(binds.size() == 4);
    CHECK(binds[0].status == UDPC_IND_SUCCESS);
    CHECK(binds[1].status == UDPC_IND_SUCCESS);
    const UdpProcess* p = udp_process(net, n.udp);
    REQUIRE(p != nullptr);
    REQUIRE(p->tcbs().size() == 4);
    CHECK(p->tcbs()[0].local_port == 256);
    CHECK(p->tcbs()[1].local_port == 257);
    // Counter 255 is free, so the scan stops at once and hands out 256 - already bound.
    CHECK(p->tcbs()[2].local_port == 256);
    CHECK(p->tcbs()[3].local_port == 259);  // 256 busy, 257 busy, 258 free -> 259
    // A datagram for port 256 reaches the first block, never the duplicate.
    CHECK(p->tcb_from_port(256) == &p->tcbs()[0]);
}

TEST_CASE("a scheduled CREATE_PORT still binds, it just has nobody to answer") {
    // The command is normally a forced remote interrupt, so that the caller can read `status`
    // back. Scheduled, there is no caller waiting and no live ICI to write into; the port must
    // still be bound rather than the command dropped.
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    auto hooks = std::make_shared<AppHooks>();
    ObjId udp_mod = kInvalidObjId;
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process&) {
        auto ici = op_ici_create(formats::udp_command_inet_name);
        REQUIRE(ici);
        (void)op_ici_attr_set_int64(*ici, "local_port", 6000);
        (void)op_ici_attr_set_int64(*ici, "strm_index", 0);
        (void)op_ici_attr_set_int64(*ici, "inet_support", 1);
        REQUIRE(op_ici_install(*ici));
        REQUIRE(op_intrpt_schedule_remote(SimTime::from_seconds(1.5), UDPC_COMMAND_CREATE_PORT, udp_mod));
    };
    register_test_models(net, "app", hooks);
    auto n = add_udp_node(net, "host", "10.0.0.1", "app", 0, false);
    udp_mod = n.udp;
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    const UdpProcess* p = udp_process(net, n.udp);
    REQUIRE(p != nullptr);
    REQUIRE(p->tcbs().size() == 1);
    CHECK(p->tcbs()[0].local_port == 6000);
    CHECK(net.errors().empty());
}

TEST_CASE("a v3 application gets IPv4 integers in its control block") {
    NetworkConfig cfg;
    Network net(cfg);
    REQUIRE(register_udp(net));

    BindResult r;
    auto hooks = std::make_shared<AppHooks>();
    ObjId udp_mod = kInvalidObjId;
    hooks->wake_at = SimTime::from_seconds(1);
    hooks->on_wake = [&](Process&) { r = create_port(udp_mod, 520, UDPC_STRM_INDEX_UNSPEC, /*inet=*/false); };
    register_test_models(net, "app", hooks);
    auto n = add_udp_node(net, "host", "10.0.0.1", "app", 0, false);
    udp_mod = n.udp;
    REQUIRE(net.run_until(SimTime::from_seconds(2)));

    CHECK(r.status == UDPC_IND_SUCCESS);
    const UdpProcess* p = udp_process(net, n.udp);
    REQUIRE(p != nullptr);
    REQUIRE(p->tcb_from_port(520) != nullptr);
    CHECK_FALSE(p->tcb_from_port(520)->inet_address_supported);
}
