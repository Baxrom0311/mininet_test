#pragma once
// Test fixture for the routing core: a CommonRouteTable with recording statistic, log, error and
// redistribution sinks, a scriptable interface view and a deterministic uniform draw.
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "netlab/rng/generator.hpp"
#include "netlab/rtesupport/connected.hpp"
#include "netlab/rtesupport/otable.hpp"
#include "netlab/rtesupport/policy.hpp"
#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport::testing {

using netaddr::Ipv4Address;
using netaddr::Ipv4Prefix;

inline Ipv4Address a4(std::string_view s) { return *Ipv4Address::parse(s); }
inline Prefix p4(std::string_view net, unsigned len) { return Prefix::v4(Ipv4Prefix{a4(net), len}); }
inline Address h4(std::string_view s) { return Address::v4(a4(s)); }
inline Prefix p6(std::string_view net, unsigned len) {
    return Prefix::v6(netaddr::Ipv6Prefix{*netaddr::Ipv6Address::parse(net), len});
}
inline Address h6(std::string_view s) { return Address::v6(*netaddr::Ipv6Address::parse(s)); }

struct Injected {
    process::ProHandle target{};
    RedistType type = RedistType::Add;
    RouteEntry entry{};
};

class Fixture {
public:
    explicit Fixture(bool ipv4 = true, bool ipv6 = false) {
        TableConfig cfg;
        cfg.ipv4_active = ipv4;
        cfg.ipv6_active = ipv6;
        cfg.node_name = "router";
        table_ = std::make_unique<CommonRouteTable>(cfg);
        table_->set_clock([this] { return clock_; });
        table_->set_static_table(&statics_);
        table_->set_stat_sink([this](TableStat s, double v) { stats_.emplace_back(s, v); });
        table_->set_log_sink([this](const LogEntry& e) { logs_.push_back(e); });
        table_->set_error_sink([this](std::string_view t) { errors_.emplace_back(t); });
        table_->set_convergence_hook([this](SimTime t, std::string_view r) { convg_.emplace_back(t, std::string(r)); });
        table_->set_redist_injector([this](process::ProHandle h, std::unique_ptr<RedistInfoPayload> p) {
            injected_.push_back(Injected{h, p->redist_type, p->rte_table_entry});
            CommonRouteTable::redist_info_destroy(p.release());
        });
        IfaceView view;
        view.local_network_lookup = [this](const Address& a) { return local_lookup(a); };
        view.exists = [this](std::int32_t i) { return ifaces_.contains(i); };
        view.unnumbered = [this](std::int32_t i) {
            const auto it = ifaces_.find(i);
            return it != ifaces_.end() && it->second.unnumbered;
        };
        view.in_range = [this](std::int32_t i, const Address& a) {
            const auto it = ifaces_.find(i);
            return it != ifaces_.end() && a.family == Family::Ipv4 && it->second.prefix.contains(a.a4);
        };
        table_->set_iface_view(view);
    }

    CommonRouteTable& table() { return *table_; }
    StaticRouteTable& statics() { return statics_; }
    PolicyEngine& policy() { return policy_; }

    // A locally connected network on interface `index`.
    void add_local(std::int32_t index, std::string_view net, unsigned len, bool unnumbered = false) {
        ifaces_[index] = Local{Ipv4Prefix{a4(net), len}, unnumbered};
    }
    PortInfo local_lookup(const Address& a) const {
        if (a.family != Family::Ipv4 || !a.valid()) return PortInfo{};
        for (const auto& [index, l] : ifaces_) {
            if (!l.unnumbered && l.prefix.contains(a.a4)) return PortInfo{index, 0};
        }
        return PortInfo{};
    }

    void advance(double seconds) { clock_ = clock_ + SimTime::from_seconds(seconds); }
    void set_time(double seconds) { clock_ = SimTime::from_seconds(seconds); }
    SimTime now() const { return clock_; }

