#pragma once
// What ARP needs to know about the IP interface it serves, and the network-wide table of
// (IP address -> lower-layer address) registrations that the "simulation efficiency" mode uses
// instead of ARP traffic.
//
// In OPNET the interface record belongs to IP (ARP receives a pointer to it through the process
// registry and writes the MAC address back into it) and the address table is reached through a
// model-wide function. We keep the same split: `IpInterfaceTable` is the structure the future
// `ip` module owns and publishes, `AddressTable` is held per network. Until the `ip` module
// exists these types are also what the tests build.
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "netlab/arp/constants.hpp"
#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/module.hpp"
#include "netlab/process/types.hpp"

namespace netlab::arp {

// One IP address of an interface: the primary address of a (sub-)interface plus its secondaries.
struct IpAddressRange {
    netaddr::Ipv4Address address{};
    unsigned prefix_length = 24;
    netaddr::Ipv4Prefix prefix() const {
        auto p = netaddr::Ipv4Prefix::make(address, prefix_length);
        return p ? *p : netaddr::Ipv4Prefix{};
    }
};

// A VLAN sub-interface of a physical interface, or the physical interface itself (index -1).
struct Subinterface {
    IpAddressRange primary{};
    std::vector<IpAddressRange> secondary;
    std::int32_t vid = kVlanNullVid;  // 0 = not a VLAN sub-interface
    bool ipv6_active = false;
};

// The physical interface an ARP process serves.
struct Interface {
    std::string name = "IF0";
    // The index of IP's *outgoing* stream towards this interface's ARP. ARP matches it against
    // the stream it discovers, which is how one ARP finds its own interface in a router.
    std::int32_t port_num = 0;
    Subinterface physical{};
    std::vector<Subinterface> subinterfaces;  // VLAN sub-interfaces, in configuration order
    bool shutdown = false;                    // a shut-down interface drops everything from below
    bool group = false;                       // aggregate (link-aggregation) interface
    // Written by ARP during initialisation (the real model stores both in the interface record).
    std::int64_t lower_layer_addr = kMacInvalid;
    std::int32_t lower_layer_type = 0;

    // Every address of the interface, primary and secondary, physical and sub-interface: the set
    // an ARP request may be targeted at.
    bool is_local_address(netaddr::Ipv4Address a) const;
    const Subinterface* subinterface(std::int32_t index) const;
};

// What the IP process publishes as its "module data". ARP reads the interface table from it.
struct IpInterfaceTable {
    std::vector<Interface> interfaces;
};

// Network-wide (IP address -> lower-layer address) table. With `ARP Sim Efficiency` enabled every
// ARP registers its interface's addresses here during initialisation and resolution is a lookup,
// so no ARP frame is ever sent.
//
// Determinism: entries are kept in an ordered map and only ever looked up by key, never iterated
// for a result. Registrations happen at time 0 and may run concurrently in a partitioned run, so
// a conflict (two interfaces claiming one IP address) is resolved by keeping the registration
// with the smaller (node, module) pair rather than by arrival order.
class AddressTable {
public:
    struct Record {
        std::int64_t phys_addr = kMacInvalid;
        process::ObjId node = process::kInvalidObjId;
        process::ObjId module = process::kInvalidObjId;
        std::int32_t type = 0;
    };

    // Returns false when the address was already claimed by a lower (node, module) pair.
    bool register_address(netaddr::Ipv4Address ip, std::int64_t phys_addr, process::ObjId node,
                          process::ObjId module, std::int32_t type = kLowerLayerLan);
    std::optional<std::int64_t> lookup(netaddr::Ipv4Address ip) const;
    std::optional<Record> record(netaddr::Ipv4Address ip) const;
    std::size_t size() const;
    void clear();
    // Addresses whose registration was refused because another interface already held them.
    std::size_t conflicts() const;

private:
    mutable std::mutex mu_;
    std::map<std::uint32_t, Record> by_ip_;
    std::size_t conflicts_ = 0;
};

// Binds `table` to `net` (through the sim attribute kSimAttrAddressTable) so that every ARP
// process of the network finds it. The caller keeps the table alive for the whole run.
void install_address_table(process::Network& net, AddressTable& table);
// The table bound to `net`, or nullptr.
AddressTable* find_address_table(const process::Network& net);

// Publishes `table` as the "module data" of the IP process `h` (plus "protocol" = "ip" and
// "module objid"), which is how ARP discovers the interface table. Returns false when the
// registry refuses.
bool publish_ip_module_data(process::Network& net, process::ProHandle h, process::ObjId module,
                            IpInterfaceTable& table);
// The interface table an IP process published, or nullptr.
IpInterfaceTable* ip_module_data(process::Network& net, process::ProHandle h);

}  // namespace netlab::arp
