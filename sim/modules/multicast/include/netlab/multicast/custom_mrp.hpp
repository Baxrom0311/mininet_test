#pragma once
// The custom multicast routing protocol hook (spec 21).
//
// When the node's `Multicast Routing Protocol` is anything other than PIM-SM, a single
// `ip_custom_mrp` child is created instead of IGMP and PIM-SM, and it forwards multicast
// datagrams along a table that nothing in OPNET's standard model library ever fills -- so a
// stock non-PIM-SM multicast router drops every multicast datagram it receives. We expose the
// four mutators as a public API so a scenario can script static multicast forwarding without
// implementing a routing protocol.
#include <cstdint>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/process/process.hpp"
#include "netlab/multicast/node.hpp"

namespace netlab::multicast {

// A (major, minor) port pair. BOTH halves identify an entry's incoming port, which is what the
// lookup compares. An out-port row's minor port travels with the replicated datagram into the
// IP shared memory, as it does in the reference, but no model acts on it while this module's
// interface table has no subinterface rows (see `send_enter`).
struct McastPortInfo {
    std::int32_t major_port = 0;
    std::int32_t minor_port = 0;
    bool operator==(const McastPortInfo&) const = default;
};

struct CustomMrpEntry {
    McastPortInfo in_port{};
    netaddr::Ipv4Address group{};
    std::vector<McastPortInfo> out_ports;
};

// Appended at the tail; the lookup matches (group, in_port) with BOTH ports compared (spec 21.4).
class CustomMrpTable {
public:
    enum class UpdateAction : std::uint8_t { Add, Delete };

    bool entry_add(McastPortInfo in, netaddr::Ipv4Address group, std::vector<McastPortInfo> out);
    bool entry_delete(McastPortInfo in, netaddr::Ipv4Address group);
    bool entry_update(McastPortInfo in, netaddr::Ipv4Address group, McastPortInfo out, UpdateAction action);
    bool entry_exists(McastPortInfo in, netaddr::Ipv4Address group) const;
    const CustomMrpEntry* lookup(netaddr::Ipv4Address group, McastPortInfo in) const;
    const std::vector<CustomMrpEntry>& all() const { return list_; }
    std::size_t size() const { return list_.size(); }

private:
    std::vector<CustomMrpEntry> list_;
};

// The table the `ip_custom_mrp` child of `module` published, or nullptr. OPNET publishes it in
// the process registry under the same name PIM-SM uses for a differently typed pointer; we use a
// distinct accessor so a consumer cannot confuse the two (spec 21.2).
// Like `mcast_node_of`, this hands out a pointer to state owned by that module's partition
// thread: the registry mutex guards the lookup, not the use. See the note in node.hpp.
CustomMrpTable* custom_mrp_table_of(process::ObjId module);

class CustomMrp final : public process::Process {
public:
    ~CustomMrp() override;
    static const process::FsmDef& table();
    const process::FsmDef& fsm() const override { return table(); }
    void bind(process::Binder& b) override;

    CustomMrpTable* routes() const { return table_.get(); }
    std::uint64_t dropped() const { return dropped_; }
    std::uint64_t replicated() const { return replicated_; }

private:
    void init_enter();
    void idle_exit();
    void send_enter();

    McastNode* node_ = nullptr;
    // Kept here rather than read back through node_: the root process (which owns McastNode) may
    // be destroyed before this child when the module goes away.
    process::ObjId module_ = process::kInvalidObjId;
    std::unique_ptr<CustomMrpTable> table_;
    std::optional<packet::Packet> dgram_;
    McastPortInfo in_port_{};
    std::uint64_t dropped_ = 0;
    std::uint64_t replicated_ = 0;
};

}  // namespace netlab::multicast
