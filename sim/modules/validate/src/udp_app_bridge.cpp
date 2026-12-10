#include "udp_app_bridge.hpp"

#include <string>
#include <utility>

#include "netlab/process/module.hpp"
#include "netlab/udp/constants.hpp"
#include "netlab/udp/formats.hpp"

namespace netlab::validate {
namespace {

namespace kp = netlab::process::kp;

std::int64_t ici_int(const packet::Ici& i, std::string_view f, std::int64_t def) {
    if (auto v = kp::op_ici_attr_get_int64(i, f)) return *v;
    return def;
}
std::string ici_str(const packet::Ici& i, std::string_view f) {
    if (auto v = kp::op_ici_attr_get_str(i, f)) return *v;
    return {};
}

}  // namespace

// ---- the address book --------------------------------------------------------------------------

void TpalAddressBook::bind(std::string tpal_address, std::string ipv4) {
    name_by_ip_[ipv4] = tpal_address;
    ip_by_name_[std::move(tpal_address)] = std::move(ipv4);
}

const std::string* TpalAddressBook::ip_of(const std::string& tpal_address) const {
    auto it = ip_by_name_.find(tpal_address);
    return it == ip_by_name_.end() ? nullptr : &it->second;
}

const std::string* TpalAddressBook::name_of(const std::string& ipv4) const {
    auto it = name_by_ip_.find(ipv4);
    return it == name_by_ip_.end() ? nullptr : &it->second;
}

// ---- the transport -----------------------------------------------------------------------------

UdpDelivery::UdpDelivery(ObjId udp_module, std::shared_ptr<const TpalAddressBook> book)
    : udp_(udp_module), book_(std::move(book)) {}

int UdpDelivery::out_stream() {
    if (out_stream_resolved_) return out_stream_;
    out_stream_resolved_ = true;
    if (auto* m = kp::op_kp_module()) {
        const auto& outs = m->out_streams();
        for (std::size_t i = 0; i < outs.size(); ++i)
            if (outs[i].dest_module == udp_) {
                out_stream_ = static_cast<int>(i);
                break;
            }
    }
    return out_stream_;
}

bool UdpDelivery::open(apps::tpal::TpalRoot& root, apps::tpal::Session& s) {
    (void)root;
    if (out_stream() < 0) {
        (void)kp::op_sim_error(process::SimErrorKind::Recover,
                               "tpal udp: this tpal module has no stream to its udp module", "");
        return false;
    }
    // An active open needs the peer's network address up front: UDP is connectionless, so the
    // address is what every later datagram is sent to.
    if (s.active && book_->ip_of(s.remote_address) == nullptr) {
        ++unknown_peers_;
        (void)kp::op_sim_error(process::SimErrorKind::Recover, "tpal udp: no IP address bound to TPAL host",
                               s.remote_address);
        return false;
    }
    // Bind the local port. A passive session that shares another passive session's binding
    // (Session::bound) must not bind again: UDP answers EADDRINUSE and that would refuse an
    // open the reference accepts.
    if (s.bound) return true;
    auto ici = udp::formats::create_ici(udp::formats::udp_command_inet_name);
    if (!ici) return false;
    (void)kp::op_ici_attr_set_int64(*ici, "local_port", s.local_port);
    (void)kp::op_ici_attr_set_int64(*ici, "inet_support", 1);
    // UNSPEC: UDP resolves the stream back to us from the source of the forced interrupt, which
    // is how every application in the reference model binds a port.
    (void)kp::op_ici_attr_set_int64(*ici, "strm_index", udp::UDPC_STRM_INDEX_UNSPEC);
    (void)kp::op_ici_attr_set_int64(*ici, "status", udp::UDPC_IND_NONE);
    if (auto st = kp::op_ici_install(*ici); !st) return false;
    const auto forced = kp::op_intrpt_force_remote(udp::UDPC_COMMAND_CREATE_PORT, udp_);
    // UDP answers in the very ICI we installed - `op_ici_install` takes a copy, so the local
    // object is NOT the one it wrote into, and reading it back is the one mistake that makes
    // every open fail silently.
    std::int64_t status = udp::UDPC_IND_NONE;
    if (auto* m = kp::op_kp_module(); m != nullptr && m->installed_ici())
        status = ici_int(*m->installed_ici(), "status", udp::UDPC_IND_NONE);
    (void)kp::op_ici_install(std::nullopt);
    if (!forced || status != udp::UDPC_IND_SUCCESS) {
        (void)kp::op_sim_error(process::SimErrorKind::Recover, "tpal udp: CREATE_PORT refused for local port",
                               std::to_string(s.local_port));
        return false;
    }
    ++ports_bound_;
    return true;
}

process::KpStatus UdpDelivery::send(apps::tpal::TpalRoot& root, const apps::tpal::Session& s,
                                    packet::Packet wrapper) {
    const int strm = out_stream();
    if (strm < 0) {
        (void)kp::op_pk_destroy(wrapper);
        return process::kp_fail(process::KpError::InvalidStream);
    }
    const std::string* dest = book_->ip_of(s.remote_address);
    const std::string* src = book_->ip_of(root.address());
    if (dest == nullptr) {
        ++unknown_peers_;
        (void)kp::op_pk_destroy(wrapper);
        return process::kp_fail(process::KpError::InvalidArgument);
    }
    // One ICI per role, rewritten per datagram: the same choice the udp module makes for its own
    // request ICI, and the stale fields it leaves behind are observable (spec 4.4 step 5).
    if (!send_ici_) {
        auto created = udp::formats::create_ici(udp::formats::udp_command_inet_name);
        if (!created) {
            (void)kp::op_pk_destroy(wrapper);
            return process::kp_fail(created.error());
        }
        send_ici_ = std::move(*created);
        (void)kp::op_ici_attr_set_int64(*send_ici_, "inet_support", 1);
    }
    (void)kp::op_ici_attr_set_str(*send_ici_, "rem_addr", *dest);
    (void)kp::op_ici_attr_set_str(*send_ici_, "src_addr", src != nullptr ? *src : std::string{});
    (void)kp::op_ici_attr_set_int64(*send_ici_, "rem_port", s.remote_port);
    (void)kp::op_ici_attr_set_int64(*send_ici_, "local_port", s.local_port);
    (void)kp::op_ici_attr_set_int64(*send_ici_, "Type of Service", s.tos);
    if (auto st = kp::op_ici_install(*send_ici_); !st) {
        (void)kp::op_pk_destroy(wrapper);
        return st;
    }
    auto st = kp::op_pk_send(std::move(wrapper), strm);
    (void)kp::op_ici_install(std::nullopt);
    if (st) ++sends_;
    return st;
}

apps::tpal::TpalTransport::Arrival UdpDelivery::read_arrival(const packet::Ici& ici) const {
    Arrival a;
    const std::string ip = ici_str(ici, "rem_addr");
    if (const std::string* name = book_->name_of(ip)) {
        a.src_address = *name;
    } else {
        // The reference adopts the literal "NAT Address" for a sender with no registered TPAL
        // name (sim/docs/udp.md). Keeping the raw address here would make no session match, so
        // the counter is what a test asserts on instead of a silent zero.
        ++unknown_peers_;
        a.src_address = ip;
    }
    a.src_port = static_cast<std::int32_t>(ici_int(ici, "rem_port", apps::tpal::kPortUnspec));
    a.dest_port = static_cast<std::int32_t>(ici_int(ici, "local_port", apps::tpal::kPortUnspec));
    a.tos = static_cast<std::int32_t>(ici_int(ici, "Type of Service", 0));
    return a;
}

}  // namespace netlab::validate
