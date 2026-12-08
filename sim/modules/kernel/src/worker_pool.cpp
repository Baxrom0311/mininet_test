#include "worker_pool.hpp"

namespace netlab::kernel {

WorkerPool::WorkerPool(unsigned total_threads) {
    for (unsigned i = 1; i < total_threads; ++i) workers_.emplace_back([this] { worker_main(); });
}

WorkerPool::~WorkerPool() {
    {
        std::lock_guard lk(m_);
        stop_ = true;
    }
    cv_start_.notify_all();
    for (auto& t : workers_) t.join();
}

void WorkerPool::work() {
    for (;;) {
        std::size_t i = next_.fetch_add(1, std::memory_order_relaxed);
        if (i >= n_) break;
        (*job_)(i);
    }
}

void WorkerPool::run(std::size_t n, const std::function<void(std::size_t)>& fn) {
    if (workers_.empty() || n <= 1) {
        for (std::size_t i = 0; i < n; ++i) fn(i);
        return;
    }
    {
        std::lock_guard lk(m_);
        job_ = &fn;
        n_ = n;
        next_.store(0, std::memory_order_relaxed);
        busy_ = workers_.size();
        ++gen_;
    }
    cv_start_.notify_all();
    work();
    std::unique_lock lk(m_);
    cv_done_.wait(lk, [this] { return busy_ == 0; });
    job_ = nullptr;
}

void WorkerPool::worker_main() {
    std::uint64_t seen = 0;
    for (;;) {
        std::unique_lock lk(m_);
        cv_start_.wait(lk, [&] { return stop_ || gen_ != seen; });
        if (stop_) return;
        seen = gen_;
        lk.unlock();
        work();
        lk.lock();
        if (--busy_ == 0) cv_done_.notify_one();
    }
}

}  // namespace netlab::kernel
