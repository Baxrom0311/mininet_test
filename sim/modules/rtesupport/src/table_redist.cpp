// The redistribution engine (spec section 13.3-13.6) and the redistribution matrix (13.1).
#include <algorithm>

#include "netlab/rtesupport/table.hpp"

namespace netlab::rtesupport {

std::string_view to_string(RedistType t) {
    switch (t) {
        case RedistType::Add: return "ADD";
        case RedistType::Withdraw: return "WITHDRAW";
        case RedistType::Update: return "UPDATE";
        case RedistType::UpdateDirect: return "UPDATE_DIRECT";
    }
    return {};
}

// ---- the matrix -------------------------------------------------------------------------------

RedistMatrixRow& RedistMatrix::row_for(RouteProcId source) {
    const auto at =
        std::find_if(rows_.begin(), rows_.end(), [source](const RedistMatrixRow& r) { return r.routeproc_id >= source; });
    if (at != rows_.end() && at->routeproc_id == source) return *at;
    return *rows_.insert(at, RedistMatrixRow{source, {}});
}

bool RedistMatrix::install(RouteProcId target, RouteProcId source, double metric, std::int8_t bgp_redist_type,
                           Family family, const void* route_map) {
    // The installer does NOT look for an existing (source, target) pair: it finds or creates the
    // source row and then appends a fresh record at the tail, carrying exactly ONE address-family
    // flag. Two consequences that are observable and must be kept: configuring the same pair for
    // IPv4 and then for IPv6 leaves two one-family records, which is what the row's size -- and
    // therefore the owner-change withdrawal split of 13.4 -- counts; and configuring the same
    // pair and family twice makes the target receive two interrupts per route change.
    //
    // It also has no "a process never redistributes into itself" test: rule 1 of 14.2 belongs to
    // the protocol-side configuration algorithm, which applies it before calling in here.
    RedistMatrixRow& row = row_for(source);
    RedistInfoEntry e;
    e.routeproc_id = target;
    e.redist_metric = metric;
    e.bgp_redist_type = bgp_redist_type;
    e.flags = family_flag(family);
    e.rte_map_entry = route_map;
    row.targets.push_back(e);
    return true;
}

const RedistMatrixRow* RedistMatrix::row(RouteProcId source) const {
    for (const RedistMatrixRow& r : rows_) {
        if (r.routeproc_id == source) return &r;
    }
    return nullptr;
}

std::optional<double> RedistMatrix::metric(RouteProcId target, RouteProcId source, Family family) const {
    const RedistMatrixRow* r = row(source);
    if (r == nullptr) return std::nullopt;
    for (const RedistInfoEntry& e : r->targets) {
        if (e.routeproc_id == target && family_is_set(e, family)) return e.redist_metric;
    }
    return std::nullopt;
}

const void* RedistMatrix::route_map(RouteProcId target, RouteProcId source, Family family) const {
    const RedistMatrixRow* r = row(source);
    if (r == nullptr) return nullptr;
    for (const RedistInfoEntry& e : r->targets) {
        if (e.routeproc_id == target && family_is_set(e, family)) return e.rte_map_entry;
    }
    return nullptr;
}

bool RedistMatrix::redistributes_direct(RouteProcId target, Family family) const {
    const RedistMatrixRow* r = row(routeproc_id(RouteProto::DirectlyConnected));
    if (r == nullptr) return false;
    for (const RedistInfoEntry& e : r->targets) {
        if (e.routeproc_id == target && family_is_set(e, family)) return true;
    }
    return false;
}

// ---- the engine -------------------------------------------------------------------------------

RouteEntry CommonRouteTable::entry_copy_normalised(const RouteEntry& e) {
    RouteEntry copy = e;
    // A default-network candidate borrows its resolver's hop list; the copy must be
    // self-contained.
    copy.next_hop_list = e.hops();
    copy.hop_share = nullptr;
    copy.route_src_proto = normalise(e.route_src_proto);
    for (Backup& b : copy.backup_list) b.route_proto = normalise(b.route_proto);
    return copy;
}

std::size_t CommonRouteTable::prune_backups(RouteEntry& copy, RouteProcId target,
                                            const RedistMatrixRow* source_row) const {
    (void)source_row;
    std::vector<Backup> kept;
    for (const Backup& b : copy.backup_list) {
        const RedistMatrixRow* row = matrix_.row(normalise(b.route_proto));
        if (row == nullptr) continue;
        const bool wanted = std::any_of(row->targets.begin(), row->targets.end(),
                                        [target](const RedistInfoEntry& e) { return e.routeproc_id == target; });
        if (wanted) kept.push_back(b);
    }
    copy.backup_list = std::move(kept);
    return copy.backup_list.size();
}

void CommonRouteTable::inject(RedistType type, process::ProHandle target, RouteEntry copy) {
    if (!inject_) return;
    auto payload = std::make_unique<RedistInfoPayload>();
    payload->rte_table_entry = std::move(copy);
    payload->redist_type = type;
    payload->route_table = this;
    inject_(target, std::move(payload));
}

void CommonRouteTable::redistribute(const RouteEntry& route, RedistType type, RouteProcId removed_proto) {
    // No redistribution interrupt is ever sent while the forwarding table is being imported
    // (spec 16.7).
    if (importing_) return;
    const RouteProcId src = normalise(route.route_src_proto);
    const RouteProcId removed = normalise(removed_proto);
    const RedistMatrixRow* from_row = matrix_.row(src);
    const Family family = route.dest_prefix.family;

    auto row_wants = [family](const RedistMatrixRow* row, RouteProcId target) {
        if (row == nullptr) return false;
        return std::any_of(row->targets.begin(), row->targets.end(), [family, target](const RedistInfoEntry& e) {
            return e.routeproc_id == target && family_is_set(e, family);
        });
    };

    if (type == RedistType::UpdateDirect) {
        // The engine iterates over EVERY routing process of the node (the ascending-id vector),
        // not over a matrix row, because the set of protocols offering this connected prefix has
        // to be computed per target (spec 13.3).
        const std::vector<RoutingProcess> procs = procs_;  // a copy: an injector may register more
        for (const RoutingProcess& proc : procs) {
            RouteEntry copy = entry_copy_normalised(route);
            const std::size_t n = prune_backups(copy, proc.id, from_row);
            bool redistributes_direct = false;
            if (from_row != nullptr && n == 0) redistributes_direct = row_wants(from_row, proc.id);
            bool redistribute_withdrawal = false;
            if (n == 0 && !redistributes_direct && routeproc_valid(removed_proto)) {
                redistribute_withdrawal = row_wants(matrix_.row(removed), proc.id);
            }
            if (n == 0 && !redistributes_direct && !redistribute_withdrawal) continue;
            if (redistribute_withdrawal) {
                copy.route_src_proto = removed;
                inject(RedistType::Withdraw, proc.handle, std::move(copy));
            } else {
                inject(type, proc.handle, std::move(copy));
            }
        }
        return;
    }

    std::vector<RedistInfoEntry> targets;
    std::size_t non_withdraw_count = 0;
    if (!routeproc_valid(removed_proto)) {
        if (from_row == nullptr) return;  // nobody redistributes this protocol
        targets = from_row->targets;
        non_withdraw_count = targets.size();
    } else {
        const RedistMatrixRow* removed_row = matrix_.row(removed);
        non_withdraw_count = from_row != nullptr ? from_row->targets.size() : 0;
        // Spec 13.4: the new owner's targets first, then those of the old owner's targets that
        // are not already present.
        if (from_row != nullptr) targets = from_row->targets;
        if (removed_row != nullptr) {
            for (const RedistInfoEntry& e : removed_row->targets) {
                const bool present = std::any_of(targets.begin(), targets.begin() +
                                                                      static_cast<std::ptrdiff_t>(non_withdraw_count),
                                                 [&e](const RedistInfoEntry& t) {
                                                     return t.routeproc_id == e.routeproc_id;
                                                 });
                if (!present) targets.push_back(e);
            }
        }
    }

    for (std::size_t i = 0; i < targets.size(); ++i) {
        const RedistInfoEntry& r = targets[i];
        if (!family_is_set(r, family)) continue;
        const auto handle = process_handle(r.routeproc_id);
        // A missing target process is skipped silently, which is what makes it safe to
        // redistribute at time 0 before every protocol process exists (spec 13.3).
        if (!handle.has_value()) continue;
        RouteEntry copy = entry_copy_normalised(route);
        RedistType t = type;
        std::int32_t src_code = protocol_of(route.route_src_proto);
        if (i >= non_withdraw_count) {
            t = RedistType::Withdraw;
            copy.route_src_proto = removed;
            src_code = protocol_of(removed_proto);
        }
        // The IBGP filter is applied last and tests the RAW, un-normalised protocol code, so it
        // can suppress a withdrawal as well as an update (spec 13.3).
        if (src_code == static_cast<std::int32_t>(RouteProto::Ibgp) && r.bgp_redist_type == kBgpEbgpOnly) continue;
        inject(t, *handle, std::move(copy));
    }
}

std::size_t CommonRouteTable::redistribute_whole_table() {
    std::size_t rounds = 0;
    for (const Family f : {Family::Ipv4, Family::Ipv6}) {
        if (!family_active(f)) {
            // Deviation 22.14: the real loop leaves the whole function instead of skipping the
            // iteration, so an IPv6-only node redistributes nothing at all at start-up.
            if (dev_.whole_table_skips_absent_family) continue;
            return rounds;
        }
        std::vector<const RouteEntry*> list;
        if (f == Family::Ipv4) {
            for (auto it = t4_.begin(); it != t4_.end(); ++it) list.push_back((*it).value.get());
        } else {
            for (auto it = t6_.begin(); it != t6_.end(); ++it) list.push_back((*it).value.get());
        }
        for (const RouteEntry* e : list) {
            redistribute(*e, RedistType::UpdateDirect, kRouteProcInvalid);
            ++rounds;
        }
    }
    return rounds;
}

}  // namespace netlab::rtesupport
