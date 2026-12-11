// The setup registries and the model registration shared by the two ATM process models.
#include "netlab/atm/processes.hpp"

#include <iterator>
#include <map>
#include <utility>

namespace netlab::atm {

namespace {

// Keyed by (network, module) so two networks built in one test process cannot collide. Written
// before a run, read-only while it runs.
using Key = std::pair<const process::Network*, process::ObjId>;

std::map<Key, SwitchSetup>& switch_setups() {
    static std::map<Key, SwitchSetup> m;
    return m;
}
std::map<Key, HostSetup>& host_setups() {
    static std::map<Key, HostSetup> m;
    return m;
}

}  // namespace

void set_switch_setup(const process::Network& net, process::ObjId module, SwitchSetup setup) {
    switch_setups()[Key{&net, module}] = std::move(setup);
}
void set_host_setup(const process::Network& net, process::ObjId module, HostSetup setup) {
    host_setups()[Key{&net, module}] = std::move(setup);
}
const SwitchSetup* switch_setup_of(const process::Network& net, process::ObjId module) {
    auto it = switch_setups().find(Key{&net, module});
    return it == switch_setups().end() ? nullptr : &it->second;
}
const HostSetup* host_setup_of(const process::Network& net, process::ObjId module) {
    auto it = host_setups().find(Key{&net, module});
    return it == host_setups().end() ? nullptr : &it->second;
}
void clear_atm_setups() {
    switch_setups().clear();
    host_setups().clear();
}

void clear_atm_setups_for(const process::Network& net) {
    // A destroyed network's entries have to go, or a later network allocated at the same address
    // could read a stale setup for a module whose own setup was never installed.
    auto erase_from = [&net](auto& m) {
        for (auto it = m.begin(); it != m.end();) {
            it = it->first.first == &net ? m.erase(it) : std::next(it);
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
