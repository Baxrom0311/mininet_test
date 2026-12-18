#include "netlab/process/kp.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "envelope.hpp"
#include "netlab/rng/distributions.hpp"

namespace netlab::process::kp {

namespace {

ProcessorModule* cur() { return detail::current_module(); }

#define NETLAB_KP_CTX(var)                                   \
    ProcessorModule* var = ::netlab::process::kp::cur();     \
    if (!(var)) return kp_fail(KpError::NoContext)

KpError map_err(packet::Errc c) {
    switch (c) {
        case packet::Errc::unknown_field: return KpError::NotFound;
        case packet::Errc::type_mismatch: return KpError::TypeMismatch;
        case packet::Errc::out_of_range: return KpError::InvalidArgument;
        case packet::Errc::invalid_format:
        case packet::Errc::duplicate_format: return KpError::InvalidFormat;
        default: return KpError::InvalidArgument;
    }
}

template <class R>
KpResult<std::size_t> field_index(const R& obj, std::string_view f) {
    const auto& fmt = obj.rec().format();
    if (!fmt) return kp_fail(KpError::InvalidFormat);
    auto i = fmt->index_of(f);
    if (!i) return kp_fail(KpError::NotFound);
    return *i;
}

// Direct typed setters on Packet/Ici go through the FieldAccess mixin; a missing format must
// surface as InvalidFormat (the mixin reports an unknown field).
template <class R, class F>
KpStatus typed_set(R& obj, F&& fn) {
    if (!obj.rec().format()) return kp_fail(KpError::InvalidFormat);
    auto s = fn();
    if (!s) return kp_fail(map_err(s.error().code));
    return {};
}

template <class R>
KpStatus rec_set(R& obj, std::string_view f, packet::Value v) {
    auto i = field_index(obj, f);
    if (!i) return kp_fail(i.error());
    auto s = obj.rec_mut().set_at(*i, std::move(v));
    if (!s) return kp_fail(map_err(s.error().code));
    return {};
}

template <class R>
KpStatus rec_set_number(R& obj, std::string_view f, std::int64_t v) {
    auto i = field_index(obj, f);
    if (!i) return kp_fail(i.error());
    const packet::FieldDef& fd = obj.rec().format()->fields()[*i];
    packet::Status s;
    switch (fd.kind) {
        case packet::FieldKind::UInt:
            if (v < 0) return kp_fail(KpError::InvalidArgument);
            s = obj.rec_mut().set_uint(f, static_cast<std::uint64_t>(v));
            break;
        case packet::FieldKind::Int: s = obj.rec_mut().set_int(f, v); break;
        case packet::FieldKind::Double: s = obj.rec_mut().set_double(f, static_cast<double>(v)); break;
        default: return kp_fail(KpError::TypeMismatch);
    }
    if (!s) return kp_fail(map_err(s.error().code));
    return {};
}

template <class R>
KpResult<packet::Value> rec_get(const R& obj, std::string_view f) {
    auto i = field_index(obj, f);
    if (!i) return kp_fail(i.error());
    return obj.rec().at(*i);
}

// `op_ici_attr_get` on an ICI: an attribute whose format declares NO default has no value until
// something writes one, and the get FAILS for it (finding K2). That third state is what
// `ip_encap_v4.pr.c:394-397` uses to tell "the higher layer did not name a multicast major port"
// (warn, then use 0) from a port it did name as 0. Scoped to ICIs deliberately: the evidence is the
// `.ic.m` files and the ICI call sites, and `op_pk_nfd_get` keeps returning the value whether the
// field is set or not, which is why `tcp_conn_v3.pr.c:6227` guards it with `op_pk_nfd_is_set`
// rather than relying on the get to fail.
KpResult<packet::Value> ici_get(const packet::Ici& ici, std::string_view f) {
    auto i = field_index(ici, f);
    if (!i) return kp_fail(i.error());
    if (!ici.rec().is_set(*i)) return kp_fail(KpError::NotFound);
    return ici.rec().at(*i);
}

KpResult<std::int64_t> value_to_int(const packet::Value& v) {
    switch (v.index()) {
        case 0: {
            const auto u = std::get<0>(v);
            if (u > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return kp_fail(KpError::InvalidArgument);
            return static_cast<std::int64_t>(u);
        }
        case 1: return std::get<1>(v);
        case 2: {
            const double d = std::get<2>(v);
            // the cast is undefined outside the int64 range, so check before converting
            if (!std::isfinite(d) || d < -9.2233720368547758e18 || d >= 9.2233720368547758e18)
                return kp_fail(KpError::InvalidArgument);
            return static_cast<std::int64_t>(d);
        }
        default: return kp_fail(KpError::TypeMismatch);
    }
}

KpResult<double> value_to_double(const packet::Value& v) {
    switch (v.index()) {
        case 0: return static_cast<double>(std::get<0>(v));
        case 1: return static_cast<double>(std::get<1>(v));
        case 2: return std::get<2>(v);
        default: return kp_fail(KpError::TypeMismatch);
    }
}


std::uint64_t value_bits(const packet::FieldDef& fd, const packet::Value& v) {
    // A nested-packet field of a declared size is charged that size whatever it holds, zero
    // included, so this has to be asked before the "zero means variable" rule (finding K4).
    if (fd.kind == packet::FieldKind::Packet && fd.packet_size == packet::PacketFieldSize::Declared)
        return fd.bits;
    if (fd.bits != 0) return fd.bits;
    switch (v.index()) {
        case 3: return std::get<3>(v).size() * 8;
        case 4: return std::get<4>(v).size() * 8;
        case 5: return std::get<5>(v) ? std::get<5>(v)->size_bits() : 0;
        default: return 0;
    }
}

KpResult<ProcessorModule*> module_same_partition(ProcessorModule* m, ObjId id) {
    if (id == m->objid()) return m;
    ProcessorModule* o = m->network().module(id);
    if (!o) return kp_fail(KpError::InvalidObject);
    if (o->partition() != m->partition()) return kp_fail(KpError::CrossPartition);
    return o;
}

KpResult<Process*> current_process(ProcessorModule* m) {
    Process* p = m->current();
    if (!p) return kp_fail(KpError::NoContext);
    return p;
}

std::string join(std::initializer_list<std::string_view> parts) {
    std::string out;
    for (auto p : parts) {
        if (p.empty()) continue;
        if (!out.empty()) out.push_back(' ');
        out += p;
    }
    return out;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

}  // namespace

// ---- context ---------------------------------------------------------------------------------

bool op_kp_in_context() { return cur() != nullptr; }
ProcessorModule* op_kp_module() { return cur(); }
Network* op_kp_network() { return cur() ? &cur()->network() : nullptr; }
KpResult<ProcessorModule*> op_kp_module_of(ObjId module) {
    NETLAB_KP_CTX(m);
    ProcessorModule* o = m->network().module(module);
    if (!o) return kp_fail(KpError::InvalidObject);
    return o;
}

// ---- interrupts ------------------------------------------------------------------------------

KpResult<IntrptType> op_intrpt_type() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    return in->type;
}
KpResult<int> op_intrpt_code() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    return in->code;
}
KpResult<int> op_intrpt_strm() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    if (in->type != IntrptType::Stream && in->type != IntrptType::Access) return kp_fail(KpError::WrongInterrupt);
    return in->strm;
}
KpResult<int> op_intrpt_stat() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    if (in->type != IntrptType::Stat) return kp_fail(KpError::WrongInterrupt);
    return in->stat;
}
KpResult<double> op_intrpt_stat_value() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    if (in->type != IntrptType::Stat) return kp_fail(KpError::WrongInterrupt);
    return in->stat_value;
}
KpResult<ObjId> op_intrpt_source() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    return in->source;
}
KpResult<const packet::Ici*> op_intrpt_ici() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    return in->ici ? &*in->ici : nullptr;
}
KpResult<packet::Ici*> op_intrpt_ici_mut() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    if (in->ici_owner == kInvalidObjId) return kp_fail(KpError::NotFound);
    ProcessorModule* owner = m->network().module(in->ici_owner);
    if (!owner) return kp_fail(KpError::NotFound);
    packet::Ici* ici = owner->installed_ici_mut();
    if (!ici) return kp_fail(KpError::NotFound);
    return ici;
}
KpResult<void*> op_intrpt_state_ptr_get() {
    NETLAB_KP_CTX(m);
    const Interrupt* in = m->current_interrupt();
    if (!in) return kp_fail(KpError::NoContext);
    return in->state;
}
KpResult<Evhandle> op_intrpt_schedule_self(SimTime at, int code) {
    NETLAB_KP_CTX(m);
    return m->schedule_self(at, code);
}
KpResult<Evhandle> op_intrpt_schedule_self(double at_seconds, int code) {
    return op_intrpt_schedule_self(SimTime::from_seconds(at_seconds), code);
}
KpResult<Evhandle> op_intrpt_schedule_remote(SimTime at, int code, ObjId module) {
    NETLAB_KP_CTX(m);
    return m->schedule_remote(at, code, module);
}
KpResult<Evhandle> op_intrpt_schedule_remote(double at_seconds, int code, ObjId module) {
    return op_intrpt_schedule_remote(SimTime::from_seconds(at_seconds), code, module);
}
KpResult<Evhandle> op_intrpt_schedule_process(ProHandle h, SimTime at, int code) {
    NETLAB_KP_CTX(m);
    return m->schedule_process(h, at, code);
}
KpResult<Evhandle> op_intrpt_schedule_process(ProHandle h, double at_seconds, int code) {
    return op_intrpt_schedule_process(h, SimTime::from_seconds(at_seconds), code);
}
KpResult<Evhandle> op_intrpt_schedule_call(SimTime at, int code, std::function<void(void*)> fn, void* arg) {
    NETLAB_KP_CTX(m);
    return m->schedule_call(at, code, std::move(fn), arg);
}
KpResult<Evhandle> op_intrpt_schedule_call(double at_seconds, int code, std::function<void(void*)> fn, void* arg) {
    return op_intrpt_schedule_call(SimTime::from_seconds(at_seconds), code, std::move(fn), arg);
}
KpStatus op_intrpt_force_remote(int code, ObjId module) {
    NETLAB_KP_CTX(m);
    return m->force_remote(code, module);
}
KpStatus op_intrpt_disable(IntrptType type, int index, bool /*discard_pending*/) {
    NETLAB_KP_CTX(m);
    m->set_intrpt_enabled(type, index, false);
    return {};
}
KpStatus op_intrpt_enable(IntrptType type, int index) {
    NETLAB_KP_CTX(m);
    m->set_intrpt_enabled(type, index, true);
    return {};
}
KpResult<std::size_t> op_intrpt_clear_self() {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    return m->clear_self_intrpts(p ? (*p)->self() : ProHandle{});
}
KpStatus op_intrpt_enable_all() {
    NETLAB_KP_CTX(m);
    m->enable_all_intrpts();
    return {};
}
KpStatus op_intrpt_port_register() { return kp_fail(KpError::Unimplemented); }
KpStatus op_intrpt_port_deregister() { return kp_fail(KpError::Unimplemented); }
KpStatus op_intrpt_type_register() { return kp_fail(KpError::Unimplemented); }

