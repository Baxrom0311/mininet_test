#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "netlab/packet/value.hpp"

namespace netlab::packet {

// Big-endian network bit order: the first bit written is the MSB of the first byte.
class BitWriter {
public:
    void put(std::uint64_t v, unsigned n) {  // n in 0..64, low n bits of v
        while (n > 0) {
            if (bits_ % 8 == 0) buf_.push_back(std::byte{0});
            unsigned avail = 8 - static_cast<unsigned>(bits_ % 8);
            unsigned take = std::min(n, avail);
            auto chunk = static_cast<unsigned>((v >> (n - take)) & ((1u << take) - 1u));
            buf_.back() |= static_cast<std::byte>(chunk << (avail - take));
            bits_ += take;
            n -= take;
        }
    }
    void put_bytes(std::span<const std::byte> b) {
        for (auto x : b) put(static_cast<std::uint64_t>(x), 8);
    }
    std::size_t bit_size() const { return bits_; }
    Bytes take() { return std::move(buf_); }  // trailing pad bits are zero

private:
    Bytes buf_;
    std::size_t bits_ = 0;
};

class BitReader {
public:
    BitReader(std::span<const std::byte> data, std::size_t bit_pos = 0) : d_(data), pos_(bit_pos) {}
    std::size_t bit_pos() const { return pos_; }
    std::size_t remaining() const { return pos_ > d_.size() * 8 ? 0 : d_.size() * 8 - pos_; }

    Result<std::uint64_t> get(unsigned n) {
        if (n > remaining()) return fail(Errc::truncated, "bit reader: input truncated");
        std::uint64_t v = 0;
        while (n > 0) {
            unsigned avail = 8 - static_cast<unsigned>(pos_ % 8);
            unsigned take = std::min(n, avail);
            auto byte = static_cast<unsigned>(d_[pos_ / 8]);
            unsigned chunk = (byte >> (avail - take)) & ((1u << take) - 1u);
            v = (v << take) | chunk;
            pos_ += take;
            n -= take;
        }
        return v;
    }

private:
    std::span<const std::byte> d_;
    std::size_t pos_;
};

}  // namespace netlab::packet
