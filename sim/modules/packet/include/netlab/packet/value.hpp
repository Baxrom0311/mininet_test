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

}  // namespace netlab::packet
