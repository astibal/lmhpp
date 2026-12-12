#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace demo {
// One fixed worker, one accepted job, no growing queue. Jobs must not throw.
class Worker {
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::function<void()> job_;
    bool busy_ = false;
    bool stopping_ = false;
    std::thread thread_{[this] { run(); }};

    // Execute outside the lock so HTTP callbacks can promptly reject more work.
    void run() {

        std::unique_lock<std::mutex> lock(mutex_);

        while(true) {
            wake_.wait(lock, [&] { return stopping_ || job_; });

            if(!job_) return;

            auto job = std::exchange(job_, {});
            lock.unlock();
            job();
            lock.lock();
            busy_ = false;
        }
    }

public:
    ~Worker() { drain(); }

    // Reject overload or shutdown immediately; the caller must resume its connection.
    bool submit(std::function<void()> job) {

        std::lock_guard<std::mutex> lock(mutex_);

        if(stopping_ || busy_ || !job) return false;

        job_ = std::move(job);
        busy_ = true;
        wake_.notify_one();
        return true;
    }

    // Call from the owning thread: reject new jobs, finish the accepted job, then join.
    void drain() {

        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }

        wake_.notify_one();

        if(thread_.joinable()) thread_.join();
    }
};
}
