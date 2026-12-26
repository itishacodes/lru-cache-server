#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <thread>
#include "../src/protocol.hpp"
#include "../src/rate_limiter.hpp"
using std::chrono::seconds;

int main() {
    auto t = Clock::now();
    LruCache c(2);
    c.put("a", "1"); c.put("b", "2");
    assert(c.get("a") == "1");
    c.put("c", "3");  // evicts b
    assert(!c.get("b") && c.get("a") && c.get("c"));
    c.put("a", "9"); assert(c.get("a") == "9" && c.size() == 2);
    assert(c.erase("a") && !c.erase("a"));

    c.put("x", "1", seconds(5), t);
    assert(c.get("x", t + seconds(4)) == "1");
    assert(!c.get("x", t + seconds(5)));
    c.put("y", "1", seconds(1), t);
    c.purgeExpired(t + seconds(2));
    assert(!c.get("y", t));

    RateLimiter r(1, 2);
    assert(r.allow("u", t) && r.allow("u", t) && !r.allow("u", t));
    assert(r.allow("v", t));
    assert(r.allow("u", t + seconds(1)) && !r.allow("u", t + seconds(1)));
    r.purgeIdle(t + seconds(60));
    assert(r.clients() == 0);

    ShardedCache s(100, 8);
    Stats stats;
    assert(execute("SET k hello world", s, stats) == "OK\n");
    assert(execute("GET k", s, stats) == "VALUE hello world\n");
    assert(execute("SETEX k abc v", s, stats).rfind("ERR", 0) == 0);
    assert(execute("SET k", s, stats).rfind("ERR", 0) == 0);
    assert(execute("", s, stats).rfind("ERR", 0) == 0);

    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&s, i] {
            for (int j = 0; j < 5000; ++j) {
                std::string k = std::to_string((i * j) % 300);
                s.put(k, k);
                auto v = s.get(k);
                assert(!v || *v == k);
                if (j % 7 == 0) s.erase(k);
                if (j % 501 == 0) s.purgeExpired();
            }
        });
    for (auto& th : threads) th.join();
    assert(s.size() <= 100);
    std::puts("unit tests passed");
}
