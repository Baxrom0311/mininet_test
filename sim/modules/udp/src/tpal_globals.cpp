#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include "netlab/udp/formats.hpp"
#include "netlab/udp/tpal.hpp"
#include "netlab/udp/udp.hpp"

namespace netlab::udp {

// ---- TpalGlobals -------------------------------------------------------------------------------
//
// Visibility rule: a reader at simulation time T sees exactly the entries written at a time
// strictly before T. Partitions may execute events of the same simulation time concurrently, so
// an entry written at T is not reliably in place when another partition reads at T; hiding it
// makes the answer a function of simulation time alone. Entries published before the run carry
// kTpalStaticEntry and are always visible.

namespace {
bool visible(SimTime written, SimTime at) { return written < at; }
// Does this factory build one of our own process models? One instance is cheap to build and
// tells a second register_udp on the same Network from another module holding the name.
template <class T>
bool factory_makes(const process::ProcessFactory& f) {
    auto p = f();
    return dynamic_cast<const T*>(p.get()) != nullptr;
}
}  // namespace

TpalGlobals::AddrResult TpalGlobals::register_address(TpalAddress e, SimTime at) {
    std::lock_guard lk(mu_);
    e.written = at;
    const std::string name = e.tpal_addr;
    if (auto it = addrs_.find(name); it != addrs_.end()) {
        if (it->second.tpal_module != e.tpal_module) return AddrResult::Duplicate;
        // The same module re-registering: drop its old index entries first.
        for (const std::string& key : {it->second.ipv4.to_string(), it->second.ipv6.to_string()}) {
            if (key.empty()) continue;
            if (auto ix = by_ip_.find(key); ix != by_ip_.end()) {
                auto& names = ix->second;
                names.erase(std::remove(names.begin(), names.end(), name), names.end());
                if (names.empty()) by_ip_.erase(ix);
            }
        }
    }
    const bool replaced = addrs_.find(name) != addrs_.end();
    for (const std::string& key : {e.ipv4.to_string(), e.ipv6.to_string()}) {
        if (key.empty()) continue;
        auto& names = by_ip_[key];
        const auto pos = std::lower_bound(names.begin(), names.end(), name);
        if (pos == names.end() || *pos != name) names.insert(pos, name);
    }
    addrs_.insert_or_assign(name, std::move(e));
    return replaced ? AddrResult::Replaced : AddrResult::Added;
}

std::optional<TpalAddress> TpalGlobals::address_by_name(std::string_view name, SimTime at) const {
    std::lock_guard lk(mu_);
    auto it = addrs_.find(name);
    if (it == addrs_.end() || !visible(it->second.written, at)) return std::nullopt;
    return it->second;
}

std::optional<TpalAddress> TpalGlobals::addr_by_ip_locked(const InetAddress& ip, SimTime at) const {
    if (!ip.valid()) return std::nullopt;
    auto it = by_ip_.find(ip.to_string());
    if (it == by_ip_.end()) return std::nullopt;
    for (const std::string& name : it->second) {  // name order: deterministic
        auto e = addrs_.find(name);
        if (e == addrs_.end() || !visible(e->second.written, at)) continue;
        if (e->second.ipv4 == ip || e->second.ipv6 == ip) return e->second;
    }
    return std::nullopt;
}

std::optional<TpalAddress> TpalGlobals::address_by_ip(const InetAddress& ip, SimTime at) const {
    std::lock_guard lk(mu_);
    return addr_by_ip_locked(ip, at);
}

std::optional<TpalAddress> TpalGlobals::any_address_by_name(std::string_view name) const {
    return address_by_name(name, SimTime::max());
}
std::optional<TpalAddress> TpalGlobals::any_address_by_ip(const InetAddress& ip) const {
    return address_by_ip(ip, SimTime::max());
}

void TpalGlobals::add_service(TpalService s, SimTime at) {
    std::lock_guard lk(mu_);
    // The reference appends a service record only when no record matches it in every field; the
    // standard models register the same row more than once (once per server process), and a
    // duplicate would count twice in the popularity-weighted draw.
    for (const auto& [k, have] : services_)
        if (have.same_as(s)) return;
    s.written = at;
    const Key k{s.tpal_module, seq_[s.tpal_module]++};
    services_.emplace(k, std::move(s));
}

std::vector<TpalService> TpalGlobals::services(SimTime at) const {
    std::lock_guard lk(mu_);
    std::vector<TpalService> out;
    out.reserve(services_.size());
    for (const auto& [k, s] : services_)
        if (visible(s.written, at)) out.push_back(s);
    return out;
}

std::vector<TpalService> TpalGlobals::all_services() const { return services(SimTime::max()); }

std::size_t TpalGlobals::service_count() const {
    std::lock_guard lk(mu_);
    return services_.size();
}

void TpalGlobals::clear() {
    std::lock_guard lk(mu_);
    addrs_.clear();
    by_ip_.clear();
    services_.clear();
    seq_.clear();
}

namespace {
std::mutex& globals_mutex() {
    static std::mutex m;
    return m;
}
std::map<process::Network*, std::unique_ptr<TpalGlobals>>& globals_table() {
    static std::map<process::Network*, std::unique_ptr<TpalGlobals>> t;
    return t;
}
}  // namespace

TpalGlobals& tpal_globals(process::Network& net) {
    std::lock_guard lk(globals_mutex());
    auto& slot = globals_table()[&net];
    if (!slot) slot = std::make_unique<TpalGlobals>();
    return *slot;
}

packet::Status register_udp(process::Network& net) {
    if (auto r = formats::register_all(net.formats()); !r) return r;
    TpalGlobals& g = tpal_globals(net);
    g.clear();  // a Network at a reused address must not inherit old tables

    // The unspecified host is a name like any other, with the invalid address behind it: a
    // passive open names it to say "this session has no destination yet".
    TpalAddress unspec;
    unspec.tpal_addr = TpalC_Host_Unspec;
    (void)g.register_address(std::move(unspec), kTpalStaticEntry);

    // A process model name that another module has already taken would silently run a foreign
    // model on every node of the scenario, so the clash is reported instead of ignored. The
    // name may also hold *our* model already - register_udp on the same Network twice - which
    // is told apart by building one instance from the registered factory and asking what it is.
    const auto ensure = [&net](const char* name, bool (*is_ours)(const process::ProcessFactory&),
                               auto&& add) -> packet::Status {
        if (const auto* have = net.models().find(name); have != nullptr) {
            if (is_ours(*have)) return {};  // ours already: register_udp called twice
            return packet::fail(packet::Errc::duplicate_format,
                                std::string("the process model name '") + name +
                                    "' is already registered by another module");
        }
        if (!add()) {
            return packet::fail(packet::Errc::duplicate_format,
                                std::string("unable to register the process model '") + name + "'");
        }
        return {};
    };
    if (auto r = ensure(kUdpModel, &factory_makes<UdpProcess>,
                        [&] { return net.models().add<UdpProcess>(std::string(kUdpModel)); });
        !r)
        return r;
    if (auto r = ensure(kTpalModel, &factory_makes<TpalRoot>,
                        [&] { return net.models().add<TpalRoot>(std::string(kTpalModel)); });
        !r)
        return r;
    if (auto r = ensure(kTpalIntfUdpModel, &factory_makes<TpalIntfUdp>,
                        [&] { return net.models().add<TpalIntfUdp>(std::string(kTpalIntfUdpModel)); });
        !r)
        return r;
    return {};
}

}  // namespace netlab::udp
