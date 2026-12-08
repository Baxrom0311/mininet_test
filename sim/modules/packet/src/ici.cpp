#include "netlab/packet/ici.hpp"

namespace netlab::packet {

Record& Ici::rec_mut() {
    if (rec_.use_count() > 1) rec_ = std::make_shared<Record>(*rec_);
    return *rec_;
}

}  // namespace netlab::packet
