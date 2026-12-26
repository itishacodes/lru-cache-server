#pragma once
#include <atomic>
#include <charconv>
#include <sstream>
#include <string>
#include "lru_cache.hpp"

struct Stats { std::atomic<long> hits{0}, misses{0}, limited{0}; std::atomic<int> connections{0}; };

// Turns one request line into one reply line.
inline std::string execute(const std::string& line, ShardedCache& cache, Stats& stats) {
    std::istringstream in(line);
    std::string cmd, key, value;
    in >> cmd >> key;
    if (cmd == "PING" && key.empty()) return "PONG\n";
    if (cmd == "HELP" && key.empty())
        return "SET k v | SETEX k seconds v | GET k | DEL k | STATS | PING | HELP | QUIT\n";
    if (cmd == "STATS" && key.empty())
        return "size=" + std::to_string(cache.size()) + " hits=" + std::to_string(stats.hits) +
               " misses=" + std::to_string(stats.misses) + " rate_limited=" + std::to_string(stats.limited) +
               " connections=" + std::to_string(stats.connections) + "\n";
    if (key.empty()) return "ERR unknown command or missing key\n";

    if (cmd == "SET" || cmd == "SETEX") {
        long ttl = 0;
        if (cmd == "SETEX") {
            std::string t;
            in >> t;
            auto r = std::from_chars(t.data(), t.data() + t.size(), ttl);
            if (r.ec != std::errc() || r.ptr != t.data() + t.size() || ttl < 1 || ttl > 31536000)
                return "ERR seconds must be between 1 and 31536000\n";
        }
        std::getline(in >> std::ws, value);  // values may contain spaces
        if (value.empty()) return "ERR missing value\n";
        cache.put(key, value, std::chrono::seconds(ttl));
        return "OK\n";
    }
    if (cmd == "GET") {
        auto v = cache.get(key);
        if (v) { ++stats.hits; return "VALUE " + *v + "\n"; }
        ++stats.misses;
        return "NOT_FOUND\n";
    }
    if (cmd == "DEL") return cache.erase(key) ? "OK\n" : "NOT_FOUND\n";
    return "ERR unknown command\n";
}
