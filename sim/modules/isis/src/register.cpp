#include "netlab/isis/formats.hpp"
#include "netlab/isis/processes.hpp"

namespace netlab::isis {

void register_models(process::Network& net) {
    (void)net.models().add<Isis>(std::string(Isis::kModelName));
    (void)net.models().add<IsisInterfaceFsm>(std::string(IsisInterfaceFsm::kModelName));
    (void)net.models().add<IsisNeighborFsm>(std::string(IsisNeighborFsm::kModelName));
    register_formats(net.formats());
}

}  // namespace netlab::isis
