#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include "netlab/udp/formats.hpp"
#include "netlab/udp/tpal.hpp"
#include "netlab/udp/udp.hpp"

namespace netlab::udp {

// ---- TpalGlobals -------------------------------------------------------------------------------

void TpalGlobals::register_address(TpalAddress e) {
    std::lock_guard lk(mu_);
    auto key = e.tpal_addr;
    addrs_.insert_or_assign(std::move(key), std::move(e));
}

std::optional<TpalAddress> TpalGlobals::address_by_name(std::string_view name) const {
    std::lock_guard lk(mu_);
    auto it = addrs_.find(name);
    if (it == addrs_.end()) return std::nullopt;
    return it->second;
}

std::optional<TpalAddress> TpalGlobals::address_by_ip(const InetAddress& ip) const {
    std::lock_guard lk(mu_);
    if (!ip.valid()) return std::nullopt;
    for (const auto& [name, e] : addrs_)  // ordered by name: deterministic
        if (e.ipv4 == ip || e.ipv6 == ip) return e;
    return std::nullopt;
}

void TpalGlobals::add_service(TpalService s) {
    std::lock_guard lk(mu_);
    const Key k{s.tpal_module, seq_[s.tpal_module]++};
    services_.emplace(k, std::move(s));
}

std::vector<TpalService> TpalGlobals::services() const {
    std::lock_guard lk(mu_);
    std::vector<TpalService> out;
    out.reserve(services_.size());
    for (const auto& [k, s] : services_) out.push_back(s);
    return out;
}

std::size_t TpalGlobals::service_count() const {
    std::lock_guard lk(mu_);
    return services_.size();
}

void TpalGlobals::clear() {
    std::lock_guard lk(mu_);
    addrs_.clear();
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
    tpal_globals(net).clear();  // a Network at a reused address must not inherit old tables
    (void)net.models().add<UdpProcess>(std::string(kUdpModel));
    (void)net.models().add<TpalRoot>(std::string(kTpalModel));
    (void)net.models().add<TpalIntfUdp>(std::string(kTpalIntfUdpModel));
    return {};
}

}  // namespace netlab::udp
