#pragma once
#include <expected>
#include <string>

namespace netlab::packet {

enum class Errc {
    invalid_format,    // format definition rejected
    duplicate_format,  // registry already has that name
    conflicting_format,  // that name is registered, with a different definition
    unknown_field,
    type_mismatch,     // value kind differs from the field kind
    out_of_range,      // value does not fit the declared width
    not_serializable,  // format/field/packet cannot be bit-packed
    truncated,         // input ended before the format was complete
    invalid_argument,
};

struct Error {
    Errc code;
    std::string message;
};

using Status = std::expected<void, Error>;
template <class T>
using Result = std::expected<T, Error>;

inline std::unexpected<Error> fail(Errc c, std::string m) {
    return std::unexpected<Error>(Error{c, std::move(m)});
}

}  // namespace netlab::packet
