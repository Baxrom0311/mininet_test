#pragma once
#include <memory>

#include "netlab/packet/record.hpp"

namespace netlab::packet {

// Interface control info: a typed key/value bag described by a registered Format.
// Copy is O(1) (copy-on-write); attach to packets (Packet::set_ici) or to interrupts later.
// Threading: same rule as Packet - owned by one partition at a time, transferred by move.
class Ici : public FieldAccess<Ici> {
public:
    Ici() : rec_(std::make_shared<Record>()) {}
    explicit Ici(std::shared_ptr<const Format> fmt) : rec_(std::make_shared<Record>(std::move(fmt))) {}

    const std::shared_ptr<const Format>& format() const { return rec_->format(); }
    const Record& rec() const { return *rec_; }
    Record& rec_mut();  // detaches if shared
    // In-place access to the shared record: a write is seen by every copy instead of detaching.
    // The reference simulator installs an ICI by pointer, so a called model writes into the
    // *caller's* ICI (that is how a TCP/UDP command ICI returns a connection id or a status to
    // the application). Only use it for an ICI whose holders all live in one partition (an
    // installed command ICI does); ordinary copies must use rec_mut().
    Record& rec_shared_mut() { return *rec_; }
    bool shares_storage_with(const Ici& o) const { return rec_ == o.rec_; }

private:
    std::shared_ptr<Record> rec_;
};

}  // namespace netlab::packet