// ---- events ----------------------------------------------------------------------------------

bool op_ev_valid(const Evhandle& h) { return h.valid(); }
KpResult<bool> op_ev_pending(const Evhandle& h) {
    NETLAB_KP_CTX(m);
    return m->ev_pending(h);
}
KpStatus op_ev_cancel(const Evhandle& h) {
    NETLAB_KP_CTX(m);
    return m->ev_cancel(h);
}
KpStatus op_ev_cancel_if_pending(const Evhandle& h) {
    NETLAB_KP_CTX(m);
    if (!h.valid()) return kp_fail(KpError::InvalidHandle);
    if (!m->ev_pending(h)) return {};
    return m->ev_cancel(h);
}
KpStatus op_ev_cancel_if_valid(const Evhandle& h) {
    if (!h.valid()) return {};
    return op_ev_cancel_if_pending(h);
}
SimTime op_ev_time(const Evhandle& h) { return h.time; }
int op_ev_code(const Evhandle& h) { return h.code; }
IntrptType op_ev_type(const Evhandle& h) { return h.type; }
std::uint64_t op_ev_id(const Evhandle& h) { return h.id; }
bool op_ev_equal(const Evhandle& a, const Evhandle& b) { return a == b; }
KpResult<Evhandle> op_ev_current() {
    NETLAB_KP_CTX(m);
    if (!m->current_interrupt()) return kp_fail(KpError::NoContext);
    return m->current_evhandle();
}
KpStatus op_ev_state_install(void* state, void* /*print_proc*/) {
    NETLAB_KP_CTX(m);
    m->install_state(state);
    return {};
}
KpResult<void*> op_ev_state(const Evhandle&) { return kp_fail(KpError::Unimplemented); }
KpResult<ObjId> op_ev_src_id(const Evhandle&) { return kp_fail(KpError::Unimplemented); }
KpResult<const packet::Ici*> op_ev_ici(const Evhandle&) { return kp_fail(KpError::Unimplemented); }
std::uint64_t op_ev_count() {
    ProcessorModule* m = cur();
    return m ? m->network().sim().events_executed() : 0;
}
KpResult<std::string> op_ev_id_str_get(const Evhandle& h) {
    if (!h.valid()) return kp_fail(KpError::InvalidHandle);
    return "ev " + std::to_string(h.module) + ":" + std::to_string(h.id);
}

// ---- packets ---------------------------------------------------------------------------------

KpResult<packet::Packet> op_pk_create(std::uint64_t size_bits) {
    NETLAB_KP_CTX(m);
    auto pk = packet::Packet::abstract(m->network().packet_ids(m->partition()), m->now(), size_bits);
    pk.attrs_mut().creator = m->objid();
    return pk;
}
KpResult<packet::Packet> op_pk_create_fmt(std::string_view format) {
    NETLAB_KP_CTX(m);
    auto fmt = m->network().formats().find(format);
    if (!fmt) return kp_fail(KpError::InvalidFormat);
    auto pk = packet::Packet::create(m->network().packet_ids(m->partition()), m->now(), fmt);
    pk.attrs_mut().creator = m->objid();
    return pk;
}
KpStatus op_pk_destroy(packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    pk = packet::Packet{};  // the body (fields, payload, ICI, attributes) is freed with it
    return {};
}
KpResult<packet::Packet> op_pk_copy(const packet::Packet& pk) {
    NETLAB_KP_CTX(m);
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.clone(m->network().packet_ids(m->partition()));  // attributes travel with the body
}
KpResult<packet::PacketId> op_pk_id(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.id();
}
KpResult<packet::PacketId> op_pk_tree_id(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.parent_id() ? pk.parent_id() : pk.id();
}
KpResult<std::string> op_pk_id_str_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return "pk " + std::to_string(pk.id());
}
KpResult<SimTime> op_pk_creation_time_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.creation_time();
}
KpResult<ObjId> op_pk_creation_mod_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    const std::uint64_t c = pk.attrs().creator;
    if (c == packet::kNoOwner) return kp_fail(KpError::NotFound);
    return static_cast<ObjId>(c);
}
KpResult<std::uint64_t> op_pk_total_size_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.size_bits();
}
// Installs the total by solving for this layer's STRUCTURAL size and clearing the bulk. The
// reference solves for the bulk instead and keeps the declared field sizes
// (`ethernet/ethernet_mac_v2.pr.c:1391` and `ip/ip_rte_support.ex.c:5077` test the return value
// because that can fail when the structure already occupies more than the requested total). It
// can afford to, because its application formats declare their fields as pseudo fields of size
// zero; ours declare real widths, and several of our models set the total BEFORE writing a
// variable-width field, so solving for the bulk would let that write push the total past the
// size the model asked for. The total is the same either way; what differs is whether a later
// field write moves it, and what `op_pk_bulk_size_get` then reports. Recorded as finding K10.
KpStatus op_pk_total_size_set(packet::Packet& pk, std::uint64_t bits) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    const std::uint64_t payload = pk.payload() ? pk.payload()->size_bits() : 0;
    if (bits < payload) return kp_fail(KpError::InvalidArgument);
    pk.set_bulk_size(0);
    pk.set_abstract_size(bits - payload);
    return {};
}
KpResult<std::uint64_t> op_pk_bulk_size_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.bulk_size();
}
// Unstructured bulk, ADDED to the sizes the format's fields declare. `ip/ip_encap_v4.pr.c:494-549`
// relies on exactly that: the datagram's `data` field is declared zero-sized so that this call can
// carry the encapsulated payload's size while the 160-bit header field still counts.
KpStatus op_pk_bulk_size_set(packet::Packet& pk, std::uint64_t bits) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    pk.set_bulk_size(bits);
    return {};
}
KpResult<std::string> op_pk_format(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.format() ? pk.format()->name() : std::string{};
}
KpStatus op_pk_format_print_proc_set() { return kp_fail(KpError::Unimplemented); }
KpStatus op_pk_print(const packet::Packet& pk) {
    NETLAB_KP_CTX(m);
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    m->network().log_at(*m, m->hname() + ": packet " + std::to_string(pk.id()) + " format='" +
                     (pk.format() ? pk.format()->name() : std::string{}) + "' size=" + std::to_string(pk.size_bits()) +
                     " created=" + to_string(pk.creation_time()));
    return {};
}

KpStatus op_pk_nfd_set(packet::Packet& pk, std::string_view field, packet::Value v) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return rec_set(pk, field, std::move(v));
}
KpStatus op_pk_nfd_set_int32(packet::Packet& pk, std::string_view field, std::int32_t v) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return rec_set_number(pk, field, v);
}
KpStatus op_pk_nfd_set_int64(packet::Packet& pk, std::string_view field, std::int64_t v) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return rec_set_number(pk, field, v);
}
KpStatus op_pk_nfd_set_dbl(packet::Packet& pk, std::string_view field, double v) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return typed_set(pk, [&] { return pk.set_double(field, v); });
}
KpStatus op_pk_nfd_set_objid(packet::Packet& pk, std::string_view field, ObjId v) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return rec_set_number(pk, field, static_cast<std::int64_t>(v));
}
KpStatus op_pk_nfd_set_pkt(packet::Packet& pk, std::string_view field, packet::Packet inner) {
    if (!pk.valid() || !inner.valid()) return kp_fail(KpError::InvalidArgument);
    return typed_set(pk, [&] { return pk.set_packet(field, inner); });
}
KpStatus op_pk_nfd_set_ptr(packet::Packet& pk, std::string_view field, void* p) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return typed_set(pk, [&] { return pk.set_uint(field, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p))); });
}
KpResult<packet::Value> op_pk_nfd_get(const packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return rec_get(pk, field);
}
KpResult<std::int32_t> op_pk_nfd_get_int32(const packet::Packet& pk, std::string_view field) {
    auto v = op_pk_nfd_get(pk, field);
    if (!v) return kp_fail(v.error());
    auto i = value_to_int(*v);
    if (!i) return kp_fail(i.error());
    if (*i < std::numeric_limits<std::int32_t>::min() || *i > std::numeric_limits<std::int32_t>::max())
        return kp_fail(KpError::InvalidArgument);
    return static_cast<std::int32_t>(*i);
}
KpResult<std::int64_t> op_pk_nfd_get_int64(const packet::Packet& pk, std::string_view field) {
    auto v = op_pk_nfd_get(pk, field);
    if (!v) return kp_fail(v.error());
    return value_to_int(*v);
}
KpResult<double> op_pk_nfd_get_dbl(const packet::Packet& pk, std::string_view field) {
    auto v = op_pk_nfd_get(pk, field);
    if (!v) return kp_fail(v.error());
    return value_to_double(*v);
}
KpResult<ObjId> op_pk_nfd_get_objid(const packet::Packet& pk, std::string_view field) {
    auto i = op_pk_nfd_get_int64(pk, field);
    if (!i) return kp_fail(i.error());
    if (*i < 0 || *i >= static_cast<std::int64_t>(kInvalidObjId)) return kp_fail(KpError::InvalidArgument);
    return static_cast<ObjId>(*i);
}
KpResult<packet::Packet> op_pk_nfd_get_pkt(packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto i = field_index(pk, field);
    if (!i) return kp_fail(i.error());
    auto inner = pk.get_packet(field);
    if (!inner) return kp_fail(map_err(inner.error().code));
    if (!inner->valid()) return kp_fail(KpError::NotFound);
    // A destructive get hands the nested packet to the caller and leaves the field empty, which is
    // a strip: the value goes back to nil AND the field reads unset (finding K3).
    (void)pk.rec_mut().set_at(*i, packet::default_value(packet::FieldKind::Packet));
    pk.rec_mut().clear_set(*i);
    return *inner;
}
KpResult<void*> op_pk_nfd_get_ptr(const packet::Packet& pk, std::string_view field) {
    auto v = op_pk_nfd_get(pk, field);
    if (!v) return kp_fail(v.error());
    if (v->index() != 0) return kp_fail(KpError::TypeMismatch);
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(std::get<0>(*v)));
}
KpResult<packet::Packet> op_pk_nfd_access_pkt(const packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto inner = pk.get_packet(field);
    if (!inner) return kp_fail(map_err(inner.error().code));
    if (!inner->valid()) return kp_fail(KpError::NotFound);
    return *inner;
}
KpResult<packet::Value> op_pk_nfd_access(const packet::Packet& pk, std::string_view field) { return op_pk_nfd_get(pk, field); }
KpResult<bool> op_pk_nfd_is_set(const packet::Packet& pk, std::string_view field) {
    // The per-field flag, not a guess from the value. Finding K3: this used to recompute "is set"
    // as "differs from zero", so a legal 0, 0.0, "" or empty byte string read back as unset.
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto i = field_index(pk, field);
    if (!i) return kp_fail(i.error());
    return pk.rec().is_set(*i);
}
KpResult<bool> op_pk_nfd_exists(const packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    if (!pk.format()) return false;
    return pk.format()->index_of(field).has_value();
}
KpStatus op_pk_nfd_strip(packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto i = field_index(pk, field);
    if (!i) return kp_fail(i.error());
    auto s = pk.rec_mut().set_at(*i, packet::initial_value(pk.format()->fields()[*i]));
    if (!s) return kp_fail(map_err(s.error().code));
    // A strip puts the field back to how the format declares it: the declared default (finding K1
    // -- this used to reset to a bare zero regardless) and unset (finding K3).
    pk.rec_mut().clear_set(*i);
    return {};
}
KpResult<std::uint64_t> op_pk_nfd_size(const packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto i = field_index(pk, field);
    if (!i) return kp_fail(i.error());
    return value_bits(pk.format()->fields()[*i], pk.rec().at(*i));
}
KpStatus op_pk_nfd_size_set() { return kp_fail(KpError::Unimplemented); }
KpResult<std::size_t> op_pk_nfd_name_to_index(const packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return field_index(pk, field);
}
KpResult<packet::FieldKind> op_pk_nfd_type(const packet::Packet& pk, std::string_view field) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    auto i = field_index(pk, field);
    if (!i) return kp_fail(i.error());
    return pk.format()->fields()[*i].kind;
}

