// spec-bgp.md 3.2, 4.2 and acceptance tests 1-4: the shape of the two state machines.
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <set>

#include "bgpfix.hpp"
#include "netlab/bgp/processes.hpp"

using namespace netlab::bgp;
using namespace netlab::bgp::testing;

namespace {

std::size_t transitions_of(const process::FsmDef& d, std::string_view state) {
    return static_cast<std::size_t>(std::count_if(d.transitions.begin(), d.transitions.end(),
                                                  [state](const process::TransitionDef& t) {
                                                      return t.from == state;
                                                  }));
}

bool has_state(const process::FsmDef& d, std::string_view name) {
    return std::any_of(d.states.begin(), d.states.end(),
                       [name](const process::StateDef& s) { return s.name == name; });
}

}  // namespace

TEST_CASE("20.1 test 1 the speaker has 12 states and 25 transitions") {
    const process::FsmDef& d = Bgp::table();
    CHECK(d.model == "bgp");
    CHECK(d.states.size() == 12);
    CHECK(d.transitions.size() == 25);
    for (std::string_view name : {"Init", "Init_too", "Create_Connection", "Active", "Receive", "Data Arrival",
                                  "Update Message", "Open Indication", "Open Confirm", "Node failure",
                                  "Import_rte_table", "Disabled"}) {
        INFO(name);
        CHECK(has_state(d, name));
    }
    CHECK(transitions_of(d, "Init") == 3);
    CHECK(transitions_of(d, "Init_too") == 3);
    CHECK(transitions_of(d, "Create_Connection") == 1);
    CHECK(transitions_of(d, "Active") == 7);
    CHECK(transitions_of(d, "Receive") == 3);
    CHECK(transitions_of(d, "Data Arrival") == 1);
    CHECK(transitions_of(d, "Update Message") == 1);
    CHECK(transitions_of(d, "Open Indication") == 1);
    CHECK(transitions_of(d, "Open Confirm") == 1);
    CHECK(transitions_of(d, "Node failure") == 2);
    CHECK(transitions_of(d, "Import_rte_table") == 1);
    CHECK(transitions_of(d, "Disabled") == 1);
    // The five forced states of 3.
    const std::set<std::string> forced = {"Create_Connection", "Receive", "Data Arrival", "Update Message",
                                          "Open Indication", "Open Confirm"};
    for (const process::StateDef& s : d.states) {
        INFO(s.name);
        CHECK(s.forced == (forced.count(s.name) != 0));
    }
}

TEST_CASE("20.1 test 2 the per-peer FSM has 7 states and 17 transitions") {
    const process::FsmDef& d = BgpConn::table();
    CHECK(d.model == "bgp_conn");
    CHECK(d.states.size() == 7);
    CHECK(d.transitions.size() == 17);
    CHECK(transitions_of(d, "Init") == 1);
    CHECK(transitions_of(d, "IDLE") == 2);
    CHECK(transitions_of(d, "CONNECT") == 4);
    CHECK(transitions_of(d, "ACTIVE") == 3);
    CHECK(transitions_of(d, "OPEN_SENT") == 3);
    CHECK(transitions_of(d, "OPEN_CONFIRM") == 2);
    CHECK(transitions_of(d, "ESTABLISHED") == 2);
    // Init is the forced entry state and the only forced state.
    for (const process::StateDef& s : d.states) {
        INFO(s.name);
        CHECK(s.forced == (s.name == "Init"));
    }
    CHECK(d.initial == "Init");
}

TEST_CASE("20.1 test 3 the state enum values and the six printable names") {
    CHECK(static_cast<int>(ConnState::Idle) == 0);
    CHECK(static_cast<int>(ConnState::Connect) == 1);
    CHECK(static_cast<int>(ConnState::Active) == 2);
    CHECK(static_cast<int>(ConnState::OpenSent) == 3);
    CHECK(static_cast<int>(ConnState::OpenConfirm) == 4);
    CHECK(static_cast<int>(ConnState::Established) == 5);
    CHECK(conn_state_name(ConnState::Idle) == "IDLE");
    CHECK(conn_state_name(ConnState::Connect) == "CONNECT");
    CHECK(conn_state_name(ConnState::Active) == "ACTIVE");
    CHECK(conn_state_name(ConnState::OpenSent) == "OPEN SENT");
    CHECK(conn_state_name(ConnState::OpenConfirm) == "OPEN CONFIRM");
    CHECK(conn_state_name(ConnState::Established) == "ESTABLISHED");
    // Two of the six contain a space.
    std::size_t with_space = 0;
    for (int i = 0; i < 6; ++i) {
        if (conn_state_name(static_cast<ConnState>(i)).find(' ') != std::string_view::npos) ++with_space;
    }
    CHECK(with_space == 2);
    // The connection-type names.
    CHECK(conn_type_name(ConnType::None) == "NONE");
    CHECK(conn_type_name(ConnType::Ibgp) == "IBGP");
    CHECK(conn_type_name(ConnType::Ebgp) == "EBGP");
    CHECK(conn_type_name(ConnType::ConfedEbgp) == "CONFED_EBGP");
}

