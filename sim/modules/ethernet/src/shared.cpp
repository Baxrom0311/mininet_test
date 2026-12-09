#include "netlab/ethernet/shared.hpp"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <vector>

#include "netlab/process/attributes.hpp"

namespace netlab::ethernet {

void AutoAddrPool::register_mac(ObjId module, std::int64_t configured, bool connected,
                                bool invalid_destination) {
    std::lock_guard lk(mu_);
    for (Reg& r : regs_) {
        if (r.module != module) continue;
        const bool changes = r.configured != configured || (connected && !r.connected) ||
                             (invalid_destination && !r.invalid_destination);
        if (!changes) return;  // a repeated registration with the same values is a no-op
        if (finalized_) {
            // Addresses from this pool have already been handed out (and cached by the MACs and
            // the MAC interfaces that read them). Changing a record now would make the result
            // depend on how far each partition had got, so the registration is refused and
            // reported instead.
            late_ = true;
            return;
        }
        r.configured = configured;
        r.connected = r.connected || connected;
        r.invalid_destination = r.invalid_destination || invalid_destination;
        return;
    }
    if (finalized_) {
        late_ = true;
        return;
    }
    regs_.push_back(Reg{module, configured, connected, invalid_destination});
}

bool AutoAddrPool::late_registration() const {
    std::lock_guard lk(mu_);
    return late_;
}

void AutoAddrPool::finalize() {
    std::lock_guard lk(mu_);
    finalize_locked();
}

void AutoAddrPool::bind_network(process::Network* net) {
    std::lock_guard lk(mu_);
    net_ = net;
}

void AutoAddrPool::finalize_locked() {
    if (finalized_) return;
    finalized_ = true;
    duplicate_ = false;

    // The configured address of every registration is taken from the attribute store now, so a
    // scenario that writes `MAC Parameters.Address` after the link was attached is honoured and
    // the resolution does not depend on when it runs (the attribute is only ever written before
    // the run; the store is mutex-protected).
    if (net_ != nullptr) {
        for (Reg& r : regs_) {
            if (auto v = net_->attr(r.module, "MAC Parameters.Address"))
                if (auto i = process::attr_as_int(*v)) r.configured = *i;
        }
    }

    std::vector<Reg> regs = regs_;
    std::sort(regs.begin(), regs.end(), [](const Reg& a, const Reg& b) { return a.module < b.module; });

    // The pool has one slot per registered MAC; the slot index is the address.
    const std::int64_t count = static_cast<std::int64_t>(regs.size());
    std::vector<Record> slots(static_cast<std::size_t>(count));
    std::vector<Record> big;
    std::int64_t next_dyn = 0;

    for (const Reg& r : regs) {
        if (!r.connected) continue;  // registers, takes no address
        const std::int64_t cfg = r.configured;
        if (cfg == kAutoAssignAddr || cfg == kUninitAddr || cfg == kNoAddrAttr) {
            std::int64_t i = next_dyn;
            while (i < count && slots[static_cast<std::size_t>(i)].module != process::kInvalidObjId) ++i;
            if (i >= count) continue;
            Record& rec = slots[static_cast<std::size_t>(i)];
            rec = Record{i, r.module, true, true};
            next_dyn = i + 1;
        } else if (cfg < count) {
            Record& rec = slots[static_cast<std::size_t>(cfg)];
            if (rec.module != process::kInvalidObjId) {
                if (!rec.dynamic) {
                    duplicate_ = true;
                    continue;
                }
                // Bump the dynamically assigned MAC to the next free slot.
                std::int64_t i = cfg + 1;
                while (i < count && slots[static_cast<std::size_t>(i)].module != process::kInvalidObjId) ++i;
                if (i < count) {
                    Record moved = rec;
                    moved.address = i;
                    slots[static_cast<std::size_t>(i)] = moved;
                    if (next_dyn <= i) next_dyn = i + 1;
                }
            }
            rec = Record{cfg, r.module, true, false};
        } else {
            auto it = std::lower_bound(big.begin(), big.end(), cfg,
                                       [](const Record& a, std::int64_t v) { return a.address < v; });
            if (it != big.end() && it->address == cfg) {
                duplicate_ = true;
                continue;
            }
            big.insert(it, Record{cfg, r.module, true, false});
        }
    }

    // Compaction: used slots keep their order, the large static addresses follow, so that
    // index-based destination picking is uniform over all valid records.
    records_.clear();
    records_.reserve(slots.size() + big.size());
    for (const Record& r : slots)
        if (r.module != process::kInvalidObjId) records_.push_back(r);
    for (const Record& r : big) records_.push_back(r);
    for (Record& r : records_) {
        if (std::find(invalid_.begin(), invalid_.end(), r.address) != invalid_.end()) r.valid_destination = false;
        for (const Reg& g : regs_)
            if (g.module == r.module && g.invalid_destination) r.valid_destination = false;
    }
}

std::optional<std::int64_t> AutoAddrPool::address_of(ObjId module) {
    std::lock_guard lk(mu_);
    finalize_locked();
    for (const Record& r : records_)
        if (r.module == module) return r.address;
    return std::nullopt;
}

std::vector<std::int64_t> AutoAddrPool::destinations() {
    std::lock_guard lk(mu_);
    finalize_locked();
    std::vector<std::int64_t> out;
    for (const Record& r : records_)
        if (r.valid_destination) out.push_back(r.address);
    return out;
}

void AutoAddrPool::set_invalid_destination(std::int64_t address) {
    std::lock_guard lk(mu_);
    if (std::find(invalid_.begin(), invalid_.end(), address) == invalid_.end()) invalid_.push_back(address);
    for (Record& r : records_)
        if (r.address == address) r.valid_destination = false;
}

bool AutoAddrPool::duplicate_static() const {
    std::lock_guard lk(mu_);
    return duplicate_;
}

std::size_t AutoAddrPool::elem_count() const {
    std::lock_guard lk(mu_);
    return regs_.size();
}

MacSvars* EthShared::svars(ObjId module) {
    std::lock_guard lk(mu_);
    auto it = svars_.find(module);
    if (it == svars_.end()) it = svars_.emplace(module, std::make_unique<MacSvars>()).first;
    return it->second.get();
}

bool EthShared::claim_bridge_address(std::int64_t address) {
    std::lock_guard lk(mu_);
    auto it = std::lower_bound(bridge_addrs_.begin(), bridge_addrs_.end(), address);
    if (it != bridge_addrs_.end() && *it == address) return false;
    bridge_addrs_.insert(it, address);
    return true;
}

bool EthShared::bridge_address_taken(std::int64_t address) const {
    std::lock_guard lk(mu_);
    return std::binary_search(bridge_addrs_.begin(), bridge_addrs_.end(), address);
}

namespace {
// Installed instances. The simulation attribute stores an index into this table (1-based), so no
// address-derived value ever enters model state and a stale handle is detectable.
std::mutex g_instances_mu;
std::vector<EthShared*> g_instances;
}  // namespace

EthShared::~EthShared() {
    std::lock_guard lk(g_instances_mu);
    for (EthShared*& e : g_instances)
        if (e == this) e = nullptr;
}

void EthShared::install(process::Network& net, EthShared& s) {
    s.addrs_.bind_network(&net);
    std::int64_t handle = 0;
    {
        std::lock_guard lk(g_instances_mu);
        for (std::size_t i = 0; i < g_instances.size() && handle == 0; ++i)
            if (g_instances[i] == &s) handle = static_cast<std::int64_t>(i) + 1;
        if (handle == 0) {
            g_instances.push_back(&s);
            handle = static_cast<std::int64_t>(g_instances.size());
        }
    }
    net.set_sim_attr(kSimAttr, handle);
}

EthShared* EthShared::of(process::Network& net) {
    auto v = net.sim_attr(kSimAttr);
    if (!v) return nullptr;
    auto* i = std::get_if<std::int64_t>(&*v);
    if (i == nullptr || *i <= 0) return nullptr;
    const std::size_t index = static_cast<std::size_t>(*i - 1);
    std::lock_guard lk(g_instances_mu);
    if (index >= g_instances.size()) return nullptr;
    return g_instances[index];
}

}  // namespace netlab::ethernet