KpStatus op_pk_fd_set(packet::Packet& pk, std::size_t index, packet::Value v) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    auto s = pk.rec_mut().set_at(index, std::move(v));
    if (!s) return kp_fail(map_err(s.error().code));
    return {};
}
KpResult<packet::Value> op_pk_fd_get(const packet::Packet& pk, std::size_t index) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    return pk.rec().at(index);
}
KpResult<std::size_t> op_pk_fd_max_index(const packet::Packet& pk) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (pk.format()->fields().empty()) return kp_fail(KpError::NotFound);
    return pk.format()->fields().size() - 1;
}
KpResult<std::uint64_t> op_pk_fd_size(const packet::Packet& pk, std::size_t index) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    return value_bits(pk.format()->fields()[index], pk.rec().at(index));
}
KpStatus op_pk_fd_strip(packet::Packet& pk, std::size_t index) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    auto s = pk.rec_mut().set_at(index, packet::initial_value(pk.format()->fields()[index]));
    if (!s) return kp_fail(map_err(s.error().code));
    // See op_pk_nfd_strip: the declared default (K1) and unset (K3).
    pk.rec_mut().clear_set(index);
    return {};
}
KpResult<bool> op_pk_fd_is_set(const packet::Packet& pk, std::size_t index) {
    // See op_pk_nfd_is_set: the flag, not the value (finding K3).
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    if (pk.format() == nullptr || index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    return pk.rec().is_set(index);
}

namespace {
// Typed indexed-field setters go through the record's numeric conversion so an int32 written to
// a double field lands as a double, like OPNET's typed setters.
KpStatus fd_set_number(packet::Packet& pk, std::size_t index, std::int64_t v) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    const packet::FieldDef& fd = pk.format()->fields()[index];
    switch (fd.kind) {
        case packet::FieldKind::UInt:
            if (v < 0) return kp_fail(KpError::InvalidArgument);
            return op_pk_fd_set(pk, index, packet::Value{static_cast<std::uint64_t>(v)});
        case packet::FieldKind::Int: return op_pk_fd_set(pk, index, packet::Value{v});
        case packet::FieldKind::Double: return op_pk_fd_set(pk, index, packet::Value{static_cast<double>(v)});
        default: return kp_fail(KpError::TypeMismatch);
    }
}
}  // namespace

KpStatus op_pk_fd_set_int32(packet::Packet& pk, std::size_t index, std::int32_t v) {
    return fd_set_number(pk, index, v);
}
KpStatus op_pk_fd_set_int64(packet::Packet& pk, std::size_t index, std::int64_t v) {
    return fd_set_number(pk, index, v);
}
KpStatus op_pk_fd_set_dbl(packet::Packet& pk, std::size_t index, double v) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    if (pk.format()->fields()[index].kind != packet::FieldKind::Double) return fd_set_number(pk, index, static_cast<std::int64_t>(v));
    return op_pk_fd_set(pk, index, packet::Value{v});
}
KpStatus op_pk_fd_set_objid(packet::Packet& pk, std::size_t index, ObjId v) {
    return fd_set_number(pk, index, static_cast<std::int64_t>(v));
}
KpStatus op_pk_fd_set_pkid(packet::Packet& pk, std::size_t index, packet::PacketId v) {
    if (v > static_cast<packet::PacketId>(std::numeric_limits<std::int64_t>::max())) return kp_fail(KpError::InvalidArgument);
    return fd_set_number(pk, index, static_cast<std::int64_t>(v));
}
KpStatus op_pk_fd_set_ptr(packet::Packet& pk, std::size_t index, void* p) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    if (pk.format()->fields()[index].kind != packet::FieldKind::UInt) return kp_fail(KpError::TypeMismatch);
    return op_pk_fd_set(pk, index, packet::Value{static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p))});
}
KpStatus op_pk_fd_set_info(packet::Packet& pk, std::size_t index, void* p) { return op_pk_fd_set_ptr(pk, index, p); }
KpStatus op_pk_fd_set_pkt(packet::Packet& pk, std::size_t index, packet::Packet inner) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    if (pk.format()->fields()[index].kind != packet::FieldKind::Packet) return kp_fail(KpError::TypeMismatch);
    return op_pk_fd_set(pk, index, packet::Value{packet::nested(std::move(inner))});
}
KpResult<std::int32_t> op_pk_fd_get_int32(const packet::Packet& pk, std::size_t index) {
    auto i = op_pk_fd_get_int64(pk, index);
    if (!i) return kp_fail(i.error());
    if (*i < std::numeric_limits<std::int32_t>::min() || *i > std::numeric_limits<std::int32_t>::max())
        return kp_fail(KpError::InvalidArgument);
    return static_cast<std::int32_t>(*i);
}
KpResult<std::int64_t> op_pk_fd_get_int64(const packet::Packet& pk, std::size_t index) {
    auto v = op_pk_fd_get(pk, index);
    if (!v) return kp_fail(v.error());
    return value_to_int(*v);
}
KpResult<double> op_pk_fd_get_dbl(const packet::Packet& pk, std::size_t index) {
    auto v = op_pk_fd_get(pk, index);
    if (!v) return kp_fail(v.error());
    return value_to_double(*v);
}
KpResult<ObjId> op_pk_fd_get_objid(const packet::Packet& pk, std::size_t index) {
    auto i = op_pk_fd_get_int64(pk, index);
    if (!i) return kp_fail(i.error());
    if (*i < 0 || *i >= static_cast<std::int64_t>(kInvalidObjId)) return kp_fail(KpError::InvalidArgument);
    return static_cast<ObjId>(*i);
}
KpResult<packet::PacketId> op_pk_fd_get_pkid(const packet::Packet& pk, std::size_t index) {
    auto i = op_pk_fd_get_int64(pk, index);
    if (!i) return kp_fail(i.error());
    if (*i < 0) return kp_fail(KpError::InvalidArgument);
    return static_cast<packet::PacketId>(*i);
}
KpResult<void*> op_pk_fd_get_ptr(const packet::Packet& pk, std::size_t index) {
    auto v = op_pk_fd_get(pk, index);
    if (!v) return kp_fail(v.error());
    if (v->index() != 0) return kp_fail(KpError::TypeMismatch);
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(std::get<0>(*v)));
}
KpResult<packet::Packet> op_pk_fd_get_pkt(packet::Packet& pk, std::size_t index) {
    if (!pk.valid() || !pk.format()) return kp_fail(KpError::InvalidFormat);
    if (index >= pk.format()->fields().size()) return kp_fail(KpError::NotFound);
    auto v = pk.rec().at(index);
    if (v.index() != 5 || !std::get<5>(v) || !std::get<5>(v)->valid()) return kp_fail(KpError::NotFound);
    packet::Packet inner = *std::get<5>(v);
    // See op_pk_nfd_get_pkt: a destructive get is a strip of that field (finding K3).
    (void)pk.rec_mut().set_at(index, packet::default_value(packet::FieldKind::Packet));
    pk.rec_mut().clear_set(index);
    return inner;
}
KpResult<void*> op_pk_fd_access_ptr(const packet::Packet& pk, std::size_t index) { return op_pk_fd_get_ptr(pk, index); }
KpResult<void*> op_pk_fd_access_read_only_ptr(const packet::Packet& pk, std::size_t index) {
    return op_pk_fd_get_ptr(pk, index);
}
KpResult<void*> op_pk_nfd_access_read_only_ptr(const packet::Packet& pk, std::string_view field) {
    return op_pk_nfd_get_ptr(pk, field);
}
KpResult<std::size_t> op_pk_name_to_index(std::string_view format, std::string_view field) {
    NETLAB_KP_CTX(m);
    auto fmt = m->network().formats().find(format);
    if (!fmt) return kp_fail(KpError::InvalidFormat);
    auto i = fmt->index_of(field);
    if (!i) return kp_fail(KpError::NotFound);
    return *i;
}
KpStatus op_pk_bcast_unique() { return kp_fail(KpError::Unimplemented); }

