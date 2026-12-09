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
    // The two gates the efficiency-mode registration tests: an IPv4-inactive or unnumbered
    // (sub-)interface has no IPv4 address to publish, so none of its ranges is registered.
    bool ipv4_active = true;
    bool unnumbered = false;
    // Written by ARP when it spawns the IPv6 neighbour-discovery child, so that other models can
    // find the child that serves this (sub-)interface. Invalid while there is no child.
    process::ProHandle nd_prohandle{};
};

// The physical interface an ARP process serves.
struct Interface {
    std::string name = "IF0";
    // The index of IP's *outgoing* stream towards this interface's ARP. ARP matches it against
    // the stream it discovers, which is how one ARP finds its own interface in a router.
    std::int32_t port_num = 0;
    Subinterface physical{};
    std::vector<Subinterface> subinterfaces;  // VLAN sub-interfaces, in configuration order
    // A shut-down interface is invisible to ARP: its ARP process never becomes operational, so
    // it answers no request, resolves no next hop, runs no ageing sweep and registers none of
    // its addresses. (The reference model sees `local_intf_ptr == NIL` for such an interface.)
    bool shutdown = false;
    bool group = false;  // aggregate (link-aggregation) interface
    // Written by ARP during initialisation (the real model stores both in the interface record).
    std::int64_t lower_layer_addr = kMacInvalid;
    std::int32_t lower_layer_type = 0;

    // Every address of the interface, primary and secondary, physical and sub-interface: the set
    // an ARP request may be targeted at.
    bool is_local_address(netaddr::Ipv4Address a) const;
    const Subinterface* subinterface(std::int32_t index) const;
};

// True when `a` is the subnet broadcast address of any range of the (sub-)interface `s`: its
// primary range or any of its secondaries. The reference model scans the primary (index -1) and
// every secondary range of the sub-interface the packet came down on.
bool is_interface_broadcast(const Subinterface& s, netaddr::Ipv4Address a);

// What the IP process publishes as its "module data". ARP reads the interface table from it.
//
// Lifetime contract for the owner (the future `ip` module): the table and the `Interface`
// records in it must outlive the run, and the records must keep their *index* for the whole run
// - ARP remembers the index of the interface it serves and resolves it on every use, so the
// vector may grow (a `push_back` is safe) but an interface must never be erased, inserted before
// another or reordered once the simulation has started.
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
        // The (sub-)interface the address belongs to: kSubintfPhysIntf for the physical
        // interface, otherwise the sub-interface index. The reference table keeps the same
        // number under a second address type, for IP to recover the minor port of a next hop.
        std::int32_t subintf_index = kSubintfPhysIntf;
        // Two different interfaces claimed this address. Order-independent: it is set whichever
        // way round the two registrations arrive. The lookup reports it once, as the reference
        // model does (it keeps both registrations and complains when one is looked up).
        bool contested = false;
    };

    // Registers (ip -> phys_addr). Registering exactly the same record twice is idempotent and
    // is not a conflict. Returns false when the address was already claimed by a lower
    // (node, module) pair; that case marks the kept record `contested`.
    bool register_address(netaddr::Ipv4Address ip, std::int64_t phys_addr, process::ObjId node,
                          process::ObjId module, std::int32_t type = kLowerLayerLan,
                          std::int32_t subintf_index = kSubintfPhysIntf);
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

// Binds `table` to `net` (through the sim attributes kSimAttrAddressTable and
// kSimAttrAddressTableKind) so that every ARP process of the network finds it. The caller keeps
// the table alive for the whole run.
void install_address_table(process::Network& net, AddressTable& table);
// The table bound to `net`, or nullptr when none is bound or the handle carries no matching type
// tag (a bare integer under the attribute is never cast to a table).
AddressTable* find_address_table(const process::Network& net);

// Publishes `table` as the "module data" of the IP process `h` (plus "protocol" = "ip",
// "module objid" and the type tag "module data kind" = kIpInterfaceTableKind), which is how ARP
// discovers the interface table. Returns false when the registry refuses.
bool publish_ip_module_data(process::Network& net, process::ProHandle h, process::ObjId module,
                            IpInterfaceTable& table);
// The interface table an IP process published, or nullptr when the process published no table or
// published something else under "module data" (the type tag decides; the handle is never cast
// without it).
IpInterfaceTable* ip_module_data(process::Network& net, process::ProHandle h);

}  // namespace netlab::arp
