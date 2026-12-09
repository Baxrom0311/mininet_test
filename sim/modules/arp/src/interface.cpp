#include "netlab/arp/interface.hpp"

#include <tuple>

namespace netlab::arp {
namespace {

// A pointer travels through an attribute as an opaque integer, the way the real registry carries
// its pointer attributes. The number never takes part in a result: it only names the object.
std::int64_t to_handle(void* p) { return static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(p)); }
void* from_handle(std::int64_t v) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(v)); }

bool range_matches(const IpAddressRange& r, netaddr::Ipv4Address a) { return r.address == a; }

bool subintf_has(const Subinterface& s, netaddr::Ipv4Address a) {
    if (range_matches(s.primary, a)) return true;
    for (const auto& r : s.secondary)
        if (range_matches(r, a)) return true;
    return false;
}

}  // namespace

bool Interface::is_local_address(netaddr::Ipv4Address a) const {
    // The real model scans the physical interface first (index -1) and then every sub-interface,
    // and inside each one the primary address before the secondaries.
    if (subintf_has(physical, a)) return true;
    for (const auto& s : subinterfaces)
        if (subintf_has(s, a)) return true;
    return false;
}

bool is_interface_broadcast(const Subinterface& s, netaddr::Ipv4Address a) {
    if (s.primary.prefix().broadcast() == a) return true;
    for (const auto& r : s.secondary)
        if (r.prefix().broadcast() == a) return true;
    return false;
}

const Subinterface* Interface::subinterface(std::int32_t index) const {
    if (index == kSubintfPhysIntf || index == kSubintfUndefined) return &physical;
    if (index < 0) return nullptr;
    const auto i = static_cast<std::size_t>(index);
    if (i >= subinterfaces.size()) return nullptr;
    return &subinterfaces[i];
}

bool AddressTable::register_address(netaddr::Ipv4Address ip, std::int64_t phys_addr, process::ObjId node,
                                    process::ObjId module, std::int32_t type,
                                    std::int32_t subintf_index) {
    std::lock_guard lk(mu_);
    Record rec{phys_addr, node, module, type, subintf_index, false};
    auto it = by_ip_.find(ip.value());
    if (it == by_ip_.end()) {
        by_ip_.emplace(ip.value(), rec);
        return true;
    }
    // The same interface registering the same mapping again (a re-initialised ARP) is not a
    // clash and must not be counted as one.
    const Record& have = it->second;
    if (have.phys_addr == rec.phys_addr && have.node == rec.node && have.module == rec.module &&
        have.type == rec.type && have.subintf_index == rec.subintf_index)
        return true;
    ++conflicts_;
    if (std::tie(rec.node, rec.module) < std::tie(have.node, have.module)) {
        rec.contested = true;
        it->second = rec;
        return true;
    }
    it->second.contested = true;
    return false;
}

std::optional<std::int64_t> AddressTable::lookup(netaddr::Ipv4Address ip) const {
    std::lock_guard lk(mu_);
    auto it = by_ip_.find(ip.value());
    if (it == by_ip_.end()) return std::nullopt;
    return it->second.phys_addr;
}

std::optional<AddressTable::Record> AddressTable::record(netaddr::Ipv4Address ip) const {
    std::lock_guard lk(mu_);
    auto it = by_ip_.find(ip.value());
    if (it == by_ip_.end()) return std::nullopt;
    return it->second;
}

std::size_t AddressTable::size() const {
    std::lock_guard lk(mu_);
    return by_ip_.size();
}

void AddressTable::clear() {
    std::lock_guard lk(mu_);
    by_ip_.clear();
    conflicts_ = 0;
}

std::size_t AddressTable::conflicts() const {
    std::lock_guard lk(mu_);
    return conflicts_;
}

void install_address_table(process::Network& net, AddressTable& table) {
    net.set_sim_attr(kSimAttrAddressTable, process::AttrValue{to_handle(&table)});
    net.set_sim_attr(kSimAttrAddressTableKind, process::AttrValue{std::string(kAddressTableKind)});
}

AddressTable* find_address_table(const process::Network& net) {
    // The type tag decides: a bare number left under the attribute by anything else is never
    // dereferenced as a table.
    auto kind = net.sim_attr(kSimAttrAddressTableKind);
    if (!kind) return nullptr;
    const auto* k = std::get_if<std::string>(&*kind);
    if (!k || *k != kAddressTableKind) return nullptr;
    auto v = net.sim_attr(kSimAttrAddressTable);
    if (!v) return nullptr;
    if (const auto* i = std::get_if<std::int64_t>(&*v)) return static_cast<AddressTable*>(from_handle(*i));
    return nullptr;
}

bool publish_ip_module_data(process::Network& net, process::ProHandle h, process::ObjId module,
                            IpInterfaceTable& table) {
    process::ProcessRegistry& reg = net.registry();
    // Register first: the registry keys its attributes on a registered handle.
    if (!reg.entry(h)) {
        const process::ObjId node = net.valid(module) ? net.object(module).parent : process::kInvalidObjId;
        reg.register_process(node, module, h, "ip_dispatch");
    }
    if (!reg.set_attr(h, "protocol", process::AttrValue{std::string("ip")})) return false;
    if (!reg.set_attr(h, "module objid", process::AttrValue{static_cast<std::int64_t>(module)})) return false;
    if (!reg.set_attr(h, kRegAttrModuleDataKind, process::AttrValue{std::string(kIpInterfaceTableKind)}))
        return false;
    return reg.set_attr(h, kRegAttrModuleData, process::AttrValue{to_handle(&table)});
}

IpInterfaceTable* ip_module_data(process::Network& net, process::ProHandle h) {
    // As in find_address_table: without the matching type tag the handle is not ours and is not
    // cast. The real `ip` module publishes its own module-data record under the same key.
    auto kind = net.registry().get_attr(h, kRegAttrModuleDataKind);
    if (!kind) return nullptr;
    const auto* k = std::get_if<std::string>(&*kind);
    if (!k || *k != kIpInterfaceTableKind) return nullptr;
    auto v = net.registry().get_attr(h, kRegAttrModuleData);
    if (!v) return nullptr;
    if (const auto* i = std::get_if<std::int64_t>(&*v)) return static_cast<IpInterfaceTable*>(from_handle(*i));
    return nullptr;
}

}  // namespace netlab::arp
