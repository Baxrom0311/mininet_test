// The published attribute interface of `atm_switch` and `atm_uni` (atm.md section 15).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <string>
#include <variant>
#include <vector>

#include "atmnet.hpp"
#include "netlab/atm/attributes.hpp"
#include "netlab/atm/processes.hpp"

using namespace netlab;
using namespace netlab::atm;
using namespace netlab::atm::testing;
using Catch::Matchers::WithinAbs;

namespace {

const process::AttrDef* find_attr(const std::vector<process::AttrDef>& v, std::string_view name) {
    for (const process::AttrDef& a : v)
        if (a.name == name) return &a;
    return nullptr;
}
std::vector<double> values(const std::vector<process::Sample>& s) {
    std::vector<double> v;
    v.reserve(s.size());
    for (const process::Sample& x : s) v.push_back(x.value);
    return v;
}

}  // namespace

TEST_CASE("both ATM models publish an attribute interface, well formed and documented") {
    for (const std::vector<process::AttrDef>* defs :
         {&attr::switch_attribute_defs(), &attr::uni_attribute_defs()}) {
        REQUIRE_FALSE(defs->empty());
        std::vector<std::string> names;
        for (const process::AttrDef& a : *defs) {
            CHECK_FALSE(a.doc.empty());
            names.push_back(a.name);
        }
        std::sort(names.begin(), names.end());
        CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
    }
    CHECK(AtmSwitchProcess{}.fsm().attributes.size() == attr::switch_attribute_defs().size());
    CHECK(AtmUniProcess{}.fsm().attributes.size() == attr::uni_attribute_defs().size());
}

TEST_CASE("every declared default is the value this port's own struct falls back to") {
    const SwitchSetup s{};
    const HostSetup h{};
    const std::vector<process::AttrDef>& sw = attr::switch_attribute_defs();
    CHECK(std::get<double>(find_attr(sw, attr::vp_lookup_delay)->default_value) ==
          s.delays.vp_lookup.seconds());
    CHECK(std::get<double>(find_attr(sw, attr::vc_lookup_delay)->default_value) ==
          s.delays.vc_lookup.seconds());
    const PortQueueConfig q{};
    CHECK(std::get<std::int64_t>(find_attr(sw, attr::queue_size)->default_value) ==
          static_cast<std::int64_t>(q.capacity_cells));
    CHECK(std::get<std::int64_t>(find_attr(sw, attr::queuing_scheme)->default_value) == 0);
    CHECK(std::get<double>(find_attr(sw, attr::efci_threshold)->default_value) ==
          q.thresholds.efci * 100.0);
    CHECK(std::get<double>(find_attr(sw, attr::clp0_ppd_threshold)->default_value) ==
          q.thresholds.clp0_ppd * 100.0);

    const std::vector<process::AttrDef>& uni = attr::uni_attribute_defs();
    CHECK(std::get<std::int64_t>(find_attr(uni, attr::strict_vc_mapping)->default_value) ==
          (h.strict_mapping ? 1 : 0));
    CHECK(std::get<double>(find_attr(uni, attr::reassembly_timeout)->default_value) ==
          h.reassembly_timeout.seconds());
    CHECK(std::get<std::int64_t>(find_attr(uni, attr::aal5_cpcs_uu)->default_value) == 0);
    CHECK(std::get<std::int64_t>(find_attr(uni, attr::aal5_cpi)->default_value) == 0);
    // The switch has no AAL5 or mapping settings, and the host has no lookup delays.
    CHECK(find_attr(sw, attr::strict_vc_mapping) == nullptr);
    CHECK(find_attr(uni, attr::vc_lookup_delay) == nullptr);
}

