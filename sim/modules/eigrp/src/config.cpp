#include <algorithm>

#include "netlab/eigrp/config.hpp"

namespace netlab::eigrp {

bool RouteFilter::matches(const Ipv4Prefix& p) const {
    for (const RouteFilterRule& r : rules) {
        if (r.exact ? r.prefix == p : r.prefix.contains(p)) return true;
    }
    return false;
}

bool RouteFilter::permits(const Ipv4Prefix& p) const {
    for (const RouteFilterRule& r : rules) {
        if (r.exact ? r.prefix == p : r.prefix.contains(p)) return r.permit;
    }
    return implicit_permit;
}

const RouteFilter* AsConfig::filter(std::string_view name) const {
    for (const RouteFilter& f : filters) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

const RedistSource* RedistConfig::source(std::string_view protocol) const {
    for (const RedistSource& s : sources) {
        if (s.protocol == protocol) return &s;
    }
    return nullptr;
}

std::uint32_t AsConfig::admin_for(const Ipv4Prefix& p, bool external) const {
    // `Administrative Weight (Prefix)` overrides both defaults for the prefixes a row covers
    // (spec 10.3). A row applies to every prefix inside it, the rows are taken in configured
    // order, and a later row wins where two overlap -- which is what the attribute's own help
    // text tells the user when it says to enter the rows from the least to the most specific
    // network or risk some of them being overridden (spec 16.1). Matching the row's prefix
    // exactly, as this did, means a /8 row never applies to anything inside it.
    const std::pair<Ipv4Prefix, std::uint32_t>* best = nullptr;
    for (const auto& row : prefix_admin_weights) {
        if (row.first.contains(p)) best = &row;
    }
    if (best != nullptr) return best->second;
    return external ? admin_external : admin_internal;
}

ResolvedIface resolve_iface(const IfaceConfig* row, std::int32_t as_id, bool loopback,
                            std::vector<std::pair<ConfigLog, AttrKind>>& log) {
    ResolvedIface out;
    if (row == nullptr) {
        // spec 16.2: the whole `Interface Information` row is missing, so the defaults are used
        // and the "interface table attribute" entry is written.
        out.hello_period = kDefaultHelloInterval;
        out.hold_time = kDefaultHoldTime;
        out.split_horizon = true;
        log.emplace_back(ConfigLog::IntfTableAttr, AttrKind::HelloInt);
        return out;
    }
    const bool for_this_as = row->ases.empty() ||
                             std::find(row->ases.begin(), row->ases.end(), as_id) != row->ases.end();
    if (!for_this_as) {
        // The row exists but carries no sub-row for this AS: each of the three attributes falls
        // back and logs. The reference passes `EigrpC_Attr_Hello_Int` for the hold-time entry
        // too, which is a copy-paste defect (19.30); we name the right attribute.
        out.hello_period = kDefaultHelloInterval;
        log.emplace_back(ConfigLog::NoConfForAs, AttrKind::HelloInt);
        out.hold_time = kDefaultHoldTimeFactor * out.hello_period;
        log.emplace_back(ConfigLog::NoConfForAs, AttrKind::HoldTime);
        out.split_horizon = true;
        log.emplace_back(ConfigLog::NoConfForAs, AttrKind::SplitHor);
        return out;
    }
    out.hello_period = row->hello_interval;
    out.hold_time = row->hold_time == kHoldTimeThreeHelloTimes ? kDefaultHoldTimeFactor * out.hello_period
                                                               : row->hold_time;
    out.split_horizon = row->split_horizon;
    if (loopback) return out;
    // spec 16.2: the values are NOT corrected, only reported.
    if (out.hello_period >= out.hold_time) {
        log.emplace_back(ConfigLog::HelloGreaterThanHold, AttrKind::HelloInt);
    }
    return out;
}

}  // namespace netlab::eigrp
