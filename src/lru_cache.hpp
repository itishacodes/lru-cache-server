#pragma once
#include <chrono>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using Clock = std::chrono::steady_clock;

// One LRU cache: the list keeps usage order, the map finds list nodes in O(1).
class LruCache {
public:
    explicit LruCache(size_t capacity) : capacity_(capacity) {}

    // ttl of zero means the entry never expires.
    void put(const std::string& key, const std::string& value,
             std::chrono::seconds ttl = std::chrono::seconds(0), Clock::time_point now = Clock::now()) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (capacity_ == 0) return;
        auto expires = ttl.count() > 0 ? now + ttl : Clock::time_point::max();
        auto it = index_.find(key);
        if (it != index_.end()) {
            it->second->value = value;
            it->second->expires = expires;
            items_.splice(items_.begin(), items_, it->second);
            return;
        }
        if (items_.size() >= capacity_) {  // evict least recently used
            index_.erase(items_.back().key);
            items_.pop_back();
        }
        items_.push_front({key, value, expires});
        index_[key] = items_.begin();
    }

    std::optional<std::string> get(const std::string& key, Clock::time_point now = Clock::now()) {
        std::lock_guard<std::mutex> lock(mutex_);  // get() reorders the list, so it locks too
        auto it = index_.find(key);
        if (it == index_.end()) return std::nullopt;
        if (it->second->expires <= now) {  // lazy expiry
            items_.erase(it->second);
            index_.erase(it);
            return std::nullopt;
        }
        items_.splice(items_.begin(), items_, it->second);
        return it->second->value;
    }

    bool erase(const std::string& key, Clock::time_point now = Clock::now()) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = index_.find(key);
        if (it == index_.end()) return false;
        bool live = it->second->expires > now;
        items_.erase(it->second);
        index_.erase(it);
        return live;
    }

    void purgeExpired(Clock::time_point now = Clock::now()) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = items_.begin(); it != items_.end();) {
            if (it->expires <= now) {
                index_.erase(it->key);
                it = items_.erase(it);
            } else {
                ++it;
            }
        }
    }

    size_t size() {
        std::lock_guard<std::mutex> lock(mutex_);
        return items_.size();
    }

private:
    struct Entry { std::string key, value; Clock::time_point expires; };
    size_t capacity_;
    std::list<Entry> items_;
    std::unordered_map<std::string, std::list<Entry>::iterator> index_;
    std::mutex mutex_;
};

// Independent caches with separate locks. Eviction is LRU per shard, not global.
class ShardedCache {
public:
    ShardedCache(size_t capacity, size_t shards) {
        if (shards == 0) shards = 1;
        if (capacity > 0 && shards > capacity) shards = capacity;  // no empty shards
        for (size_t i = 0; i < shards; ++i)
            shards_.push_back(std::make_unique<LruCache>(capacity / shards + (i < capacity % shards)));
    }
    void put(const std::string& k, const std::string& v, std::chrono::seconds ttl = std::chrono::seconds(0)) {
        shard(k).put(k, v, ttl);
    }
    std::optional<std::string> get(const std::string& k) { return shard(k).get(k); }
    bool erase(const std::string& k) { return shard(k).erase(k); }
    void purgeExpired() { for (auto& s : shards_) s->purgeExpired(); }
    size_t size() {
        size_t n = 0;
        for (auto& s : shards_) n += s->size();
        return n;
    }

private:
    LruCache& shard(const std::string& k) { return *shards_[std::hash<std::string>{}(k) % shards_.size()]; }
    std::vector<std::unique_ptr<LruCache>> shards_;
};
