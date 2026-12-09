#pragma once
// Test fixture for the routing core: a CommonRouteTable with recording statistic, log, error and
// redistribution sinks, a scriptable interface view and a deterministic uniform draw.
//
// Every piece of state lives in a heap-allocated `Data` and the sinks capture that pointer, so a
// fixture may be returned from a factory and moved without dangling any callback.
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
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
    explicit Fixture(bool ipv4 = true, bool ipv6 = false) : d_(std::make_unique<Data>()) {
        TableConfig cfg;
        cfg.ipv4_active = ipv4;
        cfg.ipv6_active = ipv6;
        cfg.node_name = "router";
        d_->table = std::make_unique<CommonRouteTable>(cfg);
        Data* d = d_.get();
        CommonRouteTable& t = *d_->table;
        t.set_clock([d] { return d->clock; });
        t.set_static_table(&d_->statics);
        t.set_stat_sink([d](TableStat s, double v) { d->stats.emplace_back(s, v); });
        t.set_log_sink([d](const LogEntry& e) { d->logs.push_back(e); });
        t.set_error_sink([d](std::string_view text) { d->errors.emplace_back(text); });
        t.set_convergence_hook([d](SimTime at, std::string_view r) { d->convg.emplace_back(at, std::string(r)); });
        t.set_redist_injector([d](process::ProHandle h, std::unique_ptr<RedistInfoPayload> p) {
            d->injected.push_back(Injected{h, p->redist_type, p->rte_table_entry});
            CommonRouteTable::redist_info_destroy(p.release());
        });
        IfaceView view;
        view.local_network_lookup = [d](const Address& a) { return lookup_in(*d, a); };
        view.exists = [d](std::int32_t i) { return d->ifaces.contains(i); };
        view.unnumbered = [d](std::int32_t i) {
            const auto it = d->ifaces.find(i);
            return it != d->ifaces.end() && it->second.unnumbered;
        };
        view.in_range = [d](std::int32_t i, const Address& a) {
            const auto it = d->ifaces.find(i);
            return it != d->ifaces.end() && a.family == Family::Ipv4 && it->second.prefix.contains(a.a4);
        };
        t.set_iface_view(view);
    }

    CommonRouteTable& table() { return *d_->table; }
    const CommonRouteTable& table() const { return *d_->table; }
    StaticRouteTable& statics() { return d_->statics; }
    PolicyEngine& policy() { return d_->policy; }

    // A locally connected network on interface `index`.
    void add_local(std::int32_t index, std::string_view net, unsigned len, bool unnumbered = false) {
        d_->ifaces[index] = Local{Ipv4Prefix{a4(net), len}, unnumbered};
    }
    PortInfo local_lookup(const Address& a) const { return lookup_in(*d_, a); }

    void advance(double seconds) { d_->clock = d_->clock + SimTime::from_seconds(seconds); }
    void set_time(double seconds) { d_->clock = SimTime::from_seconds(seconds); }
    SimTime now() const { return d_->clock; }

    // ---- recorded output ----------------------------------------------------------------------
    const std::vector<std::pair<TableStat, double>>& stats() const { return d_->stats; }
    const std::vector<LogEntry>& logs() const { return d_->logs; }
    const std::vector<std::string>& errors() const { return d_->errors; }
    const std::vector<Injected>& injected() const { return d_->injected; }
    const std::vector<std::pair<SimTime, std::string>>& convergence() const { return d_->convg; }

    std::size_t count(TableStat s) const {
        return static_cast<std::size_t>(
            std::count_if(d_->stats.begin(), d_->stats.end(), [s](const auto& p) { return p.first == s; }));
    }
    std::size_t count_log(LogKind k) const {
        return static_cast<std::size_t>(
            std::count_if(d_->logs.begin(), d_->logs.end(), [k](const LogEntry& e) { return e.kind == k; }));
    }
    double last(TableStat s) const {
        for (auto it = d_->stats.rbegin(); it != d_->stats.rend(); ++it) {
            if (it->first == s) return it->second;
        }
        return -1;
    }
    std::size_t count_type(RedistType t) const {
        return static_cast<std::size_t>(std::count_if(d_->injected.begin(), d_->injected.end(),
                                                      [t](const Injected& i) { return i.type == t; }));
    }
    void clear_records() {
        d_->stats.clear();
        d_->logs.clear();
        d_->errors.clear();
        d_->injected.clear();
        d_->convg.clear();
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
        return d_->table->add(req);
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
        return d_->table->add(req);
    }

    // ---- routing processes and the redistribution matrix ---------------------------------------
    static process::ProHandle handle(std::uint32_t slot) { return process::ProHandle{slot, slot, 1}; }
    void add_process(RouteProto p, std::uint32_t as, std::uint32_t slot) {
        d_->table->install_routing_process(routeproc_id(p, as), handle(slot));
    }
    void add_matrix(RouteProto target, RouteProto source, double metric = 1, std::uint32_t target_as = 0,
                    std::uint32_t source_as = 0, Family f = Family::Ipv4, std::int8_t bgp = kBgpNotBgp) {
        (void)d_->table->install_redist_matrix_entry(routeproc_id(target, target_as),
                                                     routeproc_id(source, source_as), metric, bgp, f, nullptr);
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
    struct Data {
        std::unique_ptr<CommonRouteTable> table;
        StaticRouteTable statics;
        PolicyEngine policy;
        std::map<std::int32_t, Local> ifaces;
        SimTime clock{};
        std::vector<std::pair<TableStat, double>> stats;
        std::vector<LogEntry> logs;
        std::vector<std::string> errors;
        std::vector<Injected> injected;
        std::vector<std::pair<SimTime, std::string>> convg;
    };
    static PortInfo lookup_in(const Data& d, const Address& a) {
        if (a.family != Family::Ipv4 || !a.valid()) return PortInfo{};
        for (const auto& [index, l] : d.ifaces) {
            if (!l.unnumbered && l.prefix.contains(a.a4)) return PortInfo{index, 0};
        }
        return PortInfo{};
    }
    std::unique_ptr<Data> d_;
};

}  // namespace netlab::rtesupport::testing