KpStatus op_pk_encap(packet::Packet& outer, packet::Packet inner) {
    if (!outer.valid() || !inner.valid()) return kp_fail(KpError::InvalidArgument);
    outer.encapsulate(std::move(inner));
    return {};
}
KpResult<packet::Packet> op_pk_decap(packet::Packet& outer) {
    if (!outer.valid()) return kp_fail(KpError::InvalidArgument);
    auto inner = outer.decapsulate();
    if (!inner) return kp_fail(KpError::NotFound);
    return std::move(*inner);
}
KpResult<packet::Packet> op_pk_encap_pk_get(packet::Packet& outer) { return op_pk_decap(outer); }
KpResult<const packet::Packet*> op_pk_encap_pk_access(const packet::Packet& outer) {
    if (!outer.valid()) return kp_fail(KpError::InvalidArgument);
    return outer.payload();
}
KpStatus op_pk_encap_flag_set() { return kp_fail(KpError::Unimplemented); }
KpResult<bool> op_pk_encap_flag_is_set() { return kp_fail(KpError::Unimplemented); }

KpStatus op_pk_ici_set(packet::Packet& pk, packet::Ici ici) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    pk.set_ici(std::move(ici));
    return {};
}
KpResult<const packet::Ici*> op_pk_ici_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.ici();
}
KpStatus op_pk_priority_set(packet::Packet& pk, double priority) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    pk.attrs_mut().priority = priority;
    return {};
}
KpResult<double> op_pk_priority_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    return pk.attrs().priority;
}
KpStatus op_pk_stamp(packet::Packet& pk) {
    NETLAB_KP_CTX(m);
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    packet::Attrs& a = pk.attrs_mut();
    a.stamp_time = m->now();
    a.stamp_owner = m->objid();
    return {};
}
KpResult<SimTime> op_pk_stamp_time_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    if (pk.attrs().stamp_owner == packet::kNoOwner) return kp_fail(KpError::NotFound);
    return pk.attrs().stamp_time;
}
KpResult<ObjId> op_pk_stamp_mod_get(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    if (pk.attrs().stamp_owner == packet::kNoOwner) return kp_fail(KpError::NotFound);
    return static_cast<ObjId>(pk.attrs().stamp_owner);
}

KpStatus op_pk_send(packet::Packet pk, int outstrm) {
    NETLAB_KP_CTX(m);
    return m->pk_send(std::move(pk), outstrm, SimTime{}, false, false);
}
KpStatus op_pk_send_delayed(packet::Packet pk, int outstrm, SimTime delay) {
    NETLAB_KP_CTX(m);
    return m->pk_send(std::move(pk), outstrm, delay, false, false);
}
KpStatus op_pk_send_delayed(packet::Packet pk, int outstrm, double delay_seconds) {
    return op_pk_send_delayed(std::move(pk), outstrm, SimTime::from_seconds(delay_seconds));
}
KpStatus op_pk_send_forced(packet::Packet pk, int outstrm) {
    NETLAB_KP_CTX(m);
    return m->pk_send(std::move(pk), outstrm, SimTime{}, false, true);
}
KpStatus op_pk_send_quiet(packet::Packet pk, int outstrm) {
    NETLAB_KP_CTX(m);
    return m->pk_send(std::move(pk), outstrm, SimTime{}, true, false);
}
KpStatus op_pk_deliver(packet::Packet pk, ObjId module, int instrm) {
    NETLAB_KP_CTX(m);
    return m->pk_deliver(std::move(pk), module, instrm, SimTime{}, false, false);
}
KpStatus op_pk_deliver_delayed(packet::Packet pk, ObjId module, int instrm, SimTime delay) {
    NETLAB_KP_CTX(m);
    return m->pk_deliver(std::move(pk), module, instrm, delay, false, false);
}
KpStatus op_pk_deliver_forced(packet::Packet pk, ObjId module, int instrm) {
    NETLAB_KP_CTX(m);
    return m->pk_deliver(std::move(pk), module, instrm, SimTime{}, false, true);
}
KpStatus op_pk_deliver_quiet(packet::Packet pk, ObjId module, int instrm) {
    NETLAB_KP_CTX(m);
    return m->pk_deliver(std::move(pk), module, instrm, SimTime{}, true, false);
}
KpResult<packet::Packet> op_pk_get(int instrm) {
    NETLAB_KP_CTX(m);
    return m->pk_get(instrm);
}

// ---- streams ---------------------------------------------------------------------------------

KpResult<SimTime> op_q_insert_time(const packet::Packet& pk) {
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    if (pk.attrs().queue_time == SimTime::max()) return kp_fail(KpError::NotFound);
    return pk.attrs().queue_time;
}
KpResult<SimTime> op_q_wait_time(const packet::Packet& pk) {
    NETLAB_KP_CTX(m);
    auto t = op_q_insert_time(pk);
    if (!t) return kp_fail(t.error());
    return m->now() - *t;
}

KpResult<bool> op_strm_empty(int instrm) {
    NETLAB_KP_CTX(m);
    return m->strm_empty(instrm);
}
KpStatus op_strm_flush(int instrm) {
    NETLAB_KP_CTX(m);
    return m->strm_flush(instrm);
}
KpStatus op_strm_access(int instrm) {
    NETLAB_KP_CTX(m);
    return m->strm_access(instrm);
}

// ---- ICIs ------------------------------------------------------------------------------------

KpResult<packet::Ici> op_ici_create(std::string_view format) {
    NETLAB_KP_CTX(m);
    auto fmt = m->network().formats().find(format);
    if (!fmt) return kp_fail(KpError::InvalidFormat);
    return packet::Ici(fmt);
}
KpStatus op_ici_destroy(packet::Ici& ici) {
    ici = packet::Ici{};
    return {};
}
KpStatus op_ici_install(std::optional<packet::Ici> ici) {
    NETLAB_KP_CTX(m);
    m->install_ici(std::move(ici));
    return {};
}
KpStatus op_ici_attr_set(packet::Ici& ici, std::string_view attr, packet::Value v) { return rec_set(ici, attr, std::move(v)); }
KpStatus op_ici_attr_set_int32(packet::Ici& ici, std::string_view attr, std::int32_t v) { return rec_set_number(ici, attr, v); }
KpStatus op_ici_attr_set_int64(packet::Ici& ici, std::string_view attr, std::int64_t v) { return rec_set_number(ici, attr, v); }
KpStatus op_ici_attr_set_dbl(packet::Ici& ici, std::string_view attr, double v) {
    return typed_set(ici, [&] { return ici.set_double(attr, v); });
}
KpStatus op_ici_attr_set_ptr(packet::Ici& ici, std::string_view attr, void* p) {
    return typed_set(ici, [&] { return ici.set_uint(attr, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p))); });
}
KpStatus op_ici_attr_set_str(packet::Ici& ici, std::string_view attr, std::string v) {
    return typed_set(ici, [&] { return ici.set_string(attr, std::move(v)); });
}
KpResult<packet::Value> op_ici_attr_get(const packet::Ici& ici, std::string_view attr) { return ici_get(ici, attr); }
KpResult<std::int32_t> op_ici_attr_get_int32(const packet::Ici& ici, std::string_view attr) {
    auto v = ici_get(ici, attr);
    if (!v) return kp_fail(v.error());
    auto i = value_to_int(*v);
    if (!i) return kp_fail(i.error());
    if (*i < std::numeric_limits<std::int32_t>::min() || *i > std::numeric_limits<std::int32_t>::max())
        return kp_fail(KpError::InvalidArgument);
    return static_cast<std::int32_t>(*i);
}
KpResult<std::int64_t> op_ici_attr_get_int64(const packet::Ici& ici, std::string_view attr) {
    auto v = ici_get(ici, attr);
    if (!v) return kp_fail(v.error());
    return value_to_int(*v);
}
KpResult<double> op_ici_attr_get_dbl(const packet::Ici& ici, std::string_view attr) {
    auto v = ici_get(ici, attr);
    if (!v) return kp_fail(v.error());
    return value_to_double(*v);
}
KpResult<void*> op_ici_attr_get_ptr(const packet::Ici& ici, std::string_view attr) {
    auto v = ici_get(ici, attr);
    if (!v) return kp_fail(v.error());
    if (v->index() != 0) return kp_fail(KpError::TypeMismatch);
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(std::get<0>(*v)));
}
KpResult<std::string> op_ici_attr_get_str(const packet::Ici& ici, std::string_view attr) {
    auto v = ici_get(ici, attr);
    if (!v) return kp_fail(v.error());
    if (v->index() != 3) return kp_fail(KpError::TypeMismatch);
    return std::get<3>(*v);
}
KpResult<bool> op_ici_attr_exists(const packet::Ici& ici, std::string_view attr) {
    if (!ici.format()) return false;
    return ici.format()->index_of(attr).has_value();
}
KpResult<std::string> op_ici_format(const packet::Ici& ici) {
    if (!ici.format()) return kp_fail(KpError::InvalidFormat);
    return ici.format()->name();
}
KpStatus op_ici_print(const packet::Ici& ici) {
    NETLAB_KP_CTX(m);
    m->network().log_at(*m, m->hname() + ": ici format='" + (ici.format() ? ici.format()->name() : std::string{}) + "'");
    return {};
}
KpResult<std::uint64_t> op_ici_id(const packet::Ici&) { return kp_fail(KpError::Unimplemented); }
KpStatus op_ici_format_print_proc_set() { return kp_fail(KpError::Unimplemented); }

// ---- statistics ------------------------------------------------------------------------------

