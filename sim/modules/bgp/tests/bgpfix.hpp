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
#include "netlab/bgp/pipeline.hpp"
#include "netlab/bgp/rib.hpp"
#include "netlab/bgp/stats.hpp"
#include "netlab/process/kp.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/process.hpp"

namespace netlab::bgp::testing {

namespace netaddr = netlab::netaddr;
namespace rtesupport = netlab::rtesupport;
namespace process = netlab::process;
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

// ---- a speaker with peers, for the route pipelines ----------------------------------------------
// A LocalSystemInfo wired to a scripted IGP view, recording sinks and a settable clock. The
// hooks capture `this`, so the fixture is deliberately neither copyable nor movable.
class SpeakerFixture {
public:
    LocalSystemInfo local;
    rtesupport::PolicyEngine engine;
    IgpTable igp;
    Stats stats;
    SimTime clock{};
    std::vector<LocalSystemInfo::IpUpdate> ip_updates;
    std::vector<Ipv4Prefix> local_interfaces;
    std::vector<SimTime> mrai_events;
    std::size_t convergence_events = 0;

    SpeakerFixture(AsNumber as, std::string_view bgp_id) {
        local.as_number = as;
        local.my_bgp_identifier = a4(bgp_id);
        local.policy_engine = &engine;
        register_policy_callbacks(engine, local.policy_context());
        local.clock = [this] { return clock; };
        local.igp = igp.query();
        local.install_into_ip = [this](const LocalSystemInfo::IpUpdate& u) { ip_updates.push_back(u); };
        local.next_hop_reachable = [this](const Addr& a) {
            if (!a.is_valid) return false;
            return igp.query().at(a.family == AddrFamily::Ipv6 ? a.embedded_v4() : a.v4).found;
        };
        local.is_local_interface = [this](const MpPrefix& p) {
            if (p.family != AddrFamily::Ipv4) return false;
            for (const Ipv4Prefix& iface : local_interfaces) {
                if (iface.contains(p.v4)) return true;
            }
            return false;
        };
        local.convergence_hook = [this] { ++convergence_events; };
        local.loc_rib.set_convergence_hook([this] { ++convergence_events; });
    }
    SpeakerFixture(const SpeakerFixture&) = delete;
    SpeakerFixture& operator=(const SpeakerFixture&) = delete;

    // Re-reads the scripted IGP table into the query the speaker holds. Call it after add().
    void refresh_igp() {
        local.igp = igp.query();
        local.next_hop_reachable = [this](const Addr& a) {
            if (!a.is_valid) return false;
            return igp.query().at(a.family == AddrFamily::Ipv6 ? a.embedded_v4() : a.v4).found;
        };
    }

    struct PeerOpts {
        AsNumber remote_as = 65002;
        std::string address = "10.0.0.2";
        std::string update_source = "10.0.0.1";
        ConnState state = ConnState::Established;
        bool rr_client = false;
        bool cli_to_cli = true;
        bool next_hop_self = false;
        SendCommunity send_community = SendCommunity::None;
        double mrai = 30.0;
        int weight = 0;
    };

    ConnInfo& add_peer(const PeerOpts& o) {
        auto conn = std::make_shared<ConnInfo>();
        conn->local_info = &local;
        conn->adj_local_rib = &local.loc_rib;
        conn->neighbor_ip_address = nh(o.address);
        conn->neighbor_as_number = o.remote_as;
        conn->neighbor_bgp_id = a4(o.address);
        conn->bgp_connection_type = connection_type_set(local, o.remote_as);
        conn->update_source_addr = nh(o.update_source);
        conn->bgp_connection_state = o.state;
        conn->peer_id = static_cast<int>(local.conn_list.size());
        auto af = std::make_unique<ConnAddrFamilyInfo>();
        af->family = AddrFamily::Ipv4;
        af->mrai_timer_value = o.mrai;
        af->weight = o.weight;
        af->flags = send_community_flags(o.send_community);
        if (o.rr_client) af->flags |= BGPC_CONN_AF_FLAG_RR_CLIENT;
        if (o.cli_to_cli) af->flags |= BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL;
        if (o.next_hop_self) af->flags |= BGPC_CONN_AF_FLAG_NHS;
        conn->af_info_array[static_cast<std::size_t>(AddrFamily::Ipv4)] = std::move(af);
        conn->ensure_mrai_event = [this](SimTime at) { mrai_events.push_back(at); };
        local.conn_list.push_back(conn);
        return *conn;
    }

    void advance(double seconds) { clock = clock + sec(seconds); }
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