TEST_CASE("20.1 test 4 the per-peer FSM tests exactly 11 distinct condition expressions") {
    const process::FsmDef& d = BgpConn::table();
    std::set<std::string> conditions;
    for (const process::TransitionDef& t : d.transitions) {
        conditions.insert(t.condition.empty() ? std::string("<unconditional>") : t.condition);
    }
    // The unconditional Init transition plus the ten named conditions and `default`.
    CHECK(conditions.count("RESTART_OR_RECOVERY") == 1);
    CHECK(conditions.count("TCP_CONN_FAILURE") == 1);
    CHECK(conditions.count("TCP_CONN_ESTABLISHED") == 1);
    CHECK(conditions.count("CONNECT_RETRY_TIMER_EXPIRY") == 1);
    CHECK(conditions.count("ERROR_OR_MAX_RETRY") == 1);
    CHECK(conditions.count("ERROR_OR_TCP_ABORT") == 1);
    CHECK(conditions.count("KEEP_ALIVE") == 1);
    CHECK(conditions.count("OPEN") == 1);
    CHECK(conditions.count("ERROR") == 1);
    CHECK(conditions.count("NODE_FAILURE") == 1);
    CHECK(conditions.count("default") == 1);
    CHECK(conditions.size() == 12);  // the eleven above plus the unconditional Init edge
    // UPDATE, ACCEPTABILITY_FAILURE and OPEN_ACCEPTABLE appear in NO transition: the only
    // acceptability check the model performs is the AS-number comparison in OPEN_SENT's exit
    // executives (4.1).
    for (std::string_view unused : {"UPDATE", "ACCEPTABILITY_FAILURE", "OPEN_ACCEPTABLE"}) {
        INFO(unused);
        CHECK(std::none_of(d.transitions.begin(), d.transitions.end(),
                           [unused](const process::TransitionDef& t) { return t.condition == unused; }));
    }
}

TEST_CASE("4.2 the structural consequences of the per-peer table") {
    const process::FsmDef& d = BgpConn::table();
    const auto edge = [&d](std::string_view from, std::string_view cond) {
        return std::any_of(d.transitions.begin(), d.transitions.end(),
                           [from, cond](const process::TransitionDef& t) {
                               return t.from == from && t.condition == cond;
                           });
    };
    // ACTIVE has no ERROR transition at all.
    CHECK_FALSE(edge("ACTIVE", "ERROR"));
    CHECK_FALSE(edge("ACTIVE", "ERROR_OR_TCP_ABORT"));
    // ESTABLISHED leaves only on ERROR || TCP_ABORT, so a clean Closed falls through to default.
    CHECK(edge("ESTABLISHED", "ERROR_OR_TCP_ABORT"));
    CHECK(edge("ESTABLISHED", "default"));
    CHECK_FALSE(edge("ESTABLISHED", "TCP_CONN_FAILURE"));
    // OPEN_CONFIRM has NO default transition.
    CHECK_FALSE(edge("OPEN_CONFIRM", "default"));
    // IDLE is left only on RESTART || RECOVERY.
    CHECK(edge("IDLE", "RESTART_OR_RECOVERY"));
    CHECK(edge("IDLE", "default"));
    // There is no OPEN_SENT -> OPEN_CONFIRM via KEEPALIVE: only via OPEN.
    const auto to_open_confirm = std::count_if(d.transitions.begin(), d.transitions.end(),
                                               [](const process::TransitionDef& t) {
                                                   return t.to == "OPEN_CONFIRM";
                                               });
    CHECK(to_open_confirm == 1);
    CHECK(edge("OPEN_SENT", "OPEN"));
}

TEST_CASE("3.2 the speaker's condition order inside Active") {
    const process::FsmDef& d = Bgp::table();
    std::vector<std::string> order;
    for (const process::TransitionDef& t : d.transitions) {
        if (t.from == "Active") order.push_back(t.condition);
    }
    REQUIRE(order.size() == 7);
    // TCP_OPEN_IND wins over TCP_INTRPT, and TCP_PK_RCVD is the last resort.
    CHECK(order[0] == "TCP_OPEN_IND");
    CHECK(order[1] == "TCP_INTRPT");
    CHECK(order.back() == "TCP_PK_RCVD");
    // And inside Receive the three conditions are in the documented order.
    std::vector<std::string> recv;
    for (const process::TransitionDef& t : d.transitions) {
        if (t.from == "Receive") recv.push_back(t.condition);
    }
    CHECK(recv == std::vector<std::string>{"BGP_MESSAGE", "UPDATE_RCVD", "PROCESSING_DONE"});
}

TEST_CASE("19.1 both models are registered and both compile") {
    process::Network net(process::NetworkConfig{});
    register_models(net.models());
    const auto names = net.models().names();
    CHECK(std::find(names.begin(), names.end(), "bgp") != names.end());
    CHECK(std::find(names.begin(), names.end(), "bgp_conn") != names.end());
    // The FSM tables compile: the JSON export instantiates the model and walks the table.
    CHECK(net.model_json("bgp").has_value());
    CHECK(net.model_json("bgp_conn").has_value());
}

TEST_CASE("3 the speaker publishes the router-wide attributes and no ICI format of its own") {
    const process::FsmDef& d = Bgp::table();
    CHECK_FALSE(d.attributes.empty());
    const auto has = [&d](std::string_view name) {
        return std::any_of(d.attributes.begin(), d.attributes.end(),
                           [name](const process::AttrDef& a) { return a.name == name; });
    };
    CHECK(has("Start Time"));
    CHECK(has("Hold Timer"));
    CHECK(has("Keep Alive Timer"));
    CHECK(has("Connect Retry Timer"));
    CHECK(has("Failure Detection Mode"));
    // 1.2: BGP has no ICI format of its own. Only the four packet formats are registered.
    netlab::packet::FormatRegistry reg;
    REQUIRE(register_formats(reg));
    CHECK(reg.all().size() == 4);
    for (const auto& f : reg.all()) {
        INFO(f->name());
        CHECK(f->name().starts_with("bgp_"));
        CHECK(f->name().ends_with("_packet"));
    }
}
