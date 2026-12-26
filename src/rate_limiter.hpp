#pragma once
#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>

// Token bucket per client: bursts up to `burst`, refills at `rate` tokens per second.
class RateLimiter {
public:
    using Clock = std::chrono::steady_clock;
    RateLimiter(double rate, double burst) : rate_(rate), burst_(burst) {}

    bool allow(const std::string& client, Clock::time_point now = Clock::now()) {
        if (rate_ <= 0) return true;  // disabled
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = buckets_.try_emplace(client, Bucket{burst_, now}).first;
        Bucket& b = it->second;
        double elapsed = seconds(b.last, now);
        if (elapsed > 0) {
            b.tokens = std::min(burst_, b.tokens + elapsed * rate_);
            b.last = now;
        }
        if (b.tokens < 1.0) return false;
        b.tokens -= 1.0;
        return true;
    }

    // A bucket idle long enough to be full again behaves like a new one, so it can be dropped.
    void purgeIdle(Clock::time_point now = Clock::now()) {
        if (rate_ <= 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = buckets_.begin(); it != buckets_.end();) {
            if (seconds(it->second.last, now) >= burst_ / rate_) it = buckets_.erase(it);
            else ++it;
        }
    }

    size_t clients() {
        std::lock_guard<std::mutex> lock(mutex_);
        return buckets_.size();
    }

private:
    struct Bucket { double tokens; Clock::time_point last; };
    static double seconds(Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double>(b - a).count();
    }
    double rate_, burst_;
    std::unordered_map<std::string, Bucket> buckets_;
    std::mutex mutex_;
};
