// Model-file and CLI surface: the registry entries, the statistic name list, and the
// configuration round trip through the attribute tree.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>

#include "frnet.hpp"
#include "netlab/cli/registry.hpp"
#include "netlab/framerelay/access.hpp"
#include "netlab/framerelay/builder.hpp"
#include "netlab/framerelay/fr_switch.hpp"
#include "netlab/framerelay/models.hpp"
#include "netlab/process/json.hpp"

using namespace netlab::framerelay;
using namespace netlab::framerelay::testing;

void netlab_register_framerelay(netlab::cli::Registry& r);

namespace {

// `cli::Registry` is not copyable, so the fixture owns it and the tests borrow it.
struct Built {
    netlab::cli::Registry r;
    Built() { netlab_register_framerelay(r); }
};

}  // namespace

TEST_CASE("both process models are registered, with their attributes and statistics",
          "[framerelay][registration]") {
    Built built;
    const netlab::cli::Registry& r = built.r;
    CHECK(r.problems().empty());
    const auto* acc = r.find_process_model(kModelAccess);
    const auto* sw = r.find_process_model(kModelSwitch);
    REQUIRE(acc != nullptr);
    REQUIRE(sw != nullptr);
    CHECK(acc->provider == "netlab_framerelay");
    CHECK_FALSE(acc->attributes.empty());
    CHECK_FALSE(sw->attributes.empty());
    // The switch publishes the six thresholds and the buffer capacity by name.
    std::set<std::string> names;
    for (const auto& a : sw->attributes) names.insert(a.name);
    for (const char* want : {"Buffer Capacity (for each subqueue)", "Network action on DE bit",
                             "Enable congestion status", "Start discarding DE frames",
                             "Start discarding all frames", "Stop discarding all frames",
                             "Stop discarding DE frames", "Disable congestion status"}) {
        CHECK(names.count(want) == 1);
    }
    // The FSM table is exportable as JSON, which is what the diagram view and `netlab info
    // --fsm` read.
    REQUIRE(acc->fsm_json);
    REQUIRE(sw->fsm_json);
    CHECK(acc->fsm_json().find("fr_access") != std::string::npos);
    CHECK(sw->fsm_json().find("fr_switch") != std::string::npos);
    // No `netmodel::ProcessFactory`: an FSM process model cannot be instantiated by `netlab
    // run` yet, and claiming otherwise would make `netlab verify` lie. See the comment at the
    // top of src/registration.cpp.
    CHECK_FALSE(static_cast<bool>(acc->factory));
    CHECK_FALSE(static_cast<bool>(sw->factory));
}

TEST_CASE("the registered statistic names are exactly the module's own list",
          "[framerelay][registration]") {
    Built built;
    const netlab::cli::Registry& r = built.r;
    std::set<std::string> listed;
    for (const auto& e : r.statistics()) listed.insert(e.stat.name);
    for (std::string_view n : stat_name::pvc_names()) CHECK(listed.count(std::string(n)) == 1);
    for (std::string_view n : stat_name::global_names()) CHECK(listed.count(std::string(n)) == 1);
    for (std::string_view n : stat_name::cloud_names()) CHECK(listed.count(std::string(n)) == 1);
    // Seventeen per-PVC, twelve global, six cloud; two of the global ones are also registered by
    // the switch, so the set has 17 + 12 + 6 distinct names.
    CHECK(stat_name::pvc_names().size() == 17);
    CHECK(stat_name::global_names().size() == 12);
    CHECK(stat_name::cloud_names().size() == 6);
    std::set<std::string> all;
    for (std::string_view n : stat_name::pvc_names()) all.insert(std::string(n));
    for (std::string_view n : stat_name::global_names()) all.insert(std::string(n));
    for (std::string_view n : stat_name::cloud_names()) all.insert(std::string(n));
    CHECK(all.size() == 35);
    // There is no per-PVC drop count, DE-tagged count or queue size in the reference's set, and
    // there must not be one in ours either: a name we invented would break the comparison the
    // names exist for.
    for (const std::string& n : all) {
        const bool invented = n.find("Dropped") != std::string::npos && n.find("Cloud") == std::string::npos;
        CHECK_FALSE(invented);
    }
}

