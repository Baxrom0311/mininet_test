#include "netlab/tcp/tcp.hpp"

#include "netlab/tcp/conn.hpp"
#include "netlab/tcp/formats.hpp"
#include "netlab/tcp/manager.hpp"

namespace netlab::tcp {

void register_tcp(process::Network& net) {
    register_tcp_formats(net);
    (void)net.models().add<TcpManager>("tcp_manager_v3");
    (void)net.models().add<TcpConn>("tcp_conn_v3");
}

}  // namespace netlab::tcp
