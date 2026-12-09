#pragma once
// The transmission control block, the node-wide structures the manager shares with every
// connection child, and the event record the manager hands to a child
// (sim/docs/spec-tcp.md sections 3.2, 4.1).
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"
#include "netlab/tcp/constants.hpp"
#include "netlab/tcp/params.hpp"

namespace netlab::tcp {

// Per-connection statistics ("TCP Connection" group, dimension `conn_id`), registered by the
// manager only for connection ids below kConnStatDim and written by the child.
struct ConnStats {
    process::Stathandle load_bytes, load_pkts, load_bytes_sec, load_pkts_sec;
    process::Stathandle delay, seg_delay;
    process::Stathandle rcv_seq, rcv_ack, snd_seq, snd_ack;
    process::Stathandle cwnd, srtt, rttdev, rto, flight, sacked, rem_win;
    process::Stathandle traffic_bytes, traffic_pkts, traffic_bytes_sec, traffic_pkts_sec;
    process::Stathandle delay_nagle, delay_rcvwnd, delay_cwnd;
    process::Stathandle retrans;
};

// Node-level statistics the children also write ("TCP" group).
struct NodeStats {
    process::Stathandle load_bytes, load_pkts, load_bytes_sec, load_pkts_sec;
    process::Stathandle traffic_bytes, traffic_pkts, traffic_bytes_sec, traffic_pkts_sec;
    process::Stathandle delay, seg_delay, retrans;
    process::Stathandle g_delay, g_seg_delay, g_retrans;
    process::Stathandle aborts, aborts_rst_sent, aborts_rst_rcvd;
    process::Stathandle active_conns, blocked_conns;
};

struct TcpTcb {
    int conn_id = 0;
    process::ObjId app_objid = process::kInvalidObjId;
    int strm_index = 0;
    std::string state_name = "OPEN";
    int type_of_service = 0;
    bool inet_support = false;
    int local_port = TCPC_PORT_UNSPEC;
    int rem_port = TCPC_PORT_UNSPEC;
    netaddr::Ipv4Address local_addr{};  // unspecified == 0.0.0.0
    netaddr::Ipv4Address rem_addr{};
    // The remote address and port as the application originally specified them; a passive reset
    // restores them (section 5.10).
    netaddr::Ipv4Address spec_rem_addr{};
    int spec_rem_port = TCPC_PORT_UNSPEC;
    std::uint32_t ecn_status = 0;
    process::ProHandle child{};
    int local_key = kInvalidKey;
    int remote_key = kInvalidKey;
    std::shared_ptr<ConnStats> stats;
    // Whether this connection has been counted in `TCP.Active Connection Count`. Only an active
    // open and an incoming SYN matched to a listener are counted, so the -1 the teardown writes
    // must be suppressed for a listener that never saw one.
    bool counted = false;
    int routing_instance = -1;
    SimTime start_time{};
    SimTime end_time{};
};

// The `TCP Parameters` structure plus the node-wide state the manager shares with its children.
struct TcpShared {
    TcpParams params;
    NodeStats stats;
    bool node_failed = false;
    int next_port = kEphemeralPortBase;
    bool ports_wrapped = false;
    process::ObjId manager = process::kInvalidObjId;
    process::ObjId node = process::kInvalidObjId;
    // Diagnostics the manager prints at the end of the run.
    std::vector<std::string> notifications;
};

// What the manager hands the child on every invocation (argument memory).
struct TcpEvent {
    int event = ev::NONE;
    std::optional<packet::Packet> pk;
    int num_pks = 0;
    int flags = 0;
    bool congestion_experienced = false;
};

// Parent memory of a connection child: the manager hands it the TCB and the shared parameter
// structure. The child copies both out of it in its init state, so the record itself only has to
// live for that first invocation (one reused member of the manager), while the TCB lives as long
// as either side still holds it.
struct TcpChildMem {
    std::shared_ptr<TcpTcb> tcb;
    TcpShared* shared = nullptr;
};

}  // namespace netlab::tcp
