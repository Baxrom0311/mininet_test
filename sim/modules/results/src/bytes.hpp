#pragma once
// Internal little-endian load/store helpers (host is asserted little-endian in common.hpp).
#include <cstddef>
#include <cstring>

#include "netlab/results/common.hpp"

namespace netlab::results::detail {

template <class T>
inline void put(std::byte* p, T v) noexcept {
    std::memcpy(p, &v, sizeof v);
}
template <class T>
inline T get(const std::byte* p) noexcept {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

}  // namespace netlab::results::detail