    // ---- recorded output ----------------------------------------------------------------------
    const std::vector<std::pair<TableStat, double>>& stats() const { return stats_; }
    const std::vector<LogEntry>& logs() const { return logs_; }
    const std::vector<std::string>& errors() const { return errors_; }
    const std::vector<Injected>& injected() const { return injected_; }
    const std::vector<std::pair<SimTime, std::string>>& convergence() const { return convg_; }

    std::size_t count(TableStat s) const {
        return static_cast<std::size_t>(
            std::count_if(stats_.begin(), stats_.end(), [s](const auto& p) { return p.first == s; }));
    }
    std::size_t count_log(LogKind k) const {
        return static_cast<std::size_t>(
            std::count_if(logs_.begin(), logs_.end(), [k](const LogEntry& e) { return e.kind == k; }));
    }
    double last(TableStat s) const {
        for (auto it = stats_.rbegin(); it != stats_.rend(); ++it) {
            if (it->first == s) return it->second;
        }
        return -1;
    }
    std::size_t count_type(RedistType t) const {
        return static_cast<std::size_t>(
            std::count_if(injected_.begin(), injected_.end(), [t](const Injected& i) { return i.type == t; }));
    }
    void clear_records() {
        stats_.clear();
        logs_.clear();
        errors_.clear();
        injected_.clear();
        convg_.clear();
    }

    // ---- insertion helpers --------------------------------------------------------------------
    AddResult install(const Prefix& p, const Address& hop, RouteProto proto, std::int64_t dist, double metric = 1,
                      std::uint32_t as = 0, const void* src_obj = nullptr) {
        AddRequest req;
        req.prefix = p;
        req.next_hop = hop;
        req.port = local_lookup(hop);
        req.metric = metric;
        req.proto = routeproc_id(proto, as);
        req.admin_distance = dist;
        req.src_obj = src_obj;
        if (!req.port.defined()) req.opt.indirect_next_hop = false;
        return table_->add(req);
    }
    AddResult install_indirect(const Prefix& p, const Address& hop, RouteProto proto, std::int64_t dist,
                               double metric = 1, std::int32_t iface = 0, std::uint32_t as = 0) {
        AddRequest req;
        req.prefix = p;
        req.next_hop = hop;
        req.port = PortInfo{iface, 0};
        req.metric = metric;
        req.proto = routeproc_id(proto, as);
        req.admin_distance = dist;
        req.opt.indirect_next_hop = true;
        return table_->add(req);
    }

    // ---- routing processes and the redistribution matrix ---------------------------------------
    static process::ProHandle handle(std::uint32_t slot) {
        return process::ProHandle{slot, slot, 1};
    }
    void add_process(RouteProto p, std::uint32_t as, std::uint32_t slot) {
        table_->install_routing_process(routeproc_id(p, as), handle(slot));
    }
    void add_matrix(RouteProto target, RouteProto source, double metric = 1, std::uint32_t target_as = 0,
                    std::uint32_t source_as = 0, Family f = Family::Ipv4,
                    std::int8_t bgp = kBgpNotBgp) {
        (void)table_->install_redist_matrix_entry(routeproc_id(target, target_as), routeproc_id(source, source_as),
                                                  metric, bgp, f, nullptr);
    }

    // A fixed uniform draw: `frac` of the limit.
    static Uniform fixed(double frac) {
        return [frac](double limit) { return frac * limit; };
    }
    static Uniform from_rng(rng::Rng& r) {
        return [&r](double limit) { return r.uniform01() * limit; };
    }

private:
    struct Local {
        Ipv4Prefix prefix{};
        bool unnumbered = false;
    };
    std::unique_ptr<CommonRouteTable> table_;
    StaticRouteTable statics_;
    PolicyEngine policy_;
    std::map<std::int32_t, Local> ifaces_;
    SimTime clock_{};
    std::vector<std::pair<TableStat, double>> stats_;
    std::vector<LogEntry> logs_;
    std::vector<std::string> errors_;
    std::vector<Injected> injected_;
    std::vector<std::pair<SimTime, std::string>> convg_;
};

}  // namespace netlab::rtesupport::testing
