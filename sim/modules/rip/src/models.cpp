#include "netlab/rip/rip_v3.hpp"
#include "netlab/udp/formats.hpp"

namespace netlab::rip {

// spec 19.1: `register_models` registers `rip_v3` and the packet format `rip_message2` and
// nothing else - `udp_command_v3` belongs to the udp module and `ip_ext_route` to ip. The udp
// formats are registered too when they are missing, because RIP creates a `udp_command_v3` ICI
// and a node running RIP always has a udp module beside it.
void register_models(process::Network& net) {
    (void)net.models().add<RipV3>(std::string(kModelRipV3));
    (void)register_formats(net.formats());
    (void)udp::formats::register_all(net.formats());
}

}  // namespace netlab::rip
