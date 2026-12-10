#include "netlab/framerelay/models.hpp"

#include <string>

#include "netlab/framerelay/access.hpp"
#include "netlab/framerelay/formats.hpp"
#include "netlab/framerelay/fr_switch.hpp"

namespace netlab::framerelay {

void register_models(process::Network& net) {
    register_formats(net.formats());
    if (net.models().find(kModelAccess) == nullptr) {
        (void)net.models().add<FrAccess>(std::string(kModelAccess));
    }
    if (net.models().find(kModelSwitch) == nullptr) {
        (void)net.models().add<FrSwitch>(std::string(kModelSwitch));
    }
}

}  // namespace netlab::framerelay
