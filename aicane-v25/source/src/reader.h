#pragma once
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include "util.h"

// Each device has one owner. A slow/restarting device cannot stall other readers.
template<class Device, class Value>
class Reader {
    std::mutex mutex_;
    std::condition_variable wake_;
    bool done_ = false;
    std::optional<Value> latest_;
    std::thread worker_;
public:
    template<class F>
    Reader(bool enabled, const char* name, double interval, F read) {
        if (!enabled) return;
        worker_ = std::thread([this, name, interval, read] {
            std::unique_ptr<Device> device;
            bool failed = false;
            double next_log = 0;
            for (;;) {
                double delay = interval;
                std::optional<Value> value;
                try {
                    if (!device) device = std::make_unique<Device>();
                    value.emplace(read(*device));
                    if (failed) LOG_INFO("%s communication restored", name);
                    failed = false;
                } catch (const std::exception& e) {
                    device.reset();
                    failed = true;
                    delay = 2;
                    if (monotonic_now() >= next_log) {
                        LOG_WARN("%s: %s (retry in 2s)", name, e.what());
                        next_log = monotonic_now() + 15;
                    }
                }
                std::unique_lock<std::mutex> lock(mutex_);
                latest_ = std::move(value);
                if (wake_.wait_for(lock, std::chrono::duration<double>(delay), [this]{return done_;})) break;
            }
        });
    }
    ~Reader() {
        { std::lock_guard<std::mutex> lock(mutex_); done_ = true; }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    std::optional<Value> take() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::optional<Value> v;
        v.swap(latest_);
        return v;
    }
};
