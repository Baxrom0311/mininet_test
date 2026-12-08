#pragma once
#include <cstddef>
#include <span>

#include "netlab/packet/bitio.hpp"
#include "netlab/packet/error.hpp"
#include "netlab/packet/value.hpp"

namespace netlab::netaddr {

// Codecs reuse the packet module's error vocabulary so a header decode and a packet decode compose.
using CodecErrc = packet::Errc;
using CodecError = packet::Error;
using CodecStatus = packet::Status;
template <class T>
using CodecResult = packet::Result<T>;
using Bytes = packet::Bytes;
using ByteSpan = std::span<const std::byte>;

template <class H>
struct Decoded {
    H header;
    std::size_t end_bit;  // bit offset just past the header (always a multiple of 8 for these codecs)
    std::size_t end_byte() const { return end_bit / 8; }
};

// Every header type H provides:
//   CodecStatus encode(const H&, packet::BitWriter&);   // appends the header bits
//   CodecResult<Bytes> encode(const H&);                // convenience: a fresh byte vector
//   template<> CodecResult<Decoded<H>> decode<H>(ByteSpan, std::size_t bit_offset);
template <class H>
CodecResult<Decoded<H>> decode(ByteSpan data, std::size_t bit_offset = 0);

inline Bytes to_bytes(std::span<const std::uint8_t> s) {
    Bytes b(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) b[i] = static_cast<std::byte>(s[i]);
    return b;
}

}  // namespace netlab::netaddr