TEST_CASE("the node and link models go into a model file", "[framerelay][registration]") {
    Built built;
    const netlab::cli::Registry& r = built.r;
    REQUIRE(r.find_node_model("fr_access_node") != nullptr);
    REQUIRE(r.find_node_model("fr_switch_node") != nullptr);
    const netlab::model::NodeModel acc = r.find_node_model("fr_access_node")->make();
    REQUIRE(acc.modules.size() == 1);
    CHECK(acc.modules[0].process_model == kModelAccess);
    CHECK(acc.modules[0].kind == netlab::model::ModuleKind::Queue);

    // The six shipped link types, with the rates the reference gives them.
    for (const auto& [name, rate] : std::vector<std::pair<const char*, double>>{
             {"FR_DS0", kRateDs0}, {"FR_DS1", kRateT1}, {"FR_T1", kRateT1},
             {"FR_E1", kRateE1},   {"FR_E3", kRateE3},  {"FR_T3", kRateT3}}) {
        const auto* info = r.find_link_model(name);
        REQUIRE(info != nullptr);
        const netlab::model::LinkModel m = info->make();
        CHECK(m.rate_bps == rate);
        CHECK(m.kind == netlab::model::LinkKind::PointToPoint);
        // The reference's FR links carry a DLC Identifier attribute, default auto-assign.
        REQUIRE(m.attributes.size() == 1);
        CHECK(m.attributes[0].name == "DLC Identifier");
        CHECK(m.attributes[0].default_value.i == kDlciAutoAssign);
    }
    CHECK(link_rate("FR_T1").value_or(0) == kRateT1);
    CHECK_FALSE(link_rate("FR_OC3").has_value());
}

