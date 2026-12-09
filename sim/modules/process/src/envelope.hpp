#pragma once
// Internal: the payload of every kernel Message exchanged between processor modules, and the
// thread-local "current module" that the KP layer operates on.
#include <cstdint>
#include <functional>
#include <optional>

#include "netlab/packet/ici.hpp"
#include "netlab/packet/packet.hpp"
#include "netlab/process/module.hpp"

namespace netlab::process {

struct ProcessorModule::Envelope {
    IntrptType type = IntrptType::Invalid;
    int code = 0;
    int index = -1;                  // stream / statistic index at the destination
    ObjId source = kInvalidObjId;    // module (node for fail/recover) that caused the interrupt
    ObjId ev_owner = kInvalidObjId;  // module whose Evhandle counter issued ev_id
    std::uint64_t ev_id = 0;
    ProHandle target{};              // invalid -> root process of the destination
    bool quiet = false;              // stream: deposit the packet without an interrupt
    mutable packet::Packet pk;       // moved out at delivery (the envelope is uniquely owned)
    std::optional<packet::Ici> ici;
    void* state = nullptr;
    double stat_value = 0;
    std::function<void(void*)> fn;   // Procedure interrupts
    void* arg = nullptr;
};

namespace detail {
// The module whose process is executing on this thread (nullptr outside an invocation).
ProcessorModule*& current_module();
}  // namespace detail

}  // namespace netlab::process
