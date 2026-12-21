#pragma once
#include <future>
#include <optional>
#include "util.h"

template <class T>
class Job {
public:
    template <class F>
    bool run_every(double interval, F fn) {
        const double now = monotonic_now();
        // Results must be consumed explicitly; never overwrite a ready result.
        if (result_.valid() || now - started_ < interval) return false;
        started_ = now;
        result_ = std::async(std::launch::async, [fn]() mutable -> std::optional<T> {
            try { return std::optional<T>(std::in_place, fn()); }
            catch (const std::exception& e) { LOG_WARN("background job failed: %s", e.what()); return {}; }
        });
        return true;
    }
    std::optional<T> take() {
        if (!result_.valid() || result_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return {};
        return result_.get();
    }
private:
    std::future<std::optional<T>> result_;
    double started_ = -1e9;
};
