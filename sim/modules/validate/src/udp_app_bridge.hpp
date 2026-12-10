#pragma once
// `tpal_intf_udp_v3`'s job, for the validation harness: the transport interface child that
// carries a TPAL session's application packets over the `udp` module's UDP process, so that a
// validation case can run a real application (`apps`) over real UDP (`udp`) over real IP (`ip`)
// end to end.
//
// WHY IT LIVES HERE AND NOT IN A MODULE. The `apps` module owns `tpal_v3` and declares exactly
// one built-in transport, `ddp` (Direct Delivery). The `udp` module owns the UDP process and its
// own `tpal_intf_udp_v3` written against its own copy of TPAL. Reconciling those two TPALs is an
// open design item (sim/docs/apps.md "Transport", item 12 of sim/docs/spec-udp-apps.md section
// 21) and is deliberately NOT done here: this file is the smallest thing that lets the two real
// model stacks be driven together, through the plug point `apps::tpal::TpalTransport` exists for.
// When the modules reconcile, this file is deleted and the case keeps its numbers.
//
// WHAT IT IS NOT. It is not a model of anything the reference simulator does differently: the
// reference's `tpal_intf_udp_v3` keeps a session record of its own and resolves a peer's network
// address through the simulation-wide TPAL address table. Here the (TPAL address -> IPv4
// address) binding is supplied by the scenario as read-only data, because the harness knows both
// sides of it and a registry written during the run is exactly the determinism hazard
// sim/docs/udp.md describes. Nothing in a compared statistic depends on how the binding is made;
// `sim/validation/cases/udp-app-throughput.md` records that as a declared difference.
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "netlab/apps/tpal.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/kp.hpp"

namespace netlab::validate {

using process::ObjId;

// The (TPAL address <-> IPv4 address) binding of every node of the scenario. Filled before the
// run and never written during it, so a lookup cannot depend on the partition count.
class TpalAddressBook {
public:
    void bind(std::string tpal_address, std::string ipv4);
    // The node's IPv4 address, or nullopt.
    const std::string* ip_of(const std::string& tpal_address) const;
    // The TPAL address of the node that owns `ipv4`, or nullopt.
    const std::string* name_of(const std::string& ipv4) const;

private:
    std::map<std::string, std::string> ip_by_name_;
    std::map<std::string, std::string> name_by_ip_;
};

// The `udp` transport of one `tpal` module.
class UdpDelivery final : public apps::tpal::TpalTransport {
public:
    // `udp_module` is the `udp` module of the same node; `book` is shared by every node.
    UdpDelivery(ObjId udp_module, std::shared_ptr<const TpalAddressBook> book);

    std::string protocol() const override { return "udp"; }
    // Binds the session's local port in UDP (a CREATE_PORT command) and refuses the open when
    // the port is taken or the peer has no address.
    bool open(apps::tpal::TpalRoot& root, apps::tpal::Session& s) override;
    // Hands the wrapper packet to UDP with a `udp_command_inet` ICI; UDP builds the datagram.
    process::KpStatus send(apps::tpal::TpalRoot& root, const apps::tpal::Session& s,
                           packet::Packet wrapper) override;
    bool owns_input(ObjId src_module) const override { return src_module == udp_; }
    // Translates UDP's `rem_addr` / `rem_port` / `local_port` into TPAL's own vocabulary.
    Arrival read_arrival(const packet::Ici& ici) const override;

    // Diagnostics the harness asserts on (never part of a compared statistic).
    std::uint64_t ports_bound() const { return ports_bound_; }
    std::uint64_t sends() const { return sends_; }
    std::uint64_t unknown_peers() const { return unknown_peers_; }

private:
    // Output stream of our `tpal` module towards `udp_`, resolved once (the topology is static).
    int out_stream();

    ObjId udp_;
    std::shared_ptr<const TpalAddressBook> book_;
    int out_stream_ = -1;
    bool out_stream_resolved_ = false;
    std::optional<packet::Ici> send_ici_;  // one ICI per role, rewritten per datagram (spec 4.4)
    std::uint64_t ports_bound_ = 0, sends_ = 0;
    mutable std::uint64_t unknown_peers_ = 0;
};

}  // namespace netlab::validate