KpResult<Stathandle> op_stat_reg(std::string_view name, int index, StatScope scope) {
    NETLAB_KP_CTX(m);
    return m->stat_reg(name, index, scope);
}
KpStatus op_stat_write(const Stathandle& h, double v) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    return (*o)->stat_write(h, v, m->now());
}
KpStatus op_stat_write_t(const Stathandle& h, double v, SimTime t) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    return (*o)->stat_write(h, v, t);
}
KpStatus op_stat_write_t(const Stathandle& h, double v, double t_seconds) {
    return op_stat_write_t(h, v, SimTime::from_seconds(t_seconds));
}
KpResult<double> op_stat_read(const Stathandle& h) {
    NETLAB_KP_CTX(m);
    if (!m->stat_valid(h)) return kp_fail(KpError::InvalidStat);
    const auto& rec = m->stats()[h.index];
    if (!rec.written) return OPC_DBL_INVALID;
    return rec.last;
}
KpStatus op_stat_scalar_write(std::string_view name, double v) {
    NETLAB_KP_CTX(m);
    if (name.empty()) return kp_fail(KpError::InvalidArgument);
    m->scalar_write(name, v);
    return {};
}
KpStatus op_stat_annotate(const Stathandle& h, std::string_view text) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    return (*o)->stat_annotate(h, text);
}
bool op_stat_valid(const Stathandle& h) {
    ProcessorModule* m = cur();
    if (!m) return h.valid();
    auto o = module_same_partition(m, h.module);
    if (!o) return false;
    return (*o)->stat_valid(h);
}
KpResult<int> op_strm_max_index_in() {
    NETLAB_KP_CTX(m);
    return m->max_in_stream();
}
KpResult<int> op_strm_max_index_out() {
    NETLAB_KP_CTX(m);
    return m->max_out_stream();
}

KpResult<double> op_stat_local_read(int instat_index) {
    NETLAB_KP_CTX(m);
    auto v = m->instat(instat_index);
    if (!v) {
        if (v.error() == KpError::NotFound) return OPC_DBL_INVALID;
        return kp_fail(v.error());
    }
    return *v;
}
KpResult<Stathandle> op_stat_obj_reg(ObjId obj, std::string_view name, int index, StatScope scope) {
    NETLAB_KP_CTX(m);
    return m->stat_obj_reg(obj, name, index, scope);
}
KpStatus op_stat_dim_size_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_stat_obj_dim_size_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_stat_rename(const Stathandle& h, std::string_view display_name) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    return (*o)->stat_rename(h, display_name);
}

// ---- simulation ------------------------------------------------------------------------------

KpResult<SimTime> op_sim_time() {
    NETLAB_KP_CTX(m);
    return m->now();
}
KpResult<double> op_sim_time_sec() {
    NETLAB_KP_CTX(m);
    return m->now().seconds();
}
KpStatus op_sim_end(std::string_view line1, std::string_view line2, std::string_view line3, std::string_view line4) {
    NETLAB_KP_CTX(m);
    m->network().end_simulation(m->objid(), join({line1, line2, line3, line4}), m->now());
    return {};
}
KpStatus op_sim_message(std::string_view line1, std::string_view line2) {
    NETLAB_KP_CTX(m);
    m->network().log_at(*m, m->hname() + ": " + join({line1, line2}));
    return {};
}
KpStatus op_sim_error(SimErrorKind kind, std::string_view line1, std::string_view line2) {
    NETLAB_KP_CTX(m);
    const std::string text = join({line1, line2});
    switch (kind) {
        case SimErrorKind::Abort:
            m->network().report(RunError{RunError::Kind::SimError, m->objid(), m->hname() + ": " + text, m->now()});
            m->network().end_simulation(m->objid(), "error: " + text, m->now());
            break;
        case SimErrorKind::Recover:
            m->network().report(
                RunError{RunError::Kind::SimError, m->objid(), m->hname() + ": (recoverable) " + text, m->now()});
            break;
        case SimErrorKind::Warning: m->network().log_at(*m, m->hname() + ": warning: " + text); break;
        case SimErrorKind::Diagnostic: m->network().log_at(*m, m->hname() + ": diagnostic: " + text); break;
    }
    return {};
}
bool op_sim_debug() { return false; }
KpStatus op_sim_at_end() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sim_info_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sim_base_time_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sim_anim() { return kp_fail(KpError::Unimplemented); }

// ---- program utilities -----------------------------------------------------------------------

std::unique_ptr<List> op_prg_list_create() { return std::make_unique<List>(); }
void op_prg_list_init(List& l) { l.items.clear(); }
int op_prg_list_size(const List& l) { return static_cast<int>(l.items.size()); }

namespace {
KpResult<std::size_t> list_pos(const List& l, int pos, bool for_insert) {
    const std::size_t n = l.items.size();
    if (pos == OPC_LISTPOS_HEAD) return std::size_t{0};
    if (pos == OPC_LISTPOS_TAIL) {
        if (for_insert) return n;
        if (n == 0) return kp_fail(KpError::InvalidArgument);
        return n - 1;
    }
    if (pos < 0) return kp_fail(KpError::InvalidArgument);
    const auto p = static_cast<std::size_t>(pos);
    if (for_insert ? p > n : p >= n) return kp_fail(KpError::InvalidArgument);
    return p;
}
}  // namespace

KpStatus op_prg_list_insert(List& l, void* elem, int pos) {
    auto p = list_pos(l, pos, true);
    if (!p) return kp_fail(p.error());
    l.items.insert(l.items.begin() + static_cast<std::ptrdiff_t>(*p), elem);
    return {};
}
KpResult<void*> op_prg_list_access(const List& l, int pos) {
    auto p = list_pos(l, pos, false);
    if (!p) return kp_fail(p.error());
    return l.items[*p];
}
KpResult<void*> op_prg_list_remove(List& l, int pos) {
    auto p = list_pos(l, pos, false);
    if (!p) return kp_fail(p.error());
    void* e = l.items[*p];
    l.items.erase(l.items.begin() + static_cast<std::ptrdiff_t>(*p));
    return e;
}
void op_prg_list_free(List& l) { l.items.clear(); }
KpStatus op_prg_list_insert_sorted(List& l, void* elem, const std::function<int(const void*, const void*)>& cmp) {
    if (!cmp) return kp_fail(KpError::InvalidArgument);
    auto it = l.items.begin();
    for (; it != l.items.end(); ++it)
        if (cmp(elem, *it) < 0) break;
    l.items.insert(it, elem);
    return {};
}
KpStatus op_prg_list_sort(List& l, const std::function<int(const void*, const void*)>& cmp) {
    if (!cmp) return kp_fail(KpError::InvalidArgument);
    std::stable_sort(l.items.begin(), l.items.end(), [&](const void* a, const void* b) { return cmp(a, b) < 0; });
    return {};
}
KpResult<int> op_prg_list_elem_find(const List& l, const void* elem) {
    for (std::size_t i = 0; i < l.items.size(); ++i)
        if (l.items[i] == elem) return static_cast<int>(i);
    return kp_fail(KpError::NotFound);
}
KpStatus op_prg_list_elems_copy(const List& from, List& to) {
    to.items.insert(to.items.end(), from.items.begin(), from.items.end());
    return {};
}
KpStatus op_prg_list_map() { return kp_fail(KpError::Unimplemented); }
void* op_prg_mem_alloc(std::size_t bytes) { return std::calloc(1, bytes == 0 ? 1 : bytes); }
void* op_prg_mem_realloc(void* p, std::size_t bytes) {
    if (bytes == 0) {
        op_prg_mem_free(p);
        return nullptr;
    }
    return std::realloc(p, bytes);
}
void op_prg_mem_free(void* p) { std::free(p); }
void op_prg_mem_copy(void* dst, const void* src, std::size_t bytes) {
    if (dst && src && bytes) std::memcpy(dst, src, bytes);
}
void* op_prg_mem_copy_create(const void* src, std::size_t bytes) {
    void* p = op_prg_mem_alloc(bytes);
    op_prg_mem_copy(p, src, bytes);
    return p;
}
std::vector<std::string> op_prg_str_decomp(std::string_view s, std::string_view delims) {
    std::vector<std::string> out;
    std::string curw;
    for (char c : s) {
        if (delims.find(c) != std::string_view::npos) {
            if (!curw.empty()) out.push_back(std::move(curw));
            curw.clear();
        } else {
            curw.push_back(c);
        }
    }
    if (!curw.empty()) out.push_back(std::move(curw));
    return out;
}
KpResult<rng::Rng> op_prg_random_gen_create(std::uint64_t seed) { return rng::Rng(seed); }
std::int64_t op_prg_random_integer_gen(rng::Rng& r, std::int64_t limit) {
    if (limit <= 0) return 0;
    return static_cast<std::int64_t>(r.below(static_cast<std::uint64_t>(limit)));
}
KpResult<ProcessorModule::LogHandle> op_prg_log_handle_create(int severity, std::string_view category,
                                                              std::string_view subcategory, int /*max_entries*/) {
    NETLAB_KP_CTX(m);
    return ProcessorModule::LogHandle{std::string(category), std::string(subcategory), severity, m->next_log_id()};
}
KpStatus op_prg_log_entry_write(const ProcessorModule::LogHandle& h, std::string_view text) {
    NETLAB_KP_CTX(m);
    m->network().log_at(*m, m->hname() + " [" + h.category + "/" + h.subcategory + "] " + std::string(text));
    return {};
}
KpStatus op_prg_log_entry_write_t() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_log_entry_write_options() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_log_handle_severity_set() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_odb_print_major(std::string_view line1, std::string_view line2, std::string_view line3) {
    NETLAB_KP_CTX(m);
    m->network().log_at(*m, m->hname() + ": " + join({line1, line2, line3}));
    return {};
}
KpStatus op_prg_odb_print_minor(std::string_view line1, std::string_view line2, std::string_view line3) {
    NETLAB_KP_CTX(m);
    m->network().log_at(*m, m->hname() + ":   " + join({line1, line2, line3}));
    return {};
}
bool op_prg_odb_ltrace_active(std::string_view) { return false; }
bool op_prg_odb_trace_active() { return false; }
bool op_prg_odb_pktrace_active(const packet::Packet& pk) { return pk.valid() && pk.tracing(); }
void op_prg_odb_bkpt(std::string_view) {}
KpStatus op_prg_odb_command_register() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_pmo_define() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_pmo_alloc() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_cmo_define() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_cmo_alloc() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_cmo_dealloc() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_gdf_read() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_insert_sorted() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_mt_global_lock() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_mt_global_unlock() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_mt_mutex_create() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_mt_mutex_lock() { return kp_fail(KpError::Unimplemented); }
KpStatus op_prg_mt_mutex_unlock() { return kp_fail(KpError::Unimplemented); }

