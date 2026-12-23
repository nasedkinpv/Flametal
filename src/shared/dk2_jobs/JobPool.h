#pragma once
// One small pool of worker threads for the whole engine (architecture-todo item 4). Work is
// split into items; each item writes only its own results, which the caller merges in index
// order - never in finishing order - so a result cannot depend on the number of workers or on
// timing. The caller works too. No workers in the browser (the page has no threads) or with
// FLAMETAL_THREADS=1: every path then runs on the calling thread alone.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace dk2::jobs {

class Pool {
public:
    explicit Pool(unsigned workers) {
        for (unsigned i = 0; i < workers; ++i) threads_.emplace_back([this] { work(); });
    }
    ~Pool() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

    unsigned workers() const { return unsigned(threads_.size()); }

    // f(begin, end) over [0, n) in chunks of `grain`; returns when every chunk is done.
    // One call at a time (the frame's thread); f must not call forEach itself.
    // The caller does not wait for every worker to wake: a worker counts in when it takes the job,
    // and once the caller has run out of chunks the job is closed - the wait is only for the workers
    // in a chunk then. (Waiting for all to check in made the call as long as the slowest wake: a
    // sleeping thread is sometimes 10-15 ms late, and a 0.2 ms job was now and then a 15 ms tick.)
    void forEach(std::size_t n, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& f) {
        grain = std::max<std::size_t>(grain, 1);
        if (threads_.empty() || n <= grain) {
            if (n != 0) f(0, n);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            job_ = &f;
            count_ = n;
            grain_ = grain;
            next_.store(0, std::memory_order_relaxed);
            ++generation_;
        }
        wake_.notify_all();
        run(f, n, grain);
        std::unique_lock<std::mutex> lock(mutex_);
        job_ = nullptr;  // closed: one waking now has nothing to take
        done_.wait(lock, [this] { return busy_ == 0; });
    }

private:
    void run(const std::function<void(std::size_t, std::size_t)>& f, std::size_t n, std::size_t grain) {
        for (;;) {
            const std::size_t begin = next_.fetch_add(grain, std::memory_order_relaxed);
            if (begin >= n) return;
            f(begin, std::min(n, begin + grain));
        }
    }
    void work() {
        unsigned long seen = 0;
        for (;;) {
            const std::function<void(std::size_t, std::size_t)>* f = nullptr;
            std::size_t n = 0, grain = 1;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return quit_ || generation_ != seen; });
                if (quit_) return;
                seen = generation_;
                f = job_;
                if (f == nullptr) continue;  // woke after the job was done
                n = count_;
                grain = grain_;
                ++busy_;  // in it: the caller waits for this one
            }
            run(*f, n, grain);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (--busy_ == 0) done_.notify_one();
            }
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(std::size_t, std::size_t)>* job_ = nullptr;
    std::size_t count_ = 0, grain_ = 1;
    std::atomic<std::size_t> next_{0};
    unsigned busy_ = 0;  // workers in the job now
    unsigned long generation_ = 0;
    bool quit_ = false;
};

// The engine's pool: one fewer worker than the cores (the caller is the last), at most 7;
// FLAMETAL_THREADS=N for N threads in all (1: none besides the caller).
inline Pool& pool() {
    static Pool p([] {
#ifdef __EMSCRIPTEN__
        return 0u;
#else
        if (const char* e = std::getenv("FLAMETAL_THREADS"); e != nullptr && std::atoi(e) > 0)
            return unsigned(std::atoi(e) - 1);
        const unsigned cores = std::thread::hardware_concurrency();
        return cores > 1 ? std::min(cores - 1, 7u) : 0u;
#endif
    }());
    return p;
}

}  // namespace dk2::jobs
