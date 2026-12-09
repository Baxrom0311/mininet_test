#pragma once
// Application-side wrapper of the TCP command interface (sim/docs/spec-tcp.md section 9.1).
// This is what the transport-adaptation layer (tpal_intf_tcp_v3) and any application process
// uses: it discovers the node's TCP module through the process registry, remembers the output
// stream towards it, and issues OPEN/SEND/RECEIVE/CLOSE/ABORT as the model's API does - OPEN,
// RECEIVE, CLOSE and ABORT as *forced* remote interrupts with the command ICI installed (so the
// command completes synchronously and the returned connection id can be read back), SEND as a
// forced packet send on the application stream.
#include <cstdint>
#include <string_view>

#include "netlab/netaddr/ipv4.hpp"
#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/types.hpp"
#include "netlab/tcp/constants.hpp"

namespace netlab::tcp {

// Writes a field of an installed command ICI in place: the reference simulator installs an ICI
// by pointer, so the callee's write is what the caller reads back.
void ici_reply_int(const packet::Ici& ici, std::string_view field, std::int64_t v);

class TcpApi {
public:
    struct OpenOptions {
        int local_port = TCPC_PORT_UNSPEC;  // -1: take the node's next available port
        int rem_port = TCPC_PORT_UNSPEC;    // -1: passive open
        netaddr::Ipv4Address rem_addr{};
        netaddr::Ipv4Address local_addr{};
        int tos = 0;
        int strm_index = 0;  // 0: TCP derives the stream back to this module
        bool inet_support = true;
        int routing_instance = -1;
    };
    struct Connection {
        int conn_id = kInvalidConnId;
        int local_key = kInvalidKey;
        int local_port = TCPC_PORT_UNSPEC;
        int strm_index = 0;
        bool valid() const { return conn_id > 0; }
    };

    // Must be called from inside a process invocation of the application module.
    process::KpStatus attach();
    bool attached() const { return tcp_module_ != process::kInvalidObjId; }
    process::ObjId module() const { return tcp_module_; }
    int out_stream() const { return out_strm_; }
    // Next available local port of the node (TCPC_NO_AVAIL_PORT when the node has none left).
    int next_port() const;

    process::KpResult<Connection> open(bool active, const OpenOptions& o);
    process::KpStatus send(const Connection& c, packet::Packet pk, int flags = 0, int urgent = 0);
    process::KpStatus receive(const Connection& c, int num_pks = 1);
    process::KpStatus close(const Connection& c);
    process::KpStatus abort(const Connection& c);

private:
    process::KpStatus command(int code, const Connection& c, int num_pks);
    process::KpResult<packet::Ici> make_ici() const;

    process::ObjId tcp_module_ = process::kInvalidObjId;
    process::ProHandle tcp_handle_{};
    int out_strm_ = -1;
};

}  // namespace netlab::tcp
