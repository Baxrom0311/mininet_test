#pragma once
// Minimal fork/join pool: run(n, fn) executes fn(0..n-1) across the pool and the calling
// thread and returns when all are done (a full barrier). Task->thread mapping is dynamic;
// the kernel's results never depend on it.
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace netlab::kernel {

class WorkerPool {
public:
    explicit WorkerPool(unsigned total_threads);  // total includes the caller
    ~WorkerPool();
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    void run(std::size_t n, const std::function<void(std::size_t)>& fn);
    unsigned threads() const { return static_cast<unsigned>(workers_.size()) + 1; }

private:
    void work();
    void worker_main();

    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_start_;
    std::condition_variable cv_done_;
    std::uint64_t gen_ = 0;
    bool stop_ = false;
    std::size_t busy_ = 0;
    const std::function<void(std::size_t)>* job_ = nullptr;
    std::size_t n_ = 0;
    std::atomic<std::size_t> next_{0};
};

}  // namespace netlab::kernel
