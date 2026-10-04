/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright (c) 2026 the magpie-image-viewer authors */
/* A small persistent worker pool for fork-join loops (moved from sharplib's par.h). run(n, fn) calls fn(task, worker)
 * for task 0 .. n - 1 on the calling thread and the pool's workers; worker is 0 for the caller and 1 .. threads - 1
 * for the others, so a task can use a per-worker scratch buffer. Tasks are handed out dynamically, so which worker
 * runs a task is not fixed: a task must write only its own output and must not depend on the worker. An exception
 * thrown by a task is rethrown by run() after every task has finished. std::thread only, no OpenMP.
 *
 * Design. resolve_threads(threads, cap): threads <= 0 gives min(hardware_concurrency, cap), otherwise min(threads,
 * cap), never below 1; cap <= 0 means no cap beyond 64. parallel_for(threads, ntasks, fn): workers used =
 * resolve_threads(threads, 0). If that is 1, or ntasks <= 1, or the call comes from a pool worker (nested), every task
 * runs on the caller. Otherwise it tries to take the shared pool (try_lock on a run mutex); if the shared pool is busy
 * with another caller's job it falls back to a temporary Pool of the same size, so two concurrent callers never wait
 * for each other and never deadlock. The shared pool has min(hardware_concurrency, 64) threads, is created on first
 * use and kept for the life of the process. A run with max_workers = n lets only workers 0 .. n - 1 take tasks, so
 * per-worker scratch sized n stays valid and results do not depend on the machine's core count. Nested parallelism is
 * not a goal: parallel_for marks the calling thread as a worker for the duration of the run (in_worker(), restored
 * on exit, also when a task throws), so a nested call from a task on any worker, the caller included, runs serially
 * on that thread with worker 0. */
#pragma once
#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace ic {

namespace detail {
inline bool &in_worker()
{
    thread_local bool w = false;
    return w;
}
inline int hardware_threads()
{
    const unsigned h = std::thread::hardware_concurrency();
    return h == 0 ? 1 : (h > 64 ? 64 : (int)h);
}
} // namespace detail

class Pool {
  public:
    explicit Pool(int threads) : n_(threads < 1 ? 1 : threads)
    {
        try {
            for (int i = 1; i < n_; i++) workers_.emplace_back(&Pool::loop, this, i);
        } catch (...) { // no more threads available: carry on with those that started
        }
        n_ = (int)workers_.size() + 1;
    }
    Pool(const Pool &) = delete;
    Pool &operator=(const Pool &) = delete;
    ~Pool()
    {
        {
            std::lock_guard<std::mutex> lk(m_);
            quit_ = true;
        }
        cv_.notify_all();
        for (std::thread &t : workers_) t.join();
    }

    int threads() const { return n_; }

    void run(int ntasks, const std::function<void(int, int)> &fn) { run(ntasks, fn, n_); }
    void run(int ntasks, const std::function<void(int, int)> &fn, int max_workers)
    {
        if (ntasks <= 0) return;
        const int lim = max_workers < 1 ? 1 : (max_workers > n_ ? n_ : max_workers);
        if (lim == 1 || ntasks == 1) {
            for (int i = 0; i < ntasks; i++) fn(i, 0);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(m_);
            fn_ = &fn;
            total_ = ntasks;
            limit_ = lim;
            next_.store(0);
            active_ = n_ - 1;
            err_ = nullptr;
            gen_++;
        }
        cv_.notify_all();
        work(0);
        std::unique_lock<std::mutex> lk(m_);
        done_.wait(lk, [&] { return active_ == 0; });
        fn_ = nullptr;
        if (err_) std::rethrow_exception(err_);
    }

  private:
    void work(int worker)
    {
        if (worker >= limit_) return; // this run uses fewer workers
        for (;;) {
            const int t = next_.fetch_add(1);
            if (t >= total_) break;
            try {
                (*fn_)(t, worker);
            } catch (...) {
                std::lock_guard<std::mutex> lk(m_);
                if (!err_) err_ = std::current_exception();
                next_.store(total_); // stop handing out tasks
            }
        }
    }
    void loop(int worker)
    {
        unsigned seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [&] { return quit_ || gen_ != seen; });
                if (quit_) return;
                seen = gen_;
            }
            detail::in_worker() = true;
            work(worker);
            {
                std::lock_guard<std::mutex> lk(m_);
                active_--;
            }
            done_.notify_one();
        }
    }

    int n_;
    int limit_ = 1;
    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_, done_;
    const std::function<void(int, int)> *fn_ = nullptr;
    int total_ = 0, active_ = 0;
    std::atomic<int> next_{0};
    unsigned gen_ = 0;
    bool quit_ = false;
    std::exception_ptr err_;
};

namespace detail {
// Marks the current thread as a pool worker; restores the previous state on exit, also on an exception.
struct WorkerMark {
    bool saved;
    WorkerMark() : saved(in_worker()) { in_worker() = true; }
    ~WorkerMark() { in_worker() = saved; }
    WorkerMark(const WorkerMark &) = delete;
    WorkerMark &operator=(const WorkerMark &) = delete;
};
struct Shared {
    std::mutex busy;
    Pool pool{hardware_threads()};
};
inline Shared &shared()
{
    static Shared s; // created on first use, joined at process exit
    return s;
}
} // namespace detail

inline int resolve_threads(int threads, int cap)
{
    int n = threads <= 0 ? detail::hardware_threads() : threads;
    if (cap > 0 && n > cap) n = cap;
    if (n > 64) n = 64;
    return n < 1 ? 1 : n;
}

// Runs fn(task, worker) for task 0 .. ntasks - 1 with up to resolve_threads(threads, 0) workers (worker < that
// count). Nested calls and threads == 1 run on the caller; the calling thread counts as a worker during the run. A
// second concurrent caller gets a temporary pool.
inline void parallel_for(int threads, int ntasks, const std::function<void(int, int)> &fn)
{
    const int n = resolve_threads(threads, 0);
    if (n == 1 || ntasks <= 1 || detail::in_worker()) {
        for (int i = 0; i < ntasks; i++) fn(i, 0);
        return;
    }
    detail::WorkerMark mark; // nested calls from a task on this thread run serially
    detail::Shared &s = detail::shared();
    std::unique_lock<std::mutex> lk(s.busy, std::try_to_lock);
    if (lk.owns_lock()) {
        s.pool.run(ntasks, fn, n);
        return;
    }
    Pool tmp(n);
    tmp.run(ntasks, fn);
}

} // namespace ic
