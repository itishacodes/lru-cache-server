// Event-driven TCP server: each worker thread runs its own epoll loop.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <unordered_map>
#include <vector>

#include "protocol.hpp"
#include "rate_limiter.hpp"

static constexpr size_t kMaxLine = 4096;
static constexpr size_t kMaxPending = 8 * 1024 * 1024;  // drop clients that do not read replies
static std::atomic<bool> stopping{false};  // read by all workers, set by the signal handler
static_assert(std::atomic<bool>::is_always_lock_free);
static void onSignal(int) { stopping = true; }

struct Config {
    std::string bind = "127.0.0.1";
    long port = 6380, capacity = 10000, shards = 16, workers = 4, rate = 1000, burst = 2000, maxClients = 1000, idleTimeout = 300;
};
struct Connection { std::string ip, in, out; bool closing = false; Clock::time_point active = Clock::now(); };

static const char* kUsage =
    "usage: server [--bind IP] [--port N] [--capacity N] [--shards N] [--workers N]\n"
    "              [--rate N] [--burst N] [--max-clients N] [--idle-timeout SECONDS]\n"
    "--rate 0 disables rate limiting. --idle-timeout 0 disables the timeout.\n";

static bool parse(int argc, char** argv, Config& c) {
    std::map<std::string, std::pair<long*, std::pair<long, long>>> numbers = {
        {"--port", {&c.port, {1, 65535}}},          {"--capacity", {&c.capacity, {1, 10000000}}},
        {"--shards", {&c.shards, {1, 1024}}},       {"--workers", {&c.workers, {1, 64}}},
        {"--rate", {&c.rate, {0, 1000000000}}},     {"--burst", {&c.burst, {1, 1000000000}}},
        {"--max-clients", {&c.maxClients, {1, 100000}}},
        {"--idle-timeout", {&c.idleTimeout, {0, 86400}}}};
    for (int i = 1; i < argc; i += 2) {
        std::string flag = argv[i];
        if (i + 1 >= argc) return false;
        std::string value = argv[i + 1];
        if (flag == "--bind") { c.bind = value; continue; }
        auto it = numbers.find(flag);
        if (it == numbers.end()) return false;
        long n = 0;
        auto r = std::from_chars(value.data(), value.data() + value.size(), n);
        if (r.ec != std::errc() || r.ptr != value.data() + value.size()) return false;
        if (n < it->second.second.first || n > it->second.second.second) return false;
        *it->second.first = n;
    }
    return true;
}

