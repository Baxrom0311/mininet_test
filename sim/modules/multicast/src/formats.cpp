#include "netlab/multicast/formats.hpp"

#include <utility>

namespace netlab::multicast {

using packet::FieldDef;
using packet::FormatDef;

namespace {

FormatDef igmp_def() {
    FormatDef d;
    d.name = std::string(fmt_name::igmp);
    d.fields = {
        FieldDef::int_("type", 8),
        // 8 bits on the wire; 32 here because the model writes milliseconds into it (spec 12.3).
        FieldDef::int_("max resp time", 32),
        FieldDef::uint_("checksum", 16),
        FieldDef::uint_("group address", 32),
    };
    return d;
}

FormatDef pim_def() {
    FormatDef d;
    d.name = std::string(fmt_name::pim_sm);
    d.fields = {
        FieldDef::int_("ver", 4),
        FieldDef::int_("type", 4),
        FieldDef::int_("reserved", 8),
        FieldDef::uint_("checksum", 16),
        // Structure field of declared size 0 in OPNET: a handle into PimBodyStore here.
        FieldDef::uint_("message", 0),
        FieldDef::packet("data pkt"),
    };
    return d;
}

}  // namespace

std::string_view to_string(IgmpType t) {
    switch (t) {
        case IgmpType::MembershipQuery: return "membership query";
        case IgmpType::MembershipReport: return "membership report";
        case IgmpType::LeaveGroup: return "leave group";
        case IgmpType::Invalid: break;
    }
    return "invalid";
}

std::string_view to_string(PimType t) {
    switch (t) {
        case PimType::Hello: return "hello";
        case PimType::Register: return "register";
        case PimType::RegisterStop: return "register-stop";
        case PimType::JoinPrune: return "join/prune";
        case PimType::Bootstrap: return "bootstrap";
        case PimType::Assert: return "assert";
        case PimType::CandidateRpAdv: return "candidate-rp-advertisement";
        case PimType::Invalid: break;
    }
    return "invalid";
}

std::string_view to_string(EntryType t) {
    switch (t) {
        case EntryType::SharedTree: return "ST";
        case EntryType::SgRpt: return "SG-RPT";
        case EntryType::SgSpt: return "SG-SPT";
        case EntryType::Sg: return "SG";
        case EntryType::Invalid: break;
    }
    return "invalid";
}

std::string_view to_string(RpSource s) {
    switch (s) {
        case RpSource::Static: return "Static";
        case RpSource::AutoRp: return "Auto-RP";
        case RpSource::Bootstrap: return "Bootstrap";
        case RpSource::ConfObject: return "Configuration Object";
        case RpSource::Invalid: break;
    }
    return "Invalid";
}

std::string_view to_string(DiscardReason r) {
    switch (r) {
        case DiscardReason::InterfaceNoPimSm: return "Interface does not support PIM-SM";
        case DiscardReason::IncomingInterfaceNoPimSm: return "PIM-SM not supported on incoming interface";
        case DiscardReason::NoRendezvousPoint: return "No Rendezvous Point for Multicast Destination";
        case DiscardReason::NoRouteToRendezvousPoint: return "No Route to Rendezvous Point";
        case DiscardReason::SelfTerminatingDemand: return "Self-terminating demand";
        case DiscardReason::NotTheDr: return "Router is not the DR";
        case DiscardReason::NoMulticastRoute: return "No multicast route";
        case DiscardReason::NoHostJoinedGroup: return "No host joined the multicast group";
        case DiscardReason::OutgoingInterfaceNoMulticast: return "Outgoing Interface Does Not Support Multicast";
        case DiscardReason::MulticastOnBroadcastMedia: return "Multicast Packet on Broadcast Media";
        case DiscardReason::None: break;
    }
    return "";
}

// ---- ip_igmp ---------------------------------------------------------------------------------
bool is_igmp(const packet::Packet& pk) {
    return pk.valid() && pk.format() != nullptr && pk.format()->name() == fmt_name::igmp;
}

std::optional<IgmpMsg> igmp_get(const packet::Packet& pk) {
    if (!is_igmp(pk)) return std::nullopt;
    const packet::Record& r = pk.rec();
    IgmpMsg m;
    auto t = r.get_int("type");
    if (!t) return std::nullopt;
    m.type = static_cast<IgmpType>(*t);
    if (auto v = r.get_int("max resp time")) m.max_resp_time = static_cast<std::int32_t>(*v);
    if (auto v = r.get_uint("checksum")) m.checksum = static_cast<std::uint32_t>(*v);
    if (auto v = r.get_uint("group address")) m.group = netaddr::Ipv4Address{static_cast<std::uint32_t>(*v)};
    return m;
}

bool igmp_set(packet::Packet& pk, const IgmpMsg& m) {
    if (!is_igmp(pk)) return false;
    packet::Record& r = pk.rec_mut();
    bool ok = r.set_int("type", static_cast<std::int64_t>(m.type)).has_value();
    ok = ok && r.set_int("max resp time", m.max_resp_time).has_value();
    ok = ok && r.set_uint("checksum", m.checksum).has_value();
    ok = ok && r.set_uint("group address", m.group.value()).has_value();
    return ok;
}

// ---- ip_pim_sm -------------------------------------------------------------------------------
std::uint64_t join_prune_bits(const JoinPruneBody& b) {
    std::uint64_t bits = kPimHeaderBits  // the PIM header
                         + 32            // the encoded upstream neighbour address
                         + 32;           // reserved(8) + number of groups(8) + holdtime(16)
    for (const JoinPruneGroup& g : b.groups) {
        bits += 64;  // the encoded multicast group address
        bits += 32;  // joined source count(16) + pruned source count(16)
        bits += 64 * static_cast<std::uint64_t>(g.join.size() + g.prune.size());
    }
    return bits;
}

PimBodyStore& PimBodyStore::instance() {
    static PimBodyStore s;
    return s;
}

std::uint64_t PimBodyStore::put(process::ObjId module, PimBody body) {
    const std::lock_guard<std::mutex> lk(mu_);
    std::uint64_t& counter = counters_[module];
    ++counter;
    const std::uint64_t handle = (static_cast<std::uint64_t>(module) << 32) | counter;
    bodies_[handle] = std::make_shared<const PimBody>(std::move(body));
    // The sender's eviction ring (correction 29.12): a receiver never releases a body, because
    // every copy of one control datagram shares this entry, so the oldest handles of this module
    // are what bounds the store.
    std::deque<std::uint64_t>& ring = live_[module];
    ring.push_back(handle);
    while (ring.size() > kMaxLiveBodiesPerModule) {
        bodies_.erase(ring.front());
        ring.pop_front();
    }
    return handle;
}

std::shared_ptr<const PimBody> PimBodyStore::get(std::uint64_t handle) const {
    const std::lock_guard<std::mutex> lk(mu_);
    const auto it = bodies_.find(handle);
    return it == bodies_.end() ? nullptr : it->second;
}

void PimBodyStore::release(std::uint64_t handle) {
    const std::lock_guard<std::mutex> lk(mu_);
    bodies_.erase(handle);
}

void PimBodyStore::clear() {
    const std::lock_guard<std::mutex> lk(mu_);
    bodies_.clear();
    live_.clear();
}

std::size_t PimBodyStore::size() const {
    const std::lock_guard<std::mutex> lk(mu_);
    return bodies_.size();
}

bool is_pim(const packet::Packet& pk) {
    return pk.valid() && pk.format() != nullptr && pk.format()->name() == fmt_name::pim_sm;
}

packet::Packet pim_create(packet::PacketIdGenerator& ids, SimTime now, const packet::FormatRegistry& reg,
                          PimType type) {
    auto fmt = reg.find(fmt_name::pim_sm);
    if (fmt == nullptr) return {};
    packet::Packet pk = packet::Packet::create(ids, now, fmt);
    PimHeader h;
    h.type = type;
    (void)pim_header_set(pk, h);
    return pk;
}

std::optional<PimHeader> pim_header_get(const packet::Packet& pk) {
    if (!is_pim(pk)) return std::nullopt;
    const packet::Record& r = pk.rec();
    PimHeader h;
    auto v = r.get_int("ver");
    if (!v) return std::nullopt;
    h.ver = static_cast<std::int32_t>(*v);
    if (auto t = r.get_int("type")) h.type = static_cast<PimType>(*t);
    if (auto s = r.get_int("reserved")) h.reserved = static_cast<std::int32_t>(*s);
    if (auto c = r.get_uint("checksum")) h.checksum = static_cast<std::uint32_t>(*c);
    return h;
}

bool pim_header_set(packet::Packet& pk, const PimHeader& h) {
    if (!is_pim(pk)) return false;
    packet::Record& r = pk.rec_mut();
    bool ok = r.set_int("ver", h.ver).has_value();
    ok = ok && r.set_int("type", static_cast<std::int64_t>(h.type)).has_value();
    ok = ok && r.set_int("reserved", h.reserved).has_value();
    ok = ok && r.set_uint("checksum", h.checksum).has_value();
    return ok;
}

std::uint64_t pim_body_set(packet::Packet& pk, process::ObjId module, PimBody body) {
    if (!is_pim(pk)) return 0;
    if (const auto old = pk.rec().get_uint("message"); old && *old != 0) PimBodyStore::instance().release(*old);
    const std::uint64_t handle = PimBodyStore::instance().put(module, std::move(body));
    (void)pk.rec_mut().set_uint("message", handle);
    return handle;
}

std::shared_ptr<const PimBody> pim_body_get(const packet::Packet& pk) {
    if (!is_pim(pk)) return nullptr;
    const auto handle = pk.rec().get_uint("message");
    if (!handle || *handle == 0) return nullptr;
    return PimBodyStore::instance().get(*handle);
}

bool pim_data_pkt_set(packet::Packet& pk, const packet::Packet& inner) {
    if (!is_pim(pk)) return false;
    return pk.rec_mut().set_packet("data pkt", inner).has_value();
}

std::optional<packet::Packet> pim_data_pkt_get(const packet::Packet& pk) {
    if (!is_pim(pk)) return std::nullopt;
    auto p = pk.rec().get_packet("data pkt");
    if (!p) return std::nullopt;
    return *p;
}

bool pim_has_data_pkt(const packet::Packet& pk) { return pim_data_pkt_get(pk).has_value(); }

// ---- datagram construction -------------------------------------------------------------------
std::optional<packet::Packet> build_dgram(packet::PacketIdGenerator& ids, SimTime now,
                                          const packet::FormatRegistry& reg, const DgramSpec& spec,
                                          packet::Packet payload) {
    auto fmt = reg.find(ip::fmt_name::dgram_v4);
    if (fmt == nullptr) return std::nullopt;
    packet::Packet dgram = packet::Packet::create(ids, now, fmt);
    ip::Dgram d;
    d.dest = spec.dest;
    d.connection_class = 0;
    d.protocol = spec.protocol;
    d.ttl = spec.ttl;
    d.tos = spec.tos;
    d.orig_len = static_cast<std::uint32_t>(spec.payload_bits / 8);
    d.frag_len = d.orig_len;
    d.original_size = ip::kIpv4HeaderBits + spec.payload_bits;
    d.offset = 0;
    d.frag = false;
    d.options_set = false;
    if (!ip::dgram_set(dgram, d)) return std::nullopt;
    dgram.set_abstract_size(ip::dgram_own_bits(d));
    if (payload.valid()) dgram.encapsulate(std::move(payload));
    return dgram;
}

void register_formats(packet::FormatRegistry& reg) {
    ip::register_formats(reg);
    auto add = [&reg](FormatDef d) {
        if (reg.find(d.name) == nullptr) (void)reg.add(std::move(d));
    };
    add(igmp_def());
    add(pim_def());
}

}  // namespace netlab::multicast
