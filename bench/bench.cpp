// Load generator. usage: bench [port] [clients] [requests_per_client]  (90% GET, 10% SET)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
    int port = argc > 1 ? std::atoi(argv[1]) : 6380;
    int n = argc > 2 ? std::atoi(argv[2]) : 16;
    int requests = argc > 3 ? std::atoi(argv[3]) : 10000;
    if (port < 1 || n < 1 || requests < 1) { std::fputs("usage: bench [port] [clients] [requests]\n", stderr); return 2; }
    using Clock = std::chrono::steady_clock;
    std::vector<std::vector<double>> latency(n);
    std::vector<std::thread> threads;
    auto start = Clock::now();
    for (int i = 0; i < n; ++i)
        threads.emplace_back([&, i] {
            int fd = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons(port);
            if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0) { std::perror("connect"); std::exit(1); }
            std::mt19937 rng(i);
            char buf[512];
            for (int j = 0; j < requests; ++j) {
                std::string key = "k" + std::to_string(rng() % 20000);
                std::string msg = rng() % 10 == 0 ? "SET " + key + " value\n" : "GET " + key + "\n";
                auto t0 = Clock::now();
                if (send(fd, msg.data(), msg.size(), MSG_NOSIGNAL) < 0) std::exit(1);
                std::string reply;
                while (reply.find('\n') == std::string::npos) {
                    ssize_t got = recv(fd, buf, sizeof buf, 0);
                    if (got <= 0) std::exit(1);
                    reply.append(buf, got);
                }
                if (reply.rfind("ERR", 0) == 0) { std::fputs("server returned an error; use --rate 0\n", stderr); std::exit(1); }
                latency[i].push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());
            }
            close(fd);
        });
    for (auto& t : threads) t.join();
    double secs = std::chrono::duration<double>(Clock::now() - start).count();
    std::vector<double> all;
    for (auto& v : latency) all.insert(all.end(), v.begin(), v.end());
    std::sort(all.begin(), all.end());
    std::printf("requests=%zu throughput=%.0f/s p50=%.0fus p99=%.0fus\n",
                all.size(), all.size() / secs, all[all.size() / 2], all[all.size() * 99 / 100]);
}
