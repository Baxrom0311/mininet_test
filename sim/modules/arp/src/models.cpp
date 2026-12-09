#include "netlab/arp/models.hpp"

namespace netlab::arp {

process::KpStatus register_arp_models(process::ProcessModelRegistry& reg) {
    if (reg.find(kModelName)) return {};
    return reg.add<IpArpV4>(kModelName);
}

void register_arp(process::Network& net) {
    register_arp_formats(net.formats());
    (void)register_arp_models(net.models());
}

}  // namespace netlab::arp
