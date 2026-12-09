#pragma once
// Shared test helpers for the bgp module: address and prefix shorthands, path-attribute and
// route-entry builders, and a one-module harness that runs a lambda inside a real process
// invocation so the KP-based builders of `formats.hpp` can be driven without a topology.
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "netlab/bgp/attrs.hpp"
#include "netlab/bgp/decision.hpp"
#include "netlab/bgp/formats.hpp"
#include "netlab/bgp/rib.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::bgp::testing {

namespace netaddr = netlab::netaddr;
using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

inline SimTime sec(double s) { return SimTime::from_seconds(s); }

inline Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }
inline Ipv4Prefix p4(std::string_view s) { return *Ipv4Prefix::parse(s); }
inline MpPrefix mp(std::string_view s) { return MpPrefix::of(p4(s)); }
inline Addr nh(std::string_view s) { return Addr::v4_of(a4(s)); }

// A path-attribute block with the usual defaults plus whatever the caller overrides.
inline std::shared_ptr<PathAttrs> attrs_of(PathOrigin origin = PathOrigin::Igp) {
    return std::make_shared<PathAttrs>(default_path_attrs_create(origin));
}

// One AS_SEQUENCE segment holding `as_numbers` in the given order (index 0 is the most recently
// prepended AS, i.e. the nearest neighbour).
inline std::shared_ptr<PathAttrs> attrs_with_path(std::vector<AsNumber> as_numbers,
                                                  PathOrigin origin = PathOrigin::Igp) {
    auto a = attrs_of(origin);
    a->as_path_list.assign(1, PathSegment{PathSegType::AsSequence, std::move(as_numbers)});
    a->as_path_length = static_cast<int>(a->as_path_list.front().segment_length());
    return a;
}

struct EntryOpts {
    std::string prefix = "10.0.0.0/24";
    std::shared_ptr<PathAttrs> attrs = nullptr;
    int weight = BGPC_DEFAULT_LOCAL_RTE_WEIGHT;
    int degree = BGPC_DEFAULT_DEGREE_OF_PREF;
    int peer_id = BGPC_INITIAL_PEER_ID;
    int admin = BGPC_DEFAULT_EBGP_ADMIN_WEIGHT;
    std::string advertiser_id = "0.0.0.0";
    AsNumber advertiser_as = BGPC_DEFAULT_AS_NUMBER;
    NeighborType neighbor_type = NeighborType::None;
};

inline RteEntryPtr entry(EntryOpts o) {
    auto a = o.attrs ? o.attrs : attrs_of();
    auto e = rte_entry_create(mp(o.prefix), std::move(a), o.peer_id, o.admin);
    e->weight = o.weight;
    e->degree_of_preference = o.degree;
    e->advertising_rtr_bgp_id = a4(o.advertiser_id);
    e->advertising_rtr_as_number = o.advertiser_as;
    e->advertising_neighbor_type = o.neighbor_type;
    return e;
}

// A scripted IGP view: a list of (prefix, least cost, source is BGP, first hop).
class IgpTable {
public:
    struct Row {
        Ipv4Prefix prefix{};
        double least_cost = 1;
        bool source_is_bgp = false;
        Ipv4Address first_hop{};
    };
    void add(std::string_view prefix, double cost, bool bgp = false, std::string_view first_hop = "0.0.0.0") {
        rows_.push_back(Row{p4(prefix), cost, bgp, a4(first_hop)});
    }
    IgpMetricQuery query() const {
        const std::vector<Row>* rows = &rows_;
        IgpMetricQuery q;
        q.lookup = [rows](Ipv4Address a) {
            IgpMetricQuery::Entry best;
            unsigned best_len = 0;
            for (const Row& r : *rows) {
                if (!r.prefix.contains(a)) continue;
                if (best.found && r.prefix.length() < best_len) continue;
                best = IgpMetricQuery::Entry{true, r.least_cost, r.source_is_bgp, r.first_hop};
                best_len = r.prefix.length();
            }
            return best;
        };
        return q;
    }

private:
    std::vector<Row> rows_;
};

// ---- the one-module KP harness ------------------------------------------------------------------
// A process whose begsim interrupt runs the stored body, so a test can call the op_* based
// builders of formats.hpp with a real process context.
class BodyProcess final : public process::Process {
public:
    explicit BodyProcess(std::shared_ptr<std::function<void()>> body) : body_(std::move(body)) {
        def_.model = "bgp_test_body";
        def_.initial = "run";
        // A FORCED state, so the body runs on the first invocation. An unforced state's exit
        // executive would only run when a second interrupt arrived, and every CHECK inside the
        // body would be silently skipped.
        def_.states = {{"run", true, "body", "", ""}, {"idle", false, "", "", ""}};
        def_.transitions = {{"run", "idle", "", "", "tr_0"}, {"idle", "idle", "", "", "tr_1"}};
        def_.intrpts.begsim = true;
    }
    const process::FsmDef& fsm() const override { return def_; }
    void bind(process::Binder& b) override { b.exec("body", &BodyProcess::run); }

    // How many bodies have run, so a harness can prove the body was entered.
    static std::size_t& runs() {
        static std::size_t n = 0;
        return n;
    }

private:
    void run() {
        ++runs();
        if (body_ && *body_) (*body_)();
    }
    std::shared_ptr<std::function<void()>> body_;
    process::FsmDef def_;
};

// Runs `body` once inside a process invocation at simulation time 0.
inline void in_process(const std::function<void()>& body) {
    process::Network net(process::NetworkConfig{});
    (void)register_formats(net.formats());
    auto holder = std::make_shared<std::function<void()>>(body);
    (void)net.models().add("bgp_test_body",
                           [holder] { return std::unique_ptr<process::Process>(std::make_unique<BodyProcess>(holder)); });
    const process::ObjId node = *net.add_node("n");
    process::ModuleAttrs attrs;
    attrs.process_model = "bgp_test_body";
    (void)net.add_module(node, "bgp", process::ModuleKind::Processor, attrs);
    const std::size_t before = BodyProcess::runs();
    (void)net.run_until(sec(1));
    // If the body never ran, every CHECK inside it was skipped and the test proved nothing.
    if (BodyProcess::runs() == before) std::abort();
}

}  // namespace netlab::bgp::testing
