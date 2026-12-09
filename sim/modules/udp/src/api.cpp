// The five calls an application process makes to reach a transport through TPAL, plus the
// helpers that find the node's tpal module and read an indication. Everything here runs inside
// an application process's executive and uses only the KP layer.
#include <string>
#include <utility>

#include "netlab/udp/formats.hpp"
#include "netlab/udp/tpal.hpp"
#include "topo_util.hpp"

namespace netlab::udp {

using namespace process::kp;

namespace {
std::int64_t ici_int(const packet::Ici& ici, std::string_view f, std::int64_t fallback = 0) {
    auto v = op_ici_attr_get_int64(ici, f);
    return v ? *v : fallback;
}
std::string ici_str(const packet::Ici& ici, std::string_view f) {
    auto v = op_ici_attr_get_str(ici, f);
    return v ? *v : std::string{};
}

// Builds the tpal_req ICI of one request, with every field the layer below reads.
KpResult<packet::Ici> make_req_ici(const OpenRequest& r) {
    auto ici = formats::create_ici(formats::tpal_req_name);
    if (!ici) return ici;
    (void)op_ici_attr_set_int64(*ici, "Transport ID", 0);
    (void)op_ici_attr_set_int64(*ici, "Session ID", 0);
    (void)op_ici_attr_set_int64(*ici, "flags", r.flags);
    (void)op_ici_attr_set_int64(*ici, "Application ID", static_cast<std::int64_t>(r.application_id));
    (void)op_ici_attr_set_str(*ici, "Remote Address", r.remote_address);
    (void)op_ici_attr_set_str(*ici, "Service", r.service);
    (void)op_ici_attr_set_int64(*ici, "Remote Port", r.remote_port);
    (void)op_ici_attr_set_int64(*ici, "Local Port", r.local_port);
    (void)op_ici_attr_set_str(*ici, "Protocol", r.protocol);
    (void)op_ici_attr_set_int64(*ici, "Type of Service", r.type_of_service);
    (void)op_ici_attr_set_int64(*ici, "Sess Type", r.sess_type);
    (void)op_ici_attr_set_int64(*ici, "AAL Type", 5);
    (void)op_ici_attr_set_int64(*ici, "RSVP Parameters", 0);
    (void)op_ici_attr_set_int64(*ici, "Application Type", r.application_type);
    (void)op_ici_attr_set_int64(*ici, "Want Indication", r.want_indication ? 1 : 0);
    return ici;
}

// Sends a CLOSE or an ABORT.
KpStatus end_session(ObjId tpal_module, SessionId session, int command) {
    if (session == kNoSession) return process::kp_fail(process::KpError::InvalidArgument);
    OpenRequest r;
    auto ici = make_req_ici(r);
    if (!ici) return process::kp_fail(ici.error());
    (void)op_ici_attr_set_int64(*ici, "Session ID", static_cast<std::int64_t>(session));
    (void)op_ici_attr_set_int64(*ici, "Transport ID", transport_id_of(session_transport(session)));
    if (auto st = op_ici_install(std::move(*ici)); !st) return st;
    return op_intrpt_force_remote(command, tpal_module);
}
}  // namespace

KpResult<ObjId> tpal_module_of(ObjId module) {
    auto node = op_topo_parent(module);
    if (!node) return process::kp_fail(node.error());
    auto handles = process::oms::oms_pr_process_discover(*node, "",
                                                         {{"protocol", process::AttrValue{std::string("tpal")}}});
    if (!handles || handles->empty()) return process::kp_fail(process::KpError::NotFound);
    auto entry = op_kp_network()->registry().entry(handles->front());
    if (!entry) return process::kp_fail(process::KpError::NotFound);
    return entry->module;
}

KpStatus tpal_register_service(ObjId tpal_module, const ServiceRegistration& reg) {
    auto ici = formats::create_ici(formats::tpal_serv_reg_name);
    if (!ici) return process::kp_fail(ici.error());
    (void)op_ici_attr_set_str(*ici, "Protocol", reg.protocol);
    (void)op_ici_attr_set_str(*ici, "Service Name", reg.service_name);
    (void)op_ici_attr_set_int64(*ici, "Port", reg.port);
    (void)op_ici_attr_set_dbl(*ici, "Popularity", reg.popularity);
    (void)op_ici_attr_set_int64(*ici, "Server Type", reg.server_type);
    if (auto st = op_ici_install(std::move(*ici)); !st) return st;
    return op_intrpt_force_remote(TPALC_CMD_SERV_REG, tpal_module);
}

KpResult<OpenResult> tpal_open(ObjId tpal_module, const OpenRequest& req) {
    auto ici = make_req_ici(req);
    if (!ici) return process::kp_fail(ici.error());
    if (auto st = op_ici_install(std::move(*ici)); !st) return process::kp_fail(st.error());
    if (auto st = op_intrpt_force_remote(TPALC_CMD_OPEN, tpal_module); !st) return process::kp_fail(st.error());
    // TPAL and the transport interface ran nested inside that call and answered in the ICI.
    const auto* answered = op_kp_module()->installed_ici() ? &*op_kp_module()->installed_ici() : nullptr;
    OpenResult out;
    if (answered == nullptr) return out;
    out.session = static_cast<SessionId>(ici_int(*answered, "Session ID", 0));
    out.local_port = static_cast<int>(ici_int(*answered, "Local Port", TPALC_PORT_UNSPEC));
    out.remote_port = static_cast<int>(ici_int(*answered, "Remote Port", TPALC_PORT_UNSPEC));
    out.remote_address = ici_str(*answered, "Remote Address");
    return out;
}

KpStatus tpal_send(ObjId tpal_module, SessionId session, packet::Packet pk, std::string remote_address,
                   int remote_port) {
    if (session == kNoSession || !pk.valid()) return process::kp_fail(process::KpError::InvalidArgument);
    const ObjId self = op_id_self().value_or(process::kInvalidObjId);
    const int strm = detail::out_stream_to(self, tpal_module);
    if (strm < 0) return process::kp_fail(process::KpError::InvalidStream);
    OpenRequest r;
    r.remote_address = std::move(remote_address);
    r.remote_port = remote_port;
    auto ici = make_req_ici(r);
    if (!ici) return process::kp_fail(ici.error());
    (void)op_ici_attr_set_int64(*ici, "Session ID", static_cast<std::int64_t>(session));
    (void)op_ici_attr_set_int64(*ici, "Transport ID", transport_id_of(session_transport(session)));
    if (auto st = op_ici_install(std::move(*ici)); !st) return st;
    return op_pk_send(std::move(pk), strm);
}

KpStatus tpal_close(ObjId tpal_module, SessionId session) {
    return end_session(tpal_module, session, TPALC_CMD_CLOSE);
}
KpStatus tpal_abort(ObjId tpal_module, SessionId session) {
    return end_session(tpal_module, session, TPALC_CMD_ABORT);
}

KpResult<Indication> tpal_indication() {
    auto p = op_intrpt_ici();
    if (!p) return process::kp_fail(p.error());
    if (*p == nullptr) return process::kp_fail(process::KpError::NotFound);
    const packet::Ici& ici = **p;
    if (op_ici_format(ici).value_or(std::string{}) != formats::tpal_ind_name)
        return process::kp_fail(process::KpError::InvalidFormat);
    Indication ind;
    if (op_intrpt_type().value_or(process::IntrptType::Invalid) == process::IntrptType::Remote)
        ind.event = op_intrpt_code().value_or(0);
    ind.session = static_cast<SessionId>(ici_int(ici, "Session ID", 0));
    ind.application_id = static_cast<std::uint64_t>(ici_int(ici, "Application ID", 0));
    ind.remote_address = ici_str(ici, "Remote Address");
    ind.remote_port = static_cast<int>(ici_int(ici, "Remote Port", TPALC_PORT_UNSPEC));
    ind.sess_type = static_cast<int>(ici_int(ici, "Sess Type", 0));
    ind.application_type = static_cast<int>(ici_int(ici, "Application Type", -1));
    ind.interface_received = static_cast<std::int32_t>(ici_int(ici, "interface received", kIpv4AddrInvalid));
    return ind;
}

}  // namespace netlab::udp
