#pragma once
// Builds Frame Relay topologies in a `process::Network`: access (FRAD) nodes, switch nodes and
// the links between them, with the port-to-stream mapping in one place.
//
// Port numbering. An access module's port `p` is stream `p + 1` (stream 0 faces the higher
// layer, which is the convention the IP module already uses for its interfaces); a switch
// module's port `p` is stream `p`. `link()` knows which is which, so a caller only ever names
// ports.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "netlab/framerelay/config.hpp"
#include "netlab/framerelay/models.hpp"
#include "netlab/process/module.hpp"

namespace netlab::framerelay {

// The shipped link types, with the rate the reference gives each. `FR_DS0` is the selectable-rate
// one; the others are fixed.
struct FrLinkType {
    const char* name;
    double rate_bps;
};
const std::vector<FrLinkType>& link_types();
// The rate of a named link type, or `nullopt`.
std::optional<double> link_rate(std::string_view name);

class Builder {
public:
    explicit Builder(process::Network& net);

    // An access node: one node holding one `fr_access` module with `port_count` ports.
    // Returns the module's objid.
    process::ObjId add_access(const std::string& node_name, const AccessConfig& cfg, std::int32_t port_count,
                              std::uint32_t partition = 0);
    // A switch node: one node holding one `fr_switch` module with `cfg.port_count` ports.
    process::ObjId add_switch(const std::string& node_name, const SwitchConfig& cfg, std::uint32_t partition = 0);

    // The same two, as a module inside a node somebody else built - which is how an FR access
    // device joins a router node that already holds its IP layer.
    process::ObjId attach_access(process::ObjId node, const std::string& module_name, const AccessConfig& cfg,
                                 std::int32_t port_count, std::uint32_t partition = 0);
    process::ObjId attach_switch(process::ObjId node, const std::string& module_name, const SwitchConfig& cfg,
                                 std::uint32_t partition = 0);

    // Joins port `a_port` of module `a` to port `b_port` of module `b`, in both directions,
    // with `delay` of propagation each way. A link between two partitions needs delay > 0,
    // which is the kernel's lookahead; the builder refuses a zero-delay cross-partition link
    // rather than letting the kernel reject it later.
    bool link(process::ObjId a, std::int32_t a_port, process::ObjId b, std::int32_t b_port, SimTime delay);

    // The node a module belongs to, and the stream index of one of its ports.
    std::optional<process::ObjId> node_of(process::ObjId module) const;
    std::optional<std::int32_t> stream_of(process::ObjId module, std::int32_t port) const;

    process::Network& network() { return net_; }

private:
    struct ModuleRec {
        process::ObjId node = process::kInvalidObjId;
        std::int32_t port_offset = 0;  // 1 for access, 0 for switch
        std::int32_t port_count = 0;
        std::uint32_t partition = 0;
    };
    process::Network& net_;
    std::map<process::ObjId, ModuleRec> mods_;
};

}  // namespace netlab::framerelay
