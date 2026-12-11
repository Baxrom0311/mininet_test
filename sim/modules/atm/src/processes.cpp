// The setup registries and the model registration shared by the two ATM process models.
#include "netlab/atm/processes.hpp"

#include <atomic>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <string_view>
#include <utility>
#include <variant>

namespace netlab::atm {

namespace {

// Keyed by (network epoch, module) so two networks built in one test process cannot collide.
// Written before a run, read-only while it runs.
//
// The epoch, and not the network's ADDRESS, is what identifies the network, and the reason is a
// recycled pointer. The registry used to be keyed by `(const process::Network*, ObjId)`; a
// network destroyed without `clear_atm_setups_for` left its entries behind, and a later network
// built at the same address - which placement-new makes certain and the ordinary allocator makes
// likely - found them. A module whose own setup had never been installed then silently adopted a
// foreign one: a dead scenario's ports, connections, policers and weights. The epoch is stamped
// into the network's own simulation attributes, so it dies with the network and can never be
// reused. Integer keys also mean the registry has no address ordering left in it at all.
using Key = std::pair<std::int64_t, process::ObjId>;

constexpr std::string_view kEpochAttr = "ATM setup epoch";

// The values are shared pointers so that a process that has picked its setup up keeps it alive.
// `clear_atm_setups` can then be called at any moment - a test calls it before every build -
// without the chance of leaving a running process holding a freed configuration, which it would
// dereference on every cell.
std::map<Key, std::shared_ptr<const SwitchSetup>>& switch_setups() {
    static std::map<Key, std::shared_ptr<const SwitchSetup>> m;
    return m;
}
std::map<Key, std::shared_ptr<const HostSetup>>& host_setups() {
    static std::map<Key, std::shared_ptr<const HostSetup>> m;
    return m;
}

// The epoch of a network that is being written to, assigning one if it has none yet. Epochs are
// never reused within a process.
std::int64_t epoch_for_write(process::Network& net) {
    if (auto v = net.sim_attr(kEpochAttr); v) {
        if (const auto* n = std::get_if<std::int64_t>(&*v)) return *n;
    }
    // Atomic because nothing stops a caller from building two networks on two threads; it costs
    // nothing, since this runs while a network is being built and never during a run.
    static std::atomic<std::int64_t> next{1};
    const std::int64_t mine = next.fetch_add(1, std::memory_order_relaxed);
    net.set_sim_attr(kEpochAttr, process::AttrValue{mine});
    return mine;
}

// The epoch of a network that is being read, or 0 when it never had one - which means nothing was
// ever registered for it and every lookup must miss.
std::int64_t epoch_for_read(const process::Network& net) {
    if (auto v = net.sim_attr(kEpochAttr); v) {
        if (const auto* n = std::get_if<std::int64_t>(&*v)) return *n;
    }
    return 0;
}

}  // namespace

void set_switch_setup(process::Network& net, process::ObjId module, SwitchSetup setup) {
    switch_setups()[Key{epoch_for_write(net), module}] =
        std::make_shared<const SwitchSetup>(std::move(setup));
}
void set_host_setup(process::Network& net, process::ObjId module, HostSetup setup) {
    host_setups()[Key{epoch_for_write(net), module}] =
        std::make_shared<const HostSetup>(std::move(setup));
}
std::shared_ptr<const SwitchSetup> switch_setup_of(const process::Network& net,
                                                  process::ObjId module) {
    const std::int64_t e = epoch_for_read(net);
    if (e == 0) return nullptr;
    auto it = switch_setups().find(Key{e, module});
    return it == switch_setups().end() ? nullptr : it->second;
}
std::shared_ptr<const HostSetup> host_setup_of(const process::Network& net,
                                               process::ObjId module) {
    const std::int64_t e = epoch_for_read(net);
    if (e == 0) return nullptr;
    auto it = host_setups().find(Key{e, module});
    return it == host_setups().end() ? nullptr : it->second;
}
void clear_atm_setups() {
    switch_setups().clear();
    host_setups().clear();
}

void clear_atm_setups_for(const process::Network& net) {
    // Still worth doing, so a long-lived process does not accumulate the setups of every network
    // it has ever built. It is no longer needed for CORRECTNESS: the epoch cannot be reused, so a
    // forgotten entry can never be found by a different network.
    const std::int64_t e = epoch_for_read(net);
    if (e == 0) return;
    auto erase_from = [e](auto& m) {
        for (auto it = m.begin(); it != m.end();) {
            it = it->first.first == e ? m.erase(it) : std::next(it);
        }
    };
    erase_from(switch_setups());
    erase_from(host_setups());
}

AtmSwitchProcess* switch_process_of(process::Network& net, process::ObjId module) {
    process::ProcessorModule* m = net.module(module);
    if (m == nullptr) return nullptr;
    return dynamic_cast<AtmSwitchProcess*>(m->process(m->root()));
}

AtmUniProcess* uni_process_of(process::Network& net, process::ObjId module) {
    process::ProcessorModule* m = net.module(module);
    if (m == nullptr) return nullptr;
    return dynamic_cast<AtmUniProcess*>(m->process(m->root()));
}

const AtmSwitchProcess* switch_process_of(const process::Network& net, process::ObjId module) {
    return switch_process_of(const_cast<process::Network&>(net), module);
}

const AtmUniProcess* uni_process_of(const process::Network& net, process::ObjId module) {
    return uni_process_of(const_cast<process::Network&>(net), module);
}

}  // namespace netlab::atm