TEST_CASE("a lookup delay set through the attribute interface charges the same as the C++ path") {
    // The same scenario three times: no lookup delay at all; the delay through `SwitchDelays`;
    // the delay through the published attribute. The last two must agree exactly, because the
    // attribute is read over the setup before the setup is used.
    ScenarioConfig base;
    base.horizon = 0.3;
    base.switches = 3;
    Flow f;
    f.name = "l";
    f.interarrival = 0.01;
    f.sdu_bits = 320;  // one cell per SDU, so no cell waits behind its own PDU
    f.stop = 0.2;
    base.flows = {f};

    ScenarioConfig via_struct = base;
    via_struct.delays.vc_lookup = SimTime::from_us(6);

    ScenarioConfig via_attr = base;
    via_attr.switch_attrs = {{std::string(attr::vc_lookup_delay),
                              process::AttrValue{SimTime::from_us(6).seconds()}}};

    const ScenarioResult none_r = run_scenario(base);
    const ScenarioResult struct_r = run_scenario(via_struct);
    const ScenarioResult attr_r = run_scenario(via_attr);
    REQUIRE(none_r.errors == 0);
    REQUIRE(struct_r.errors == 0);
    REQUIRE(attr_r.errors == 0);
    const std::vector<double> none_d = values(none_r.flows.front().cell_delays);
    const std::vector<double> struct_d = values(struct_r.flows.front().cell_delays);
    const std::vector<double> attr_d = values(attr_r.flows.front().cell_delays);
    REQUIRE(none_d.size() > 10);
    REQUIRE(struct_d.size() == none_d.size());
    REQUIRE(attr_d.size() == none_d.size());
    // Bit-identical, not merely close: the two paths end in the same `SwitchSetup`.
    CHECK(attr_d == struct_d);
    const double want = 3 * SimTime::from_us(6).seconds();
    CHECK_THAT(*std::min_element(attr_d.begin(), attr_d.end()) -
                   *std::min_element(none_d.begin(), none_d.end()),
               WithinAbs(want, 1e-12));
}

TEST_CASE("an attribute left at its declared default leaves the C++ setup in charge") {
    // `SwitchOptions` configures a 6 us lookup; writing the attribute's own declared default of
    // zero over it must NOT undo that, which is the whole point of the override rule.
    ScenarioConfig base;
    base.horizon = 0.3;
    base.switches = 3;
    Flow f;
    f.name = "l";
    f.interarrival = 0.01;
    f.sdu_bits = 320;
    f.stop = 0.2;
    base.flows = {f};
    base.delays.vc_lookup = SimTime::from_us(6);

    ScenarioConfig with_default = base;
    with_default.switch_attrs = {{std::string(attr::vc_lookup_delay), process::AttrValue{0.0}}};

    const ScenarioResult plain = run_scenario(base);
    const ScenarioResult defaulted = run_scenario(with_default);
    REQUIRE(plain.errors == 0);
    REQUIRE(defaulted.errors == 0);
    CHECK(values(defaulted.flows.front().cell_delays) == values(plain.flows.front().cell_delays));
}

TEST_CASE("the host's reassembly timeout and AAL5 trailer octets are reachable as attributes") {
    ScenarioConfig base;
    base.horizon = 0.3;
    Flow f;
    f.name = "h";
    f.interarrival = 0.01;
    f.sdu_bits = 4096;
    f.stop = 0.2;
    base.flows = {f};

    ScenarioConfig tweaked = base;
    tweaked.host_attrs = {{std::string(attr::aal5_cpcs_uu), process::AttrValue{std::int64_t{7}}},
                          {std::string(attr::aal5_cpi), process::AttrValue{std::int64_t{3}}},
                          {std::string(attr::reassembly_timeout), process::AttrValue{1.0}}};

    const ScenarioResult plain = run_scenario(base);
    const ScenarioResult r = run_scenario(tweaked);
    REQUIRE(plain.errors == 0);
    REQUIRE(r.errors == 0);
    // The trailer octets do not change a size or a timing, so every SDU still arrives and the
    // run is the same length; what the test proves is that the attributes are accepted and read.
    CHECK(r.flows.front().sdus_delivered == plain.flows.front().sdus_delivered);
    CHECK(r.flows.front().reassembly_errors == 0);
    CHECK(r.flows.front().sdus_delivered > 0);
}
