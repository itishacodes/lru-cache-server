# LRU Cache Server with Rate Limiter

![CI](https://github.com/itishacodes/lru-cache-server/actions/workflows/ci.yml/badge.svg)

An in-memory key-value cache served over TCP, written in C++17 for Linux, with no third-party libraries.

## Features
- LRU eviction with average O(1) get, put and delete
- Optional expiry per key (`SETEX`)
- Sharded locking for concurrent access
- Token bucket rate limiting per client IP
- Worker threads with non-blocking sockets and `epoll`
- Bounded connections, request lines and reply buffers
- Idle connection timeout
- Clean shutdown on Ctrl+C or SIGTERM
- Unit, integration and sanitizer tests, a load generator, Docker and CI

## Requirements
Linux (or WSL on Windows), g++ 9 or newer, make, Python 3 for integration tests. Docker is optional.

**On macOS:** the server uses Linux `epoll`, so run it in GitHub Codespaces, a Linux virtual machine or Docker.

On Ubuntu or WSL: `sudo apt update && sudo apt install build-essential python3 netcat-openbsd`

## Quick start
    make            # build server and bench_tool
    make test       # unit and integration tests (uses port 6399)
    ./server        # listens on 127.0.0.1:6380

In a second terminal:

    nc 127.0.0.1 6380
    SET name Itisha
    OK
    GET name
    VALUE Itisha

## Commands
Each request is one line. Commands are uppercase.

| Command | Reply |
|---|---|
| `SET key value` | `OK` |
| `SETEX key seconds value` | `OK` (1 to 31536000 seconds) |
| `GET key` | `VALUE v` or `NOT_FOUND` |
| `DEL key` | `OK` or `NOT_FOUND` |
| `STATS` | size, hits, misses, rate_limited, connections |
| `PING` | `PONG` |
| `HELP` | command list |
| `QUIT` | closes the connection |

Keys cannot contain spaces. Values can, but leading spaces are dropped. Lines are limited to 4096 bytes. Errors start with `ERR`.

## Options
| Flag | Default | Meaning |
|---|---|---|
| `--bind` | 127.0.0.1 | IPv4 address to listen on |
| `--port` | 6380 | TCP port |
| `--capacity` | 10000 | maximum number of keys |
| `--shards` | 16 | number of independent locks |
| `--workers` | 4 | event loop threads |
| `--rate` | 1000 | requests per second per IP, 0 disables |
| `--burst` | 2000 | bucket size |
| `--max-clients` | 1000 | connection limit (also check `ulimit -n`) |
| `--idle-timeout` | 300 | seconds before a silent client is disconnected, 0 disables |

## Docker
    docker build -t lru-cache .
    docker run --rm -p 127.0.0.1:6380:6380 lru-cache

## Benchmark
    ./server --rate 0               # terminal 1
    ./bench_tool 6380 16 10000      # terminal 2: port, clients, requests each

Compare `--workers` and `--shards` values, and record the CPU and core count with any results. The load generator shares the machine, so it affects the numbers.

## Architecture
    client -> TCP -> worker (epoll loop) -> rate limiter -> protocol -> sharded LRU cache

| File | Role |
|---|---|
| `src/lru_cache.hpp` | LRU list plus hash map, expiry, sharding |
| `src/rate_limiter.hpp` | token buckets and idle cleanup |
| `src/protocol.hpp` | command parsing |
| `src/server.cpp` | sockets, event loops, options |

## Design decisions
- **List plus hash map:** the map finds an entry and `splice` moves it to the front without copying.
- **Mutex, not reader-writer lock:** `get` also changes the order, so reads are writes.
- **Sharding:** less lock contention, but eviction is LRU per shard. Use `--shards 1` for strict LRU.
- **Token bucket:** allows bursts while capping the average rate. The limiter has one lock, a possible bottleneck.
- **Expiry:** checked on read, with a sweep every 5 seconds. Expired keys may briefly count in `size`.
- **Backpressure:** the server stops reading from a client whose replies are waiting to be sent.

## Testing
    make test    # behaviour
    make asan    # memory errors and undefined behaviour
    make tsan    # data races

## Troubleshooting
- `startup failed: Address already in use`: choose another `--port`.
- `ERR rate_limited` during benchmarks: start with `--rate 0`.
- `make` not found: install the packages under Requirements.

## Limitations
Not intended for production or the public internet: there is no authentication, TLS, persistence or replication, and only IPv4 is supported. Data is lost on restart.

## Possible next steps
Persistence with an append-only log, replication, per-shard rate limiter locks, a timing wheel for expiry.
