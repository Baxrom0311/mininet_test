#include "netlab/tcp/api.hpp"

#include <utility>

#include "netlab/process/kp.hpp"
#include "netlab/tcp/formats.hpp"

namespace netlab::tcp {

using namespace netlab::process;

void ici_reply_int(const packet::Ici& ici, std::string_view field, std::int64_t v) {
    packet::Ici shared = ici;  // shares the record with the caller's ICI
    (void)shared.rec_shared_mut().set_int(field, v);
}

KpStatus TcpApi::attach() {
    auto self = kp::op_id_self();
    if (!self) return kp_fail(self.error());
    auto node = kp::op_topo_parent(*self);
    if (!node) return kp_fail(node.error());
    auto found = oms::oms_pr_process_discover(*node, "", {{"protocol", AttrValue{std::string("tcp")}}});
    if (!found || found->empty()) return kp_fail(KpError::NotFound);
    tcp_handle_ = (*found)[0];
    auto mod = kp::op_pro_mod_objid(tcp_handle_);
    if (!mod) return kp_fail(mod.error());
    tcp_module_ = *mod;
    // The output stream of this module that leads to TCP.
    ProcessorModule* m = kp::op_kp_module();
    if (!m) return kp_fail(KpError::NoContext);
    out_strm_ = -1;
    for (std::size_t i = 0; i < m->out_streams().size(); ++i)
        if (m->out_streams()[i].dest_module == tcp_module_) {
            out_strm_ = static_cast<int>(i);
            break;
        }
    if (out_strm_ < 0) return kp_fail(KpError::InvalidStream);
    return {};
}

int TcpApi::next_port() const {
    if (!tcp_handle_.valid()) return TCPC_NO_AVAIL_PORT;
    auto v = oms::oms_pr_attr_get(tcp_handle_, "Local Port");
    if (!v) return TCPC_NO_AVAIL_PORT;
    if (const auto* i = std::get_if<std::int64_t>(&*v)) return static_cast<int>(*i);
    return TCPC_NO_AVAIL_PORT;
}

KpResult<packet::Ici> TcpApi::make_ici() const {
    auto ici = kp::op_ici_create(kCommandIci);
    if (!ici) return ici;
    (void)ici->set_int("conn_id", 0);
    (void)ici->set_int("strm_index", 0);
    (void)ici->set_int("rem_port", TCPC_PORT_UNSPEC);
    (void)ici->set_int("local_port", TCPC_PORT_UNSPEC);
    (void)ici->set_int("num_pks", 0);
    (void)ici->set_int("urgent", 0);
    (void)ici->set_int("Type of Service", 0);
    (void)ici->set_int("local_key", kInvalidKey);
    (void)ici->set_int("inet_support", 1);
    (void)ici->set_int("routing instance", -1);
    (void)ici->set_int("flags", 0);
    return ici;
}

KpResult<TcpApi::Connection> TcpApi::open(bool active, const OpenOptions& o) {
    if (!attached()) return kp_fail(KpError::NotFound);
    auto ici = make_ici();
    if (!ici) return kp_fail(ici.error());
    int local_port = o.local_port;
    if (local_port == TCPC_PORT_UNSPEC) {
        local_port = next_port();
        if (local_port == TCPC_NO_AVAIL_PORT) return kp_fail(KpError::NotFound);
    }
    (void)ici->set_int("conn_id", 0);
    (void)ici->set_int("strm_index", o.strm_index);
    (void)ici->set_uint("rem_addr", o.rem_addr.value());
    (void)ici->set_uint("local_addr", o.local_addr.value());
    (void)ici->set_int("rem_port", o.rem_port);
    (void)ici->set_int("local_port", local_port);
    (void)ici->set_int("Type of Service", o.tos);
    (void)ici->set_int("inet_support", o.inet_support ? 1 : 0);
    (void)ici->set_int("routing instance", o.routing_instance);
    if (auto s = kp::op_ici_install(*ici); !s) return kp_fail(s.error());
    const int code = active ? TCPC_COMMAND_OPEN_ACTIVE : TCPC_COMMAND_OPEN_PASSIVE;
    auto st = kp::op_intrpt_force_remote(code, tcp_module_);
    (void)kp::op_ici_install(std::nullopt);
    if (!st) return kp_fail(st.error());
    Connection c;
    c.conn_id = static_cast<int>(ici->get_int("conn_id").value_or(kInvalidConnId));
    c.local_key = static_cast<int>(ici->get_int("local_key").value_or(kInvalidKey));
    c.local_port = static_cast<int>(ici->get_int("local_port").value_or(local_port));
    c.strm_index = static_cast<int>(ici->get_int("strm_index").value_or(0));
    (void)kp::op_ici_destroy(*ici);
    return c;
}

KpStatus TcpApi::command(int code, const Connection& c, int num_pks) {
    if (!attached()) return kp_fail(KpError::NotFound);
    auto ici = make_ici();
    if (!ici) return kp_fail(ici.error());
    (void)ici->set_int("conn_id", c.conn_id);
    (void)ici->set_int("local_key", c.local_key);
    (void)ici->set_int("num_pks", num_pks);
    if (auto s = kp::op_ici_install(*ici); !s) return kp_fail(s.error());
    auto st = kp::op_intrpt_force_remote(code, tcp_module_);
    (void)kp::op_ici_install(std::nullopt);
    (void)kp::op_ici_destroy(*ici);
    return st;
}

KpStatus TcpApi::receive(const Connection& c, int num_pks) {
    return command(TCPC_COMMAND_RECEIVE, c, num_pks);
}
KpStatus TcpApi::close(const Connection& c) { return command(TCPC_COMMAND_CLOSE, c, 0); }
KpStatus TcpApi::abort(const Connection& c) { return command(TCPC_COMMAND_ABORT, c, 0); }

KpStatus TcpApi::send(const Connection& c, packet::Packet pk, int flags, int urgent) {
    if (!attached()) return kp_fail(KpError::NotFound);
    auto ici = make_ici();
    if (!ici) return kp_fail(ici.error());
    (void)ici->set_int("conn_id", c.conn_id);
    (void)ici->set_int("local_key", c.local_key);
    (void)ici->set_int("flags", flags);
    (void)ici->set_int("urgent", urgent);
    if (auto s = kp::op_ici_install(*ici); !s) return kp_fail(s.error());
    auto st = kp::op_pk_send_forced(std::move(pk), out_strm_);
    (void)kp::op_ici_install(std::nullopt);
    (void)kp::op_ici_destroy(*ici);
    return st;
}

}  // namespace netlab::tcp