// ---- model attributes --------------------------------------------------------------------------

KpResult<AttrValue> op_ima_obj_attr_get(ObjId obj, std::string_view name) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(obj)) return kp_fail(KpError::InvalidObject);
    auto v = m->network().attr(obj, name);
    if (!v) return kp_fail(KpError::NotFound);
    return *v;
}
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, int& out) {
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    auto i = attr_as_int(*v);
    if (!i || *i < std::numeric_limits<int>::min() || *i > std::numeric_limits<int>::max()) return kp_fail(KpError::TypeMismatch);
    out = static_cast<int>(*i);
    return {};
}
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, std::int64_t& out) {
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    auto i = attr_as_int(*v);
    if (!i) return kp_fail(KpError::TypeMismatch);
    out = *i;
    return {};
}
namespace {
// A string-valued attribute read as a number resolves through the attribute's own symbol list
// first ("Infinity" -> -1.0 for the source's start and stop times).
KpResult<double> attr_number(ProcessorModule& m, ObjId obj, std::string_view name, const AttrValue& v) {
    if (v.index() == 2)
        if (auto sym = m.network().attr_symbol(obj, name, std::get<2>(v))) return *sym;
    auto d = attr_as_double(v);
    if (!d) return kp_fail(KpError::TypeMismatch);
    return *d;
}
}  // namespace

KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, double& out) {
    NETLAB_KP_CTX(m);
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    auto d = attr_number(*m, obj, name, *v);
    if (!d) return kp_fail(d.error());
    out = *d;
    return {};
}
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, std::string& out) {
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    out = attr_to_string(*v);
    return {};
}
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, ObjId& out) {
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    auto o = attr_as_objid(*v);
    if (!o) return kp_fail(KpError::TypeMismatch);
    out = *o;
    return {};
}
KpStatus op_ima_obj_attr_get(ObjId obj, std::string_view name, bool& out) {
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    if (v->index() == 2) {
        const std::string s = lower(trim(std::get<2>(*v)));
        if (s == "enabled" || s == "true" || s == "yes" || s == "on" || s == "1") {
            out = true;
            return {};
        }
        if (s == "disabled" || s == "false" || s == "no" || s == "off" || s == "0") {
            out = false;
            return {};
        }
        return kp_fail(KpError::TypeMismatch);
    }
    auto i = attr_as_int(*v);
    if (!i) return kp_fail(KpError::TypeMismatch);
    out = *i != 0;
    return {};
}
KpResult<double> op_ima_obj_attr_get_dbl(ObjId obj, std::string_view name) {
    NETLAB_KP_CTX(m);
    auto v = op_ima_obj_attr_get(obj, name);
    if (!v) return kp_fail(v.error());
    return attr_number(*m, obj, name, *v);
}
KpResult<std::int32_t> op_ima_obj_attr_get_int32(ObjId obj, std::string_view name) {
    int i = 0;
    if (auto r = op_ima_obj_attr_get(obj, name, i); !r) return kp_fail(r.error());
    return i;
}
KpResult<std::string> op_ima_obj_attr_get_str(ObjId obj, std::string_view name) {
    std::string s;
    if (auto r = op_ima_obj_attr_get(obj, name, s); !r) return kp_fail(r.error());
    return s;
}
KpResult<ObjId> op_ima_obj_attr_get_objid(ObjId obj, std::string_view name) {
    ObjId o = kInvalidObjId;
    if (auto r = op_ima_obj_attr_get(obj, name, o); !r) return kp_fail(r.error());
    return o;
}
KpResult<bool> op_ima_obj_attr_get_toggle(ObjId obj, std::string_view name) {
    bool b = false;
    if (auto r = op_ima_obj_attr_get(obj, name, b); !r) return kp_fail(r.error());
    return b;
}
KpStatus op_ima_obj_attr_set(ObjId obj, std::string_view name, AttrValue v) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(obj) || name.empty()) return kp_fail(KpError::InvalidObject);
    m->network().set_attr(obj, name, std::move(v));
    return {};
}
KpStatus op_ima_obj_attr_set_dbl(ObjId obj, std::string_view name, double v) { return op_ima_obj_attr_set(obj, name, AttrValue{v}); }
KpStatus op_ima_obj_attr_set_str(ObjId obj, std::string_view name, std::string v) {
    return op_ima_obj_attr_set(obj, name, AttrValue{std::move(v)});
}
KpResult<bool> op_ima_obj_attr_exists(ObjId obj, std::string_view name) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(obj)) return kp_fail(KpError::InvalidObject);
    return m->network().attr_exists(obj, name);
}
KpResult<AttrValue> op_ima_sim_attr_get(std::string_view name) {
    NETLAB_KP_CTX(m);
    auto v = m->network().sim_attr(name);
    if (!v) return kp_fail(KpError::NotFound);
    return *v;
}
KpStatus op_ima_sim_attr_get(std::string_view name, int& out) {
    auto v = op_ima_sim_attr_get(name);
    if (!v) return kp_fail(v.error());
    auto i = attr_as_int(*v);
    if (!i || *i < std::numeric_limits<int>::min() || *i > std::numeric_limits<int>::max()) return kp_fail(KpError::TypeMismatch);
    out = static_cast<int>(*i);
    return {};
}
KpStatus op_ima_sim_attr_get(std::string_view name, double& out) {
    auto v = op_ima_sim_attr_get(name);
    if (!v) return kp_fail(v.error());
    auto d = attr_as_double(*v);
    if (!d) return kp_fail(KpError::TypeMismatch);
    out = *d;
    return {};
}
KpStatus op_ima_sim_attr_get(std::string_view name, std::string& out) {
    auto v = op_ima_sim_attr_get(name);
    if (!v) return kp_fail(v.error());
    out = attr_to_string(*v);
    return {};
}
KpResult<std::int32_t> op_ima_sim_attr_get_int32(std::string_view name) {
    int i = 0;
    if (auto r = op_ima_sim_attr_get(name, i); !r) return kp_fail(r.error());
    return i;
}
KpResult<std::string> op_ima_sim_attr_get_str(std::string_view name) {
    std::string s;
    if (auto r = op_ima_sim_attr_get(name, s); !r) return kp_fail(r.error());
    return s;
}
KpResult<bool> op_ima_sim_attr_exists(std::string_view name) {
    NETLAB_KP_CTX(m);
    return m->network().sim_attr(name).has_value();
}
KpResult<double> op_ima_sim_attr_get_dbl(std::string_view name) {
    auto v = op_ima_sim_attr_get(name);
    if (!v) return kp_fail(v.error());
    auto d = attr_as_double(*v);
    if (!d) return kp_fail(KpError::TypeMismatch);
    return *d;
}
KpStatus op_ima_obj_attr_get_color() { return kp_fail(KpError::Unimplemented); }
KpResult<std::string> op_ima_obj_hname_get(ObjId obj) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(obj)) return kp_fail(KpError::InvalidObject);
    return m->network().hname(obj);
}
KpStatus op_ima_obj_pos_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_pos_notification_register() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_command() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_event_notify() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_state_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_state_set() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_svar_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_ima_obj_selfdesc_characteristic_get() { return kp_fail(KpError::Unimplemented); }

// ---- ids / topology ----------------------------------------------------------------------------

KpResult<ObjId> op_id_self() {
    NETLAB_KP_CTX(m);
    return m->objid();
}
KpResult<ObjId> op_id_parent(ObjId obj) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(obj)) return kp_fail(KpError::InvalidObject);
    const ObjId p = m->network().object(obj).parent;
    if (p == kInvalidObjId) return kp_fail(KpError::NotFound);
    return p;
}
KpResult<ObjType> op_id_to_type(ObjId obj) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(obj)) return kp_fail(KpError::InvalidObject);
    return m->network().object(obj).type;
}
KpResult<ObjId> op_id_from_name(ObjId parent, ObjType type, std::string_view name) {
    NETLAB_KP_CTX(m);
    auto c = m->network().find_child(parent, type, name);
    if (!c) return kp_fail(KpError::NotFound);
    return *c;
}
KpResult<bool> op_id_check(ObjId obj) {
    NETLAB_KP_CTX(m);
    return m->network().valid(obj);
}
KpResult<ObjId> op_topo_parent(ObjId obj) { return op_id_parent(obj); }
KpResult<ObjId> op_topo_child(ObjId parent, ObjType type, int index) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(parent) || index < 0) return kp_fail(KpError::InvalidObject);
    int n = 0;
    for (ObjId c : m->network().object(parent).children) {
        if (m->network().object(c).type != type) continue;
        if (n == index) return c;
        ++n;
    }
    return kp_fail(KpError::NotFound);
}
KpResult<int> op_topo_child_count(ObjId parent, ObjType type) {
    NETLAB_KP_CTX(m);
    if (!m->network().valid(parent)) return kp_fail(KpError::InvalidObject);
    int n = 0;
    for (ObjId c : m->network().object(parent).children)
        if (m->network().object(c).type == type) ++n;
    return n;
}
KpResult<ObjId> op_topo_assoc(ObjId module, TopoAssoc assoc, ObjType type, int index) {
    NETLAB_KP_CTX(m);
    if (!m->network().module(module)) return kp_fail(KpError::InvalidObject);
    if (type != ObjType::Stream && type != ObjType::Statwire) return kp_fail(KpError::InvalidArgument);
    auto v = m->network().associations(module, assoc, type);
    if (index < 0 || static_cast<std::size_t>(index) >= v.size()) return kp_fail(KpError::NotFound);
    return v[static_cast<std::size_t>(index)];
}
KpResult<int> op_topo_assoc_count(ObjId module, TopoAssoc assoc, ObjType type) {
    NETLAB_KP_CTX(m);
    if (!m->network().module(module)) return kp_fail(KpError::InvalidObject);
    if (type != ObjType::Stream && type != ObjType::Statwire) return kp_fail(KpError::InvalidArgument);
    return static_cast<int>(m->network().associations(module, assoc, type).size());
}
KpResult<ObjId> op_topo_connect(ObjId stream_or_wire, ObjId module) {
    NETLAB_KP_CTX(m);
    ObjId from = kInvalidObjId, to = kInvalidObjId;
    if (const auto* s = m->network().stream(stream_or_wire)) {
        from = s->from;
        to = s->to;
    } else if (const auto* w = m->network().statwire(stream_or_wire)) {
        from = w->from;
        to = w->to;
    } else {
        return kp_fail(KpError::InvalidObject);
    }
    if (from == module) return to;
    if (to == module) return from;
    return kp_fail(KpError::InvalidArgument);
}
KpResult<int> op_topo_connect_count(ObjId stream_or_wire) {
    NETLAB_KP_CTX(m);
    if (m->network().stream(stream_or_wire) || m->network().statwire(stream_or_wire)) return 1;
    return kp_fail(KpError::InvalidObject);
}
KpResult<ObjId> op_topo_object(ObjType type, int index) {
    NETLAB_KP_CTX(m);
    auto v = m->network().objects_of(type);
    if (index < 0 || static_cast<std::size_t>(index) >= v.size()) return kp_fail(KpError::NotFound);
    return v[static_cast<std::size_t>(index)];
}
KpResult<int> op_topo_object_count(ObjType type) {
    NETLAB_KP_CTX(m);
    return static_cast<int>(m->network().objects_of(type).size());
}

