// External routes, the default route and redistribution (spec-ospf.md section 10.7).
#include <algorithm>
#include <utility>

#include "netlab/ospf/processes.hpp"

namespace netlab::ospf {

using namespace netlab::process;
using namespace netlab::process::kp;

namespace {

Ipv4Address mask_of(unsigned len) {
    return Ipv4Address{len == 0 ? 0u : static_cast<std::uint32_t>(0xFFFFFFFFull << (32u - len))};
}

// Installs one AS-external LSA and floods it into every connected area. The LSA list is
// router-wide, so it is installed ONCE and then flooded area by area (spec 10.7).
void external_lsa_install_and_flood(OspfRouter& router, const LsaRef& lsa) {
    OspfArea* first = nullptr;
    for (const auto& a : router.areas) {
        if (a->interfaces.empty()) continue;
        if (first == nullptr) first = a.get();
    }
    if (first == nullptr && !router.areas.empty()) first = router.areas.front().get();
    if (first == nullptr) return;
    lsa_install(*first, lsa);
    for (const auto& a : router.areas) {
        if (a->interfaces.empty()) continue;
        if (a->stubby()) continue;  // no type-5 LSA in a stub or totally stub area
        FloodContext ctx;
        ctx.self_orig = true;
        area_flood(*a, {lsa}, ctx);
    }
}

LsaRef make_external_lsa(OspfRouter& router, const netaddr::Ipv4Prefix& prefix, int cost,
                         ExternalMetricType type, Ipv4Address forwarding) {
    auto lsa = std::make_shared<Lsa>();
    lsa->header = lsa_header_create(LsaType::AsExternalLinks, router.router_id, prefix.network(),
                                    router.next_lsa_seq());
    lsa->external.network_mask = mask_of(prefix.length());
    lsa->external.network_cost = cost;
    lsa->external.type = type;
    lsa->external.forwarding_address = forwarding;
    return lsa;
}

}  // namespace

void asbr_announcement_originate(OspfRouter& router) {
    // Guarded so that the router-LSA is re-originated with the ASBR bit at most once per node.
    if ((router.options & router_lsa_flag::kAsbr) != 0) return;
    router.options |= router_lsa_flag::kAsbr;
    for (const auto& area : router.areas) {
        if (area->interfaces.empty()) continue;
        std::vector<LsaRef> flood;
        if (!area_router_links_lsa_originate(*area, flood, true)) continue;
        FloodContext ctx;
        ctx.self_orig = true;
        area_flood(*area, std::move(flood), ctx);
    }
}

void external_routes_originate(OspfRouter& router) {
    // Spec 10.7 item 1: an `External Route Information` row is read at init. Each row becomes a
    // type-5 LSA on the router-wide AS-external list plus an independent copy on the static list
    // that re-origination reads, and the ASBR option bit is set once at the end if there was any
    // row at all. Nothing is installed into an area's database, nothing is flooded and no
    // router-LSA is re-originated here: the ASBR bit is what puts the E bit into the router-LSA
    // the first Intf_Up originates, and the type-5 LSAs reach the neighbours through the
    // database summary of the first exchange (spec 6.6). Installing and flooding them here would
    // burn LSA sequence numbers before any interface is up and would write one
    // `LSA Installation Rate` sample per configured row that the reference never writes.
    if (router.cfg.external_routes.empty()) return;
    for (const ExternalRouteConfig& ec : router.cfg.external_routes) {
        LsaRef lsa = make_external_lsa(router, ec.prefix, ec.cost, ec.metric_type, ec.forwarding_address);
        router.as_external_lsas.push_back(lsa);
        // A separate copy, so that ageing the installed instance cannot mutate the one
        // re-origination reads back.
        router.static_as_external_lsas.push_back(std::make_shared<Lsa>(*lsa));
    }
    router.options |= router_lsa_flag::kAsbr;
}

void default_route_lsa_originate(OspfRouter& router) {
    // Spec 10.7: only `Originate Always` has any effect; `Originate` is a documented no-op.
    if (router.cfg.default_route.status != kDefaultRouteOriginateAlways) return;
    asbr_announcement_originate(router);
    LsaRef lsa = make_external_lsa(router, netaddr::Ipv4Prefix{Ipv4Address{}, 0},
                                   router.cfg.default_route.metric, router.cfg.default_route.metric_type,
                                   Ipv4Address{});
    router.static_as_external_lsas.push_back(lsa);
    external_lsa_install_and_flood(router, lsa);
}

void redistributed_route(OspfRouter& router, const netaddr::Ipv4Prefix& prefix, int metric,
                         ExternalMetricType type, bool withdraw) {
    if (!router.cfg.redistribution.enabled) return;
    const Ipv4Address lsid = prefix.network();
    LsaRef existing;
    for (const LsaRef& l : router.static_as_external_lsas) {
        if (l && l->header.type == LsaType::AsExternalLinks && l->header.link_state_id == lsid &&
            l->header.router_id == router.router_id) {
            existing = l;
            break;
        }
    }
    if (withdraw) {
        if (!existing) return;
        OspfArea* area = nullptr;
        for (const auto& a : router.areas) {
            if (!a->interfaces.empty()) {
                area = a.get();
                break;
            }
        }
        if (area != nullptr) lsa_flush(*area, existing);
        router.static_as_external_lsas.erase(
            std::remove(router.static_as_external_lsas.begin(), router.static_as_external_lsas.end(), existing),
            router.static_as_external_lsas.end());
        return;
    }
    asbr_announcement_originate(router);
    LsaRef lsa = make_external_lsa(router, prefix, metric, type, Ipv4Address{});
    if (existing) {
        router.static_as_external_lsas.erase(
            std::remove(router.static_as_external_lsas.begin(), router.static_as_external_lsas.end(), existing),
            router.static_as_external_lsas.end());
    }
    router.static_as_external_lsas.push_back(lsa);
    external_lsa_install_and_flood(router, lsa);
}

void register_models(ProcessModelRegistry& reg) {
    (void)reg.add<OspfRoot>(std::string(OspfRoot::kModelName));
    (void)reg.add<OspfProcessModel>(std::string(OspfProcessModel::kModelName));
    (void)reg.add<OspfInterfaceProc>(std::string(OspfInterfaceProc::kModelName));
    (void)reg.add<OspfNeighborProc>(std::string(OspfNeighborProc::kModelName));
    (void)reg.add<OspfVirtualInterfaceProc>(std::string(OspfVirtualInterfaceProc::kModelName));
}

}  // namespace netlab::ospf