TEST_CASE("the switch configuration survives a round trip through the attribute tree",
          "[framerelay][registration]") {
    // The attribute accessors resolve against the running simulation's context, so the only
    // honest way to check the round trip is to let the model read its own tree in `init` and
    // then look at what it got.
    Net net;
    SwitchConfig cfg;
    cfg.port_count = 3;
    cfg.buffer_capacity_bits = 123'456;
    cfg.network_action_on_de = false;
    cfg.thresholds.enable_congestion = 0.65;
    cfg.thresholds.start_discarding_de = 0.75;
    cfg.thresholds.start_discarding_all = 0.85;
    cfg.thresholds.stop_discarding_all = 0.6;
    cfg.thresholds.stop_discarding_de = 0.55;
    cfg.thresholds.disable_congestion = 0.45;
    cfg.default_rate_bps = kRateE1;
    cfg.port_rate_bps = {kRateT1, kRateE1, kRateDs0};
    cfg.table = {{0, 16, 1, 100}, {1, 100, 0, 16}, {2, 500, 0, 17}};
    cfg.cloud_statistics = false;
    REQUIRE(net.add_switch("s", cfg) != kInvalidObjId);
    REQUIRE(net.run(sec(0.001)));

    const FrSwitch* p = net.switch_process("s");
    REQUIRE(p != nullptr);
    const SwitchConfig& back = p->config();
    CHECK(back.port_count == 3);
    CHECK(back.buffer_capacity_bits == 123'456);
    CHECK_FALSE(back.network_action_on_de);
    CHECK(back.thresholds.enable_congestion == 0.65);
    CHECK(back.thresholds.start_discarding_de == 0.75);
    CHECK(back.thresholds.start_discarding_all == 0.85);
    CHECK(back.thresholds.stop_discarding_all == 0.6);
    CHECK(back.thresholds.stop_discarding_de == 0.55);
    CHECK(back.thresholds.disable_congestion == 0.45);
    CHECK(back.default_rate_bps == kRateE1);
    CHECK(back.port_rate_bps == cfg.port_rate_bps);
    CHECK_FALSE(back.cloud_statistics);
    REQUIRE(back.table.size() == 3);
    for (std::size_t k = 0; k < 3; ++k) {
        CHECK(back.table[k].in_port == cfg.table[k].in_port);
        CHECK(back.table[k].in_dlci == cfg.table[k].in_dlci);
        CHECK(back.table[k].out_port == cfg.table[k].out_port);
        CHECK(back.table[k].out_dlci == cfg.table[k].out_dlci);
    }
}

TEST_CASE("the access configuration survives a round trip too", "[framerelay][registration]") {
    Net net;
    AccessConfig cfg;
    AccessPvc p0;
    p0.dlci = 20;
    p0.port = 0;
    p0.rate = PvcRate{64'000, 8000, 4000};
    p0.name = "first";
    AccessPvc p1;
    p1.dlci = 21;
    p1.port = 1;
    p1.rate = PvcRate{128'000, 16'000, 0};
    p1.name = "second";
    p1.traffic_shaping = true;
    p1.shaping_queue_frames = 12;
    p1.byte_increment = 900;
    p1.traffic_limit = 1800;
    cfg.pvcs = {p0, p1};
    cfg.port_rate_bps = {kRateT1, kRateE1};
    cfg.default_rate_bps = kRateT1;
    cfg.max_frame_octets = 4096;
    cfg.snap_encapsulation = true;
    cfg.pvc_statistic_limit = 8;
    REQUIRE(net.add_access("a", cfg, 2).fr != kInvalidObjId);
    REQUIRE(net.run(sec(0.001)));

    const FrAccess* proc = net.access_process("a");
    REQUIRE(proc != nullptr);
    const AccessConfig& back = proc->config();
    CHECK(back.max_frame_octets == 4096);
    CHECK(back.snap_encapsulation);
    CHECK(back.pvc_statistic_limit == 8);
    CHECK(back.port_rate_bps == cfg.port_rate_bps);
    REQUIRE(back.pvcs.size() == 2);
    CHECK(back.pvcs[0].dlci == 20);
    CHECK(back.pvcs[0].name == "first");
    CHECK(back.pvcs[0].rate.cir_bps == 64'000);
    CHECK(back.pvcs[0].rate.bc_bits == 8000);
    CHECK(back.pvcs[0].rate.be_bits == 4000);
    CHECK_FALSE(back.pvcs[0].traffic_shaping);
    CHECK(back.pvcs[1].dlci == 21);
    CHECK(back.pvcs[1].port == 1);
    CHECK(back.pvcs[1].traffic_shaping);
    CHECK(back.pvcs[1].shaping_queue_frames == 12);
    CHECK(back.pvcs[1].byte_increment == 900);
    CHECK(back.pvcs[1].traffic_limit == 1800);
    // And the per-PVC statistics were registered under the reference's names, dimensioned by
    // the PVC index, for both PVCs.
    for (std::int32_t k = 0; k < 2; ++k) {
        for (std::string_view name : stat_name::pvc_names()) {
            INFO(name << " [" << k << "]");
            CHECK(net.network().local_stat(net.access("a").fr, name, k) != nullptr);
        }
    }
}

TEST_CASE("register_models is idempotent and registers both models and all three formats",
          "[framerelay][registration]") {
    netlab::process::Network net({});
    register_models(net);
    const std::size_t models = net.models().names().size();
    const std::size_t formats = net.formats().all().size();
    register_models(net);
    CHECK(net.models().names().size() == models);
    CHECK(net.formats().all().size() == formats);
    CHECK(net.models().find(kModelAccess) != nullptr);
    CHECK(net.models().find(kModelSwitch) != nullptr);
    CHECK(net.formats().find(fmt_name::kFrFrame) != nullptr);
    CHECK(net.formats().find(fmt_name::kFrInd) != nullptr);
    CHECK(net.formats().find(fmt_name::kFrReq) != nullptr);
}

TEST_CASE("the builder refuses a zero-delay link between two partitions",
          "[framerelay][registration]") {
    netlab::process::Network net({1, 2, 1, netlab::SimTime{}});
    Builder b(net);
    AccessConfig ca;
    ca.pvcs = {[] {
        AccessPvc p;
        p.dlci = 16;
        return p;
    }()};
    SwitchConfig cs;
    cs.port_count = 1;
    const auto a = b.add_access("a", ca, 1, 0);
    const auto s = b.add_switch("s", cs, 1);
    // Different partitions need a positive delay: it is the kernel's lookahead.
    CHECK_FALSE(b.link(a, 0, s, 0, netlab::SimTime{}));
    CHECK(b.link(a, 0, s, 0, netlab::SimTime::from_us(100)));
    // A port the module does not have is refused rather than silently mapped.
    CHECK_FALSE(b.link(a, 7, s, 0, netlab::SimTime::from_us(100)));
    CHECK(b.stream_of(a, 0).value_or(-1) == 1);  // access: port p is stream p + 1
    CHECK(b.stream_of(s, 0).value_or(-1) == 0);  // switch: port p is stream p
}
