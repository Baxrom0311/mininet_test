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
    // spec 16.2: `Hello Interval`, `Hold Time` and `Split Horizon` are three separate tables
    // indexed by AS number, each resolved by its own row lookup with its own fallback and its own
    // log entry. `AS(es)` is a different attribute -- which ASes send updates on this interface --
    // and is used for `eigrp_used`, not as a substitute for the three lookups. A row list left
    // empty means the row's single value applies to every AS of this interface. The reference
    // passes `EigrpC_Attr_Hello_Int` for the hold-time entry too, which is a copy-paste defect
    // (19.30); we name the right attribute.
    bool hello_found = false;
    out.hello_period = kDefaultHelloInterval;
    if (!row->hello_interval_rows.empty()) {
        for (const auto& r : row->hello_interval_rows) {
            if (r.first != as_id) continue;
            out.hello_period = r.second;
            hello_found = true;
            break;
        }
    } else if (for_this_as) {
        out.hello_period = row->hello_interval;
        hello_found = true;
    }
    if (!hello_found) log.emplace_back(ConfigLog::NoConfForAs, AttrKind::HelloInt);

    bool hold_found = false;
    double hold_raw = kHoldTimeThreeHelloTimes;
    if (!row->hold_time_rows.empty()) {
        for (const auto& r : row->hold_time_rows) {
            if (r.first != as_id) continue;
            hold_raw = r.second;
            hold_found = true;
            break;
        }
    } else if (for_this_as) {
        hold_raw = row->hold_time;
        hold_found = true;
    }
    // A missing row and the symbol "3 Hello Times" both mean three times whatever hello interval
    // was resolved above.
    out.hold_time = (!hold_found || hold_raw == kHoldTimeThreeHelloTimes)
                        ? kDefaultHoldTimeFactor * out.hello_period
                        : hold_raw;
    if (!hold_found) log.emplace_back(ConfigLog::NoConfForAs, AttrKind::HoldTime);

    bool split_found = false;
    out.split_horizon = true;
    if (!row->split_horizon_rows.empty()) {
        for (const auto& r : row->split_horizon_rows) {
            if (r.first != as_id) continue;
            out.split_horizon = r.second;
            split_found = true;
            break;
        }
    } else if (for_this_as) {
        out.split_horizon = row->split_horizon;
        split_found = true;
    }
    if (!split_found) log.emplace_back(ConfigLog::NoConfForAs, AttrKind::SplitHor);

    if (loopback) return out;
    // spec 16.2: the values are NOT corrected, only reported -- and the comparison is made after
    // both fallbacks, so a fallback value that happens to violate it is reported too.
    if (out.hello_period >= out.hold_time) {
        log.emplace_back(ConfigLog::HelloGreaterThanHold, AttrKind::HelloInt);
    }
    return out;
}

}  // namespace netlab::eigrp