// ---- processes -------------------------------------------------------------------------------

KpResult<ProHandle> op_pro_create(std::string_view model, void* parmem) {
    NETLAB_KP_CTX(m);
    const ProHandle parent = m->current() ? m->current()->self() : m->root();
    return m->create_process(model, parmem, parent);
}
KpStatus op_pro_invoke(ProHandle h, void* argmem) {
    NETLAB_KP_CTX(m);
    return m->invoke(h, argmem);
}
KpStatus op_pro_destroy(ProHandle h) {
    NETLAB_KP_CTX(m);
    return m->destroy_process(h);
}
KpStatus op_pro_destroy_options(ProHandle h, int /*options*/) { return op_pro_destroy(h); }
KpResult<ProHandle> op_pro_self() {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    return (*p)->self();
}
KpResult<ProId> op_pro_id(ProHandle h) {
    if (!h.valid()) return kp_fail(KpError::InvalidProcess);
    return (static_cast<ProId>(h.module) << 20) | static_cast<ProId>(h.slot);
}
KpResult<ProHandle> op_pro_parent(ProHandle h) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    const Process* p = (*o)->process(h);
    if (!p) return kp_fail(KpError::InvalidProcess);
    return p->parent();
}
KpResult<ProHandle> op_pro_root(ProHandle h) {
    NETLAB_KP_CTX(m);
    ProcessorModule* o = m->network().module(h.module);
    if (!o) return kp_fail(KpError::InvalidProcess);
    return o->root();
}
bool op_pro_valid(ProHandle h) {
    ProcessorModule* m = cur();
    if (!m || !h.valid()) return false;
    auto o = module_same_partition(m, h.module);
    if (!o) return false;
    return (*o)->valid(h);
}
bool op_pro_equal(ProHandle a, ProHandle b) { return a == b; }
KpResult<ProHandle> op_pro_invoker(ProHandle h, InvokeMode* mode) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    const Process* p = (*o)->process(h);
    if (!p) return kp_fail(KpError::InvalidProcess);
    if (mode) *mode = p->invoke_mode();
    return p->invoker();
}
KpResult<void*> op_pro_argmem_access() {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    return (*p)->argmem();
}
KpResult<void*> op_pro_parmem_access() {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    return (*p)->parmem();
}
KpStatus op_pro_modmem_install(void* mem) {
    NETLAB_KP_CTX(m);
    m->set_modmem(mem);
    return {};
}
KpResult<void*> op_pro_modmem_access() {
    NETLAB_KP_CTX(m);
    return m->modmem();
}
KpResult<ObjId> op_pro_mod_objid(ProHandle h) {
    NETLAB_KP_CTX(m);
    if (!h.valid() || !m->network().module(h.module)) return kp_fail(KpError::InvalidProcess);
    return h.module;
}
KpStatus op_pro_tag_set(ProHandle h, std::string_view tag) {
    NETLAB_KP_CTX(m);
    auto o = module_same_partition(m, h.module);
    if (!o) return kp_fail(o.error());
    Process* p = (*o)->process(h);
    if (!p) return kp_fail(KpError::InvalidProcess);
    p->set_tag(std::string(tag));
    return {};
}
KpStatus op_pro_svar_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_pro_registry_register(std::string_view name) {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    if (name.empty()) return kp_fail(KpError::InvalidArgument);
    m->network().registry().register_process(m->node(), m->objid(), (*p)->self(), std::string(name));
    return {};
}
KpStatus op_pro_registry_attr_set(ProHandle h, std::string_view attr, AttrValue v) {
    NETLAB_KP_CTX(m);
    if (!m->network().registry().set_attr(h, attr, std::move(v))) return kp_fail(KpError::NotFound);
    return {};
}
KpResult<AttrValue> op_pro_registry_attr_get(ProHandle h, std::string_view attr) {
    NETLAB_KP_CTX(m);
    auto v = m->network().registry().get_attr(h, attr);
    if (!v) return kp_fail(KpError::NotFound);
    return *v;
}
KpResult<std::vector<ProHandle>> op_pro_registry_discover(std::string_view name,
                                                          const std::vector<std::pair<std::string, AttrValue>>& match) {
    NETLAB_KP_CTX(m);
    return m->network().registry().discover(kInvalidObjId, name, match);
}

}  // namespace netlab::process::kp

namespace netlab::process::oms {

using kp::op_kp_module;

namespace {
ProcessorModule* omscur() { return detail::current_module(); }
}  // namespace

KpResult<ProHandle> oms_pr_process_register(ObjId node, ObjId module_id, ProHandle h, std::string_view name) {
    ProcessorModule* m = omscur();
    if (!m) return kp_fail(KpError::NoContext);
    if (name.empty() || !h.valid()) return kp_fail(KpError::InvalidArgument);
    if (!m->network().valid(node) || !m->network().valid(module_id)) return kp_fail(KpError::InvalidObject);
    m->network().registry().register_process(node, module_id, h, std::string(name));
    return h;
}

KpResult<std::vector<ProHandle>> oms_pr_process_discover(ObjId neighbour, std::string_view name,
                                                         const std::vector<std::pair<std::string, AttrValue>>& match) {
    ProcessorModule* m = omscur();
    if (!m) return kp_fail(KpError::NoContext);
    if (neighbour != kInvalidObjId && !m->network().valid(neighbour)) return kp_fail(KpError::InvalidObject);
    return m->network().registry().discover(neighbour, name, match);
}

KpStatus oms_pr_attr_set(ProHandle h, std::string_view attr, AttrValue v) {
    ProcessorModule* m = omscur();
    if (!m) return kp_fail(KpError::NoContext);
    if (!m->network().registry().set_attr(h, attr, std::move(v))) return kp_fail(KpError::NotFound);
    return {};
}

KpResult<AttrValue> oms_pr_attr_get(ProHandle h, std::string_view attr, PrAttrType type) {
    ProcessorModule* m = omscur();
    if (!m) return kp_fail(KpError::NoContext);
    if (type == PrAttrType::StringList) return kp_fail(KpError::Unimplemented);
    auto v = m->network().registry().get_attr(h, attr);
    if (!v) return kp_fail(KpError::NotFound);
    switch (type) {
        case PrAttrType::String:
            if (v->index() != 2) return kp_fail(KpError::TypeMismatch);
            break;
        case PrAttrType::Objid:
        case PrAttrType::Prohandle:
        case PrAttrType::Pointer:
            if (v->index() != 3 && v->index() != 0) return kp_fail(KpError::TypeMismatch);
            break;
        case PrAttrType::Number:
            if (v->index() != 1 && v->index() != 0) return kp_fail(KpError::TypeMismatch);
            break;
        case PrAttrType::Int32:
        case PrAttrType::Int64:
            if (v->index() != 0) return kp_fail(KpError::TypeMismatch);
            break;
        default: break;  // Invalid = no type check
    }
    return *v;
}

KpStatus oms_pr_print_registry(ObjId node) {
    ProcessorModule* m = omscur();
    if (!m) return kp_fail(KpError::NoContext);
    for (const ProcessRegistry::Entry& e : m->network().registry().entries_of(node))
        m->network().log_at(*m, "registry: " + m->network().hname(e.module) + " '" + e.name + "' pro " +
                                   std::to_string(e.handle.slot));
    return {};
}

}  // namespace netlab::process::oms