static void worker(int id, int listener, const Config& cfg, ShardedCache& cache, RateLimiter& limiter,
                   Stats& stats) {
    int ep = epoll_create1(0);
    if (ep < 0) { std::perror("epoll"); stopping = true; return; }
    epoll_event ev{};
    ev.events = EPOLLIN | EPOLLEXCLUSIVE;  // wake one worker per new connection
    ev.data.fd = listener;
    if (epoll_ctl(ep, EPOLL_CTL_ADD, listener, &ev) < 0) { std::perror("epoll_ctl"); stopping = true; }

    std::unordered_map<int, Connection> conns;
    auto drop = [&](int fd) { close(fd); conns.erase(fd); --stats.connections; };
    auto flush = [&](int fd, Connection& c) {
        while (!c.out.empty()) {
            ssize_t n = send(fd, c.out.data(), c.out.size(), MSG_NOSIGNAL);
            if (n > 0) { c.out.erase(0, n); c.active = Clock::now(); continue; }
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return drop(fd);
        }
        if (c.out.empty() && c.closing) return drop(fd);
        epoll_event e{};
        e.events = c.out.empty() ? EPOLLIN : EPOLLOUT;  // backpressure: stop reading while blocked
        e.data.fd = fd;
        epoll_ctl(ep, EPOLL_CTL_MOD, fd, &e);
    };

    auto lastPurge = Clock::now();
    epoll_event events[64];
    while (!stopping) {
        int count = epoll_wait(ep, events, 64, 200);
        for (int i = 0; i < count; ++i) {
            int fd = events[i].data.fd;
            if (fd == listener) {
                sockaddr_in peer{};
                socklen_t len = sizeof peer;
                int client = accept4(listener, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK);
                if (client < 0) {
                    if (errno == EMFILE || errno == ENFILE) usleep(10000);
                    continue;
                }
                if (++stats.connections > cfg.maxClients) {
                    send(client, "ERR server_busy\n", 16, MSG_NOSIGNAL);
                    close(client);
                    --stats.connections;
                    continue;
                }
                char ip[INET_ADDRSTRLEN] = {};
                inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
                epoll_event e{};
                e.events = EPOLLIN;
                e.data.fd = client;
                if (epoll_ctl(ep, EPOLL_CTL_ADD, client, &e) < 0) { close(client); --stats.connections; continue; }
                conns[client].ip = ip;
                continue;
            }
            auto it = conns.find(fd);
            if (it == conns.end()) continue;
            Connection& c = it->second;
            if (events[i].events & EPOLLERR) { drop(fd); continue; }
            if (events[i].events & EPOLLOUT) { flush(fd, c); continue; }

            char chunk[4096];
            ssize_t n = recv(fd, chunk, sizeof chunk, 0);
            if (n < 0) {
                if (errno != EAGAIN && errno != EINTR) drop(fd);
                continue;
            }
            if (n == 0) { c.closing = true; flush(fd, c); continue; }
            c.active = Clock::now();
            c.in.append(chunk, n);  // TCP is a stream: a read may hold part of a line or many
            size_t end, start = 0;
            while (!c.closing && (end = c.in.find('\n', start)) != std::string::npos) {
                std::string line = c.in.substr(start, end - start);
                start = end + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.size() > kMaxLine) { c.out += "ERR line too long\n"; c.closing = true; }
                else if (line == "QUIT") c.closing = true;
                else if (!limiter.allow(c.ip)) { ++stats.limited; c.out += "ERR rate_limited\n"; }
                else c.out += execute(line, cache, stats);
                if (c.out.size() > kMaxPending) c.closing = true;
            }
            c.in.erase(0, start);
            if (!c.closing && c.in.size() > kMaxLine) { c.out += "ERR line too long\n"; c.closing = true; }
            flush(fd, c);
        }
        if (cfg.idleTimeout > 0) {  // free slots held by silent or stuck clients
            auto cutoff = Clock::now() - std::chrono::seconds(cfg.idleTimeout);
            std::vector<int> idle;
            for (auto& entry : conns)
                if (entry.second.active < cutoff) idle.push_back(entry.first);
            for (int fd : idle) drop(fd);
        }
        if (id == 0 && Clock::now() - lastPurge > std::chrono::seconds(5)) {
            cache.purgeExpired();
            limiter.purgeIdle();
            lastPurge = Clock::now();
        }
    }
    for (auto& entry : conns) close(entry.first);
    close(ep);
}

int main(int argc, char** argv) {
    Config cfg;
    if (!parse(argc, argv, cfg)) { std::fputs(kUsage, stderr); return 2; }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg.port);
    if (inet_pton(AF_INET, cfg.bind.c_str(), &addr.sin_addr) != 1) { std::fputs(kUsage, stderr); return 2; }
    int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0 ||
        listen(listener, 512) < 0) {
        std::perror("startup failed");
        return 1;
    }
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    ShardedCache cache(cfg.capacity, cfg.shards);
    RateLimiter limiter(cfg.rate, cfg.burst);
    Stats stats;
    std::printf("listening on %s:%ld with %ld workers\n", cfg.bind.c_str(), cfg.port, cfg.workers);
    std::fflush(stdout);
    std::vector<std::thread> pool;
    for (int i = 0; i < cfg.workers; ++i)
        pool.emplace_back(worker, i, listener, std::cref(cfg), std::ref(cache), std::ref(limiter), std::ref(stats));
    for (auto& t : pool) t.join();
    close(listener);
    std::puts("shut down cleanly");
}
