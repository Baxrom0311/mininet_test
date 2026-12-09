#include "netlab/rtesupport/registry.hpp"

#include <map>
#include <memory>
#include <utility>

namespace netlab::rtesupport {

using namespace netlab::process;
using namespace netlab::process::kp;

void register_formats(packet::FormatRegistry& reg) {
    auto add = [&reg](packet::FormatDef d) {
        if (reg.find(d.name) == nullptr) (void)reg.add(std::move(d));
    };
    // Spec 13.6: the format contains exactly one attribute, `redist info`, of type structure
    // with an empty default. Our ICIs have no structure kind, so the payload travels as the one
    // pointer-sized field -- the value is only ever dereferenced, never ordered or compared, so
    // it cannot influence a result.
    packet::FormatDef ext;
    ext.name = std::string(fmt_name::ext_route);
    // The payload pointer is set and read through op_ici_attr_set_ptr / _get_ptr, which store it
    // as an unsigned field, so the field must be declared unsigned.
    ext.fields = {packet::FieldDef::uint_(std::string(ici_attr::redist_info), 64)};
    add(std::move(ext));
    // Spec 17.5: `ip_rte_slot` carries exactly one attribute, `packet`, of type structure.
    packet::FormatDef slot;
    slot.name = std::string(fmt_name::rte_slot);
    slot.fields = {packet::FieldDef::packet(std::string(ici_attr::slot_packet))};
    add(std::move(slot));
}

// ---- the routing-information store ------------------------------------------------------------

void RouteInfoStore::publish(ObjId node, std::string_view attr, RouteInfo info) {
    const std::lock_guard<std::mutex> lock(mu_);
    recs_[std::pair<ObjId, std::string>{node, std::string(attr)}] = std::move(info);
}

const RouteInfo* RouteInfoStore::get(ObjId node, std::string_view attr) const {
    const std::lock_guard<std::mutex> lock(mu_);
    const auto it = recs_.find(std::pair<ObjId, std::string>{node, std::string(attr)});
    return it == recs_.end() ? nullptr : &it->second;
}

void RouteInfoStore::clear() {
    const std::lock_guard<std::mutex> lock(mu_);
    recs_.clear();
}

std::size_t RouteInfoStore::size() const {
    const std::lock_guard<std::mutex> lock(mu_);
    return recs_.size();
}

RouteInfoStore& route_info_store() {
    static RouteInfoStore store;
    return store;
}

std::string_view protocol_registry_name(std::int32_t proto_code) {
    switch (static_cast<RouteProto>(proto_code)) {
        case RouteProto::Rip: return "rip";
        case RouteProto::Igrp: return "igrp";
        case RouteProto::Ospf: return "ospf";
        case RouteProto::Bgp:
        case RouteProto::Ibgp: return "bgp";
        case RouteProto::Eigrp:
        case RouteProto::ExternalEigrp: return "eigrp";
        case RouteProto::Isis: return "isis";
        case RouteProto::Ripng: return "ripng";
        case RouteProto::Static:
        case RouteProto::DirectlyConnected:
        case RouteProto::Local: return "ip";  // IP's own record holds the static table's
        default: return {};
    }
}

bool publish_routing_information(ProHandle self, ObjId node, RouteProcId id, RouteInfo info) {
    const std::string attr = routing_information_attr_name(id);
    route_info_store().publish(node, attr, std::move(info));
    const bool ok = oms::oms_pr_attr_set(self, attr, AttrValue{static_cast<std::int64_t>(node)}).has_value();
    // OSPF also publishes a plain `routing information` for its first process (spec 3.2).
    if (proto_of(id) == RouteProto::Ospf && as_of(id) == 0) {
        route_info_store().publish(node, reg_attr::routing_information,
                                   *route_info_store().get(node, attr));
        (void)oms::oms_pr_attr_set(self, reg_attr::routing_information, AttrValue{static_cast<std::int64_t>(node)});
    }
    return ok;
}

bool publish_static_routing_information(ProHandle self, ObjId node, RouteInfo info) {
    route_info_store().publish(node, reg_attr::routing_information, std::move(info));
    return oms::oms_pr_attr_set(self, reg_attr::routing_information, AttrValue{static_cast<std::int64_t>(node)})
        .has_value();
}

RouteInfoLookup make_registry_route_info_lookup(ObjId node) {
    // The discovery walks every process registered in the whole network under one network-wide
    // mutex, so it costs O(processes in the simulation) per call -- and a convergence storm is
    // exactly a run of promotions. The record is published once during phase 3 and never changes
    // afterwards (spec 3.2, 8.3.1), so a hit is memoised and the discovery runs at most once per
    // protocol per node. A miss is NOT memoised: the owner's process may simply not have reached
    // phase 3 yet. The cache belongs to one node's table, which lives in one partition (22.20).
    auto seen = std::make_shared<std::map<RouteProcId, const RouteInfo*>>();
    return [node, seen](RouteProcId id) -> const RouteInfo* {
        if (const auto hit = seen->find(id); hit != seen->end()) return hit->second;
        const std::string attr = routing_information_attr_name(id);
        const std::string_view name = protocol_registry_name(protocol_of(id));
        if (name.empty()) return nullptr;
        // The owner's record must exist and must carry the attribute (spec 8.3.1).
        auto handles = oms::oms_pr_process_discover(node, name, {{std::string(reg_attr::protocol), AttrValue{std::string(name)}}});
        if (!handles || handles->size() != 1) return nullptr;
        auto value = oms::oms_pr_attr_get(handles->front(), attr);
        if (!value) return nullptr;
        const RouteInfo* info = route_info_store().get(node, attr);
        // The store overwrites a record in place, so the pointer survives a re-publication.
        if (info != nullptr) seen->emplace(id, info);
        return info;
    };
}

IpDiscovery discover_ip(ObjId node) {
    IpDiscovery out;
    auto handles = oms::oms_pr_process_discover(node, "ip",
                                                {{std::string(reg_attr::protocol), AttrValue{std::string("ip")}}});
    if (!handles) return out;
    out.matches = handles->size();
    if (handles->size() != 1) return out;
    out.handle = handles->front();
    out.ok = true;
    if (auto m = oms::oms_pr_attr_get(out.handle, reg_attr::module_objid)) {
        if (const auto* i = std::get_if<std::int64_t>(&*m)) out.module = static_cast<ObjId>(*i);
    }
    out.gateway = oms::oms_pr_attr_get(out.handle, reg_attr::gateway_node).has_value();
    return out;
}

// ---- redistribution delivery ------------------------------------------------------------------

RedistInjector make_interrupt_injector() {
    return [](ProHandle target, std::unique_ptr<RedistInfoPayload> payload) {
        if (!target.valid() || !op_pro_valid(target)) return;
        auto ici = op_ici_create(fmt_name::ext_route);
        if (!ici) return;
        auto* raw = payload.get();
        (void)op_ici_attr_set_ptr(*ici, ici_attr::redist_info, raw);
        (void)op_ici_install(*ici);
        const SimTime at = op_sim_time().value_or(SimTime{});
        const auto ev = op_intrpt_schedule_process(target, at, kCodeRedistribute);
        (void)op_ici_install(std::nullopt);
        if (ev) (void)payload.release();  // the receiving protocol frees it
    };
}

RedistInfoPayload* redist_payload_of_current_interrupt() {
    auto ici = op_intrpt_ici();
    if (!ici || *ici == nullptr) return nullptr;
    auto p = op_ici_attr_get_ptr(**ici, ici_attr::redist_info);
    if (!p) return nullptr;
    return static_cast<RedistInfoPayload*>(*p);
}

}  // namespace netlab::rtesupport
