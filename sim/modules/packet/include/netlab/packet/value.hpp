#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "netlab/packet/format.hpp"

namespace netlab::packet {

class Packet;
using Bytes = std::vector<std::byte>;
using NestedPacket = std::shared_ptr<const Packet>;

// Alternative index == FieldKind.
using Value = std::variant<std::uint64_t, std::int64_t, double, std::string, Bytes, NestedPacket>;

inline Value default_value(FieldKind k) {
    switch (k) {
        case FieldKind::UInt: return Value{std::in_place_index<0>, std::uint64_t{0}};
        case FieldKind::Int: return Value{std::in_place_index<1>, std::int64_t{0}};
        case FieldKind::Double: return Value{std::in_place_index<2>, 0.0};
        case FieldKind::String: return Value{std::in_place_index<3>};
        case FieldKind::Bytes: return Value{std::in_place_index<4>};
        case FieldKind::Packet: return Value{std::in_place_index<5>};
    }
    return Value{};
}

// The value a field starts at: its declared default when the format declares one, else the kind's
// zero. FieldDefault's alternatives are the first four of Value's in the same order, so the
// conversion is a visit that preserves the alternative index.
inline Value initial_value(const FieldDef& f) {
    if (!f.initial) return default_value(f.kind);
    return std::visit([](const auto& x) { return Value{x}; }, *f.initial);
}

}  // namespace netlab::packet
