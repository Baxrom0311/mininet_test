#include "netlab/packet/pool.hpp"

#include <array>
#include <mutex>
#include <new>
#include <vector>

namespace netlab::packet {

namespace {
constexpr std::size_t kGran = 16;
constexpr std::size_t kMaxBlock = 1024;
constexpr std::size_t kClasses = kMaxBlock / kGran;
constexpr std::size_t kChunk = 64 * 1024;
struct FreeNode {
    FreeNode* next;
};
}  // namespace

struct PacketPool::Impl final : std::pmr::memory_resource {
    mutable std::mutex mu;
    std::array<FreeNode*, kClasses + 1> free{};
    std::vector<void*> chunks;
    std::byte* cur = nullptr;
    std::size_t left = 0;
    std::size_t live = 0;

    ~Impl() override {
        for (void* c : chunks) ::operator delete(c, std::align_val_t{kGran});
    }

    void* do_allocate(std::size_t bytes, std::size_t align) override {
        if (bytes == 0) bytes = 1;
        if (bytes > kMaxBlock || align > kGran) return std::pmr::new_delete_resource()->allocate(bytes, align);
        std::size_t cls = (bytes + kGran - 1) / kGran;
        std::lock_guard<std::mutex> g(mu);
        ++live;
        if (FreeNode* n = free[cls]) {
            free[cls] = n->next;
            return n;
        }
        std::size_t sz = cls * kGran;
        if (left < sz) {
            cur = static_cast<std::byte*>(::operator new(kChunk, std::align_val_t{kGran}));
            chunks.push_back(cur);
            left = kChunk;
        }
        void* p = cur;
        cur += sz;
        left -= sz;
        return p;
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t align) override {
        if (bytes == 0) bytes = 1;
        if (bytes > kMaxBlock || align > kGran) {
            std::pmr::new_delete_resource()->deallocate(p, bytes, align);
            return;
        }
        std::size_t cls = (bytes + kGran - 1) / kGran;
        std::lock_guard<std::mutex> g(mu);
        --live;
        auto* n = static_cast<FreeNode*>(p);
        n->next = free[cls];
        free[cls] = n;
    }

    bool do_is_equal(const memory_resource& o) const noexcept override { return this == &o; }
};

PacketPool::PacketPool() : impl_(std::make_unique<Impl>()) {}
PacketPool::~PacketPool() = default;
std::pmr::memory_resource* PacketPool::resource() { return impl_.get(); }
std::size_t PacketPool::live_blocks() const {
    std::lock_guard<std::mutex> g(impl_->mu);
    return impl_->live;
}
std::size_t PacketPool::chunk_count() const {
    std::lock_guard<std::mutex> g(impl_->mu);
    return impl_->chunks.size();
}

}  // namespace netlab::packet