namespace netlab::process::kp {

// ---- distributions ---------------------------------------------------------------------------

KpResult<rng::Distribution> op_dist_load(std::string_view name, double a, double b) {
    const std::string n = lower(trim(name));
    rng::PdfSpec spec;
    if (n == "constant") {
        spec.name = "constant";
        spec.params = {a};
    } else if (n == "uniform") {
        spec.name = "uniform";
        spec.params = {a, b};
    } else if (n == "uniform_int") {
        spec.name = "uniform_int";
        spec.params = {a, b};
    } else if (n == "exponential") {
        spec.name = "exponential";
        spec.params = {a};
    } else if (n == "normal" || n == "fast_normal") {
        if (b < 0) return kp_fail(KpError::InvalidArgument);
        spec.name = "normal";
        spec.params = {a, std::sqrt(b)};
    } else if (n == "lognormal") {
        // OPNET's two arguments are the mean and variance OF THE OUTCOME, not of the underlying
        // normal. `base/dist_source.pr.m:9` names the distribution `lognormal (mean, variance)`,
        // `oms_dist_support.ex.c:1087-1103` converts the pair, and `oms_bkg_util.ex.c:447-449`
        // passes `(est_job_work_mean, stddev * stddev)` of the outcome, which settles it.
        //
        // `netlab::rng`'s own `lognormal(mu, sigma)` is parameterised by the underlying normal
        // (sim/docs/rng.md), so this is where the conversion belongs. Until 2026-12-18 the pair
        // was passed through as `{a, sqrt(b)}` -- finding N1 -- and `lognormal(1, 1)` had an
        // outcome mean of 4.48169 instead of 1, `lognormal(0.01, 0.0001)` one of 1.0101 instead
        // of 0.01. A factor of 101 on anything configured as a lognormal.
        if (b < 0) return kp_fail(KpError::InvalidArgument);
        // `log(a)` of a negative mean is NaN. The reference does not guard it and would produce
        // one; we refuse the load, consistently with the `b < 0` test above, which the reference
        // does not have either (its `sqrt` of a negative variance is equally a NaN). A NaN that
        // reaches a packet size or a schedule time is worse than a refused load.
        if (a < 0) return kp_fail(KpError::InvalidArgument);
        double mu = 0.0;
        double sigma = 0.0;
        if (a != 0.0) {
            const double normal_variance = std::log(1.0 + b / (a * a));
            sigma = std::sqrt(normal_variance);
            mu = std::log(a) - normal_variance / 2.0;
        }
        // A mean of exactly zero takes the reference's own special case
        // (oms_dist_support.ex.c:1088-1092): both parameters become 0, so every outcome is
        // exp(0) = 1, not 0. Reproduced rather than corrected -- it is what the reference does.
        spec.name = "lognormal";
        spec.params = {mu, sigma};
    } else if (n == "gamma") {
        spec.name = "gamma";
        spec.params = {b, a};  // OPNET (scale, shape) -> ours (shape, scale)
    } else if (n == "erlang") {
        spec.name = "erlang";
        spec.params = {b, a};  // OPNET (scale, shape) -> ours (k, scale)
    } else if (n == "weibull") {
        spec.name = "weibull";
        spec.params = {a, b};
    } else if (n == "pareto") {
        spec.name = "pareto";
        spec.params = {b, a};  // OPNET (location, shape) -> ours (shape, scale)
    } else if (n == "triangular") {
        spec.name = "triangular";
        spec.params = {a, (a + b) / 2, b};
    } else if (n == "poisson") {
        spec.name = "poisson";
        spec.params = {a};
    } else if (n == "binomial") {
        spec.name = "binomial";
        spec.params = {a, b};
    } else if (n == "bernoulli") {
        spec.name = "bernoulli";
        spec.params = {a};
    } else if (n == "geometric") {
        spec.name = "geometric";
        spec.params = {a};
    } else {
        return kp_fail(KpError::InvalidArgument);
    }
    auto d = rng::Distribution::create(spec);
    if (!d) return kp_fail(KpError::InvalidArgument);
    return *d;
}

KpResult<rng::Distribution> op_dist_load_from_string(std::string_view text) {
    const std::string_view s = trim(text);
    const auto lp = s.find('(');
    const auto rp = s.rfind(')');
    if (lp == std::string_view::npos || rp == std::string_view::npos || rp < lp) return kp_fail(KpError::InvalidArgument);
    const std::string_view name = trim(s.substr(0, lp));
    std::string_view args = s.substr(lp + 1, rp - lp - 1);
    double vals[2] = {0, 0};
    int n = 0;
    while (!args.empty() && n < 2) {
        const auto comma = args.find(',');
        std::string_view tok = trim(comma == std::string_view::npos ? args : args.substr(0, comma));
        if (tok.empty()) return kp_fail(KpError::InvalidArgument);
        double v = 0;
        auto r = std::from_chars(tok.data(), tok.data() + tok.size(), v);
        if (r.ec != std::errc{} || r.ptr != tok.data() + tok.size()) return kp_fail(KpError::InvalidArgument);
        vals[n++] = v;
        if (comma == std::string_view::npos) break;
        args.remove_prefix(comma + 1);
    }
    return op_dist_load(name, vals[0], vals[1]);
}

KpResult<double> op_dist_outcome(const rng::Distribution& d) {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    return d.sample((*p)->rng());
}
KpResult<double> op_dist_uniform(double limit) {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    return rng::uniform_real((*p)->rng(), 0.0, limit);
}
KpResult<double> op_dist_exponential(double mean) {
    NETLAB_KP_CTX(m);
    auto p = current_process(m);
    if (!p) return kp_fail(p.error());
    return rng::exponential((*p)->rng(), mean);
}
void op_dist_unload(rng::Distribution&) {}
KpStatus op_dist_qwait_est() { return kp_fail(KpError::Unimplemented); }
KpStatus op_dist_qwait_estimate() { return kp_fail(KpError::Unimplemented); }
KpStatus op_dist_qwait_gg1_handle_create() { return kp_fail(KpError::Unimplemented); }

// ---- subqueues -------------------------------------------------------------------------------

namespace {
KpResult<Subqueue*> subq_of(ProcessorModule* m, int subq) {
    if (subq < 0 || static_cast<std::size_t>(subq) >= m->subqueues().size()) return kp_fail(KpError::InvalidSubqueue);
    return &m->subqueues()[static_cast<std::size_t>(subq)];
}
}  // namespace

KpResult<QIns> op_subq_pk_insert(int subq, packet::Packet pk, std::int32_t pos) {
    NETLAB_KP_CTX(m);
    auto q = subq_of(m, subq);
    if (!q) return kp_fail(q.error());
    if (!pk.valid()) return kp_fail(KpError::InvalidArgument);
    const double prio = pos == OPC_QPOS_PRIO ? pk.attrs().priority : 0.0;
    return (*q)->insert(std::move(pk), pos, prio, m->now());
}
KpResult<packet::Packet> op_subq_pk_remove(int subq, std::int32_t pos) {
    NETLAB_KP_CTX(m);
    auto q = subq_of(m, subq);
    if (!q) return kp_fail(q.error());
    return (*q)->remove(pos, m->now());
}
KpResult<const packet::Packet*> op_subq_pk_access(int subq, std::int32_t pos) {
    NETLAB_KP_CTX(m);
    auto q = subq_of(m, subq);
    if (!q) return kp_fail(q.error());
    return (*q)->access(pos);
}
KpResult<bool> op_subq_empty(int subq) {
    NETLAB_KP_CTX(m);
    auto q = subq_of(m, subq);
    if (!q) return kp_fail(q.error());
    return (*q)->empty();
}
KpStatus op_subq_flush(int subq) {
    NETLAB_KP_CTX(m);
    auto q = subq_of(m, subq);
    if (!q) return kp_fail(q.error());
    (*q)->flush(m->now());
    return {};
}
KpResult<double> op_subq_stat(int subq, QStat s) {
    NETLAB_KP_CTX(m);
    auto q = subq_of(m, subq);
    if (!q) return kp_fail(q.error());
    return (*q)->stat(s, m->now());
}
KpStatus op_subq_priority_set() { return kp_fail(KpError::Unimplemented); }
KpStatus op_subq_sort() { return kp_fail(KpError::Unimplemented); }
KpResult<bool> op_q_empty() {
    NETLAB_KP_CTX(m);
    if (m->subqueues().empty()) return kp_fail(KpError::InvalidSubqueue);
    for (const auto& q : m->subqueues())
        if (!q.empty()) return false;
    return true;
}
KpStatus op_q_flush() {
    NETLAB_KP_CTX(m);
    if (m->subqueues().empty()) return kp_fail(KpError::InvalidSubqueue);
    for (auto& q : m->subqueues()) q.flush(m->now());
    return {};
}
KpResult<double> op_q_stat(QStat s) {
    NETLAB_KP_CTX(m);
    const auto& qs = m->subqueues();
    if (qs.empty()) return kp_fail(KpError::InvalidSubqueue);
    const SimTime now = m->now();
    switch (s) {
        case QStat::PkSizeMax:
        case QStat::BitSizeMax:
        case QStat::DelayMax: {
            double v = 0;
            for (const auto& q : qs) v = std::max(v, q.stat(s, now));
            return v;
        }
        case QStat::Delay: {
            // weighted by the number of delay samples, not by PkRemoved: flushed packets are
            // removals but never delay samples
            double sum = 0, n = 0;
            for (const auto& q : qs) {
                const double k = static_cast<double>(q.delay_samples());
                sum += q.stat(QStat::Delay, now) * k;
                n += k;
            }
            return n > 0 ? sum / n : 0.0;
        }
        case QStat::Util: {
            double v = 0;
            for (const auto& q : qs) v += q.stat(s, now);
            return v / static_cast<double>(qs.size());
        }
        default: {
            double v = 0;
            for (const auto& q : qs) v += q.stat(s, now);
            return v;
        }
    }
}

// ---- declared-only families --------------------------------------------------------------------

KpStatus op_sar_buf_create() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_buf_destroy() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_buf_options_set() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_buf_size() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_pk_is_segment() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_segbuf_pk_insert() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_srcbuf_seg_remove() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_srcbuf_seg_access() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_srcbuf_bits_flush() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_rsmbuf_seg_insert() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_rsmbuf_pk_remove() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_rsmbuf_pk_count() { return kp_fail(KpError::Unimplemented); }
KpStatus op_sar_rsmbuf_pk_flush() { return kp_fail(KpError::Unimplemented); }
KpStatus op_anim_macro_create() { return kp_fail(KpError::Unimplemented); }
KpStatus op_anim_macro_close() { return kp_fail(KpError::Unimplemented); }
KpStatus op_apptrack_create() { return kp_fail(KpError::Unimplemented); }
KpStatus op_apptrack_destroy() { return kp_fail(KpError::Unimplemented); }
KpStatus op_radio_txch_rxgroup_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_radio_txch_rxgroup_set() { return kp_fail(KpError::Unimplemented); }
KpStatus op_rte_topo_print() { return kp_fail(KpError::Unimplemented); }
KpStatus op_tbl_modulation_get() { return kp_fail(KpError::Unimplemented); }
KpStatus op_tbl_pat_gain() { return kp_fail(KpError::Unimplemented); }
KpStatus op_td_get_dbl() { return kp_fail(KpError::Unimplemented); }
KpStatus op_td_get_int() { return kp_fail(KpError::Unimplemented); }

#undef NETLAB_KP_CTX

}  // namespace netlab::process::kp
