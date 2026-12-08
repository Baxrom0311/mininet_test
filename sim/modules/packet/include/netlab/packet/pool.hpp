#pragma once
#include <cstddef>
#include <memory>
#include <memory_resource>

namespace netlab::packet {

// Size-class free-list arena for packet bodies. Blocks <= 1 KiB are carved from 64 KiB chunks and
// recycled; larger/over-aligned requests fall through to the default heap.
// Rules: the pool must outlive every Packet/Ici created from it. Allocation and release are
// serialized by an internal mutex, so a packet moved to another partition may be destroyed there.
// Memory goes back to the OS only when the pool is destroyed.
class PacketPool {
public:
    PacketPool();
    ~PacketPool();
    PacketPool(const PacketPool&) = delete;
    PacketPool& operator=(const PacketPool&) = delete;

    std::pmr::memory_resource* resource();
    std::size_t live_blocks() const;
    std::size_t chunk_count() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace netlab::packet
