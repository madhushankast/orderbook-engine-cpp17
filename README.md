# Low-Latency Limit Order Book & Matching Engine (C++17)

A deterministic, low-latency Limit Order Book (LOB) and matching engine written in modern **C++17** for Linux. Designed around a **three-stage single-writer pipeline**, intrusive data structures, pre-allocated object pools, cache-line-padded lock-free SPSC ring buffers, and non-blocking `epoll` networking.

> Full architectural blueprint and specifications: [`docs/project.md`](docs/project.md)

---

## Architecture Overview

The engine isolates network I/O, order matching, and market-data publishing onto dedicated pinned CPU cores connected by lock-free Single-Producer Single-Consumer (SPSC) ring buffers:

```text
[External Clients / Load Generator]
       |  TCP (Order Entry) / UDP (Feed)
       v
+-----------------------------------------------------+
| THREAD 1: Network I/O & Ingress Gateway (Core 1)    |
| - Non-blocking epoll_wait() event loop              |
| - Per-connection TCP framing & binary validation    |
| - Ingress timestamping (rdtsc / steady_clock)       |
+-----------------------------------------------------+
                       |
                       v  SPSC Ring Buffer #1 (Inbound Commands)
                       |  [Power-of-2, alignas(64), acquire/release]
                       v
+-----------------------------------------------------+
| THREAD 2: Matching Engine Core (Core 2 - Pinned)    |
| - Busy-polls inbound queue (zero syscalls)          |
| - Price-Time Priority (FIFO) Limit & Market matching|
| - Intrusive doubly-linked lists + ObjectPool<Order> |
+-----------------------------------------------------+
                       |
                       v  SPSC Ring Buffer #2 (Outbound Events)
                       |  [Trades, Acks, Rejects, BBO Updates]
                       v
+-----------------------------------------------------+
| THREAD 3: Egress Publisher & Logger (Core 3)        |
| - UDP multicast market-data publisher               |
| - Deterministic binary audit log writer             |
+-----------------------------------------------------+
```

### Key Design Guarantees
* **Single-Writer Principle:** Only the matching engine thread mutates `OrderBook` state — zero mutexes, read-write locks, or atomics on the matching hot path.
* **Cache-Friendly Intrusive Nodes:** `Order` fits in a single 64-byte L1 cache line (`static_assert(sizeof(Order) == 64)`) and embeds `prev`/`next` intrusive pointers plus a parent `PriceLevel*`, eliminating `std::list` node allocations.
* **Fixed-Point Pricing:** Prices are represented as `int64_t` scaled by `10^4` (e.g., `$125.50` = `1255000`) to avoid IEEE-754 floating-point rounding errors.
* **Deterministic Replay:** Every state transition is driven solely by ordered binary messages entering the engine, making full book state reproducible from recorded tapes.

---

## Algorithmic Complexity

| Operation | Complexity | Notes |
| :--- | :--- | :--- |
| **Add (Passive Limit)** | $O(\log P)$ | Insert into price level map + $O(1)$ intrusive tail append & hash index insert |
| **Match (FIFO Fill)** | $O(1)$ per resting fill | Direct head unlink from opposite best `PriceLevel` |
| **Cancel** | $O(1)$ lookup & unlink | Hash map lookup + intrusive list unlink ($O(\log P)$ only when pruning an empty price level) |
| **Modify (Qty Down, Same Price)** | $O(1)$ | In-place quantity reduction preserving FIFO queue priority |
| **Modify (Qty Up / Price Change)** | $O(1)$ – $O(\log P)$ | Resets FIFO priority; matches aggressively if new price crosses the spread |

*(Where $P$ is the number of active price levels; Phase 4 benchmarks a flat tick-indexed book against `std::map`.)*

---

## Repository Structure

```text
orderbook-engine-cpp17/
├── CMakeLists.txt          # C++17 build profiles (Release, Debug, ASan/UBSan, TSan) + GoogleTest
├── docs/
│   └── project.md          # Full engineering blueprint & phase checklists
├── include/
│   ├── common/             # Fixed-point Types, Constants, Trade/Snapshot structs
│   ├── core/               # Order, PriceLevel, ObjectPool, OrderBook
│   ├── protocol/           # Packed binary wire messages (Phase 2)
│   ├── concurrency/        # Lock-free cache-line-padded SPSCQueue (Phase 3)
│   ├── network/            # TcpSession, EpollServer, UdpPublisher (Phase 3)
│   └── utils/              # CpuAffinity, Clock, LatencyTracker (Phase 3–4)
├── src/                    # Engine & networking implementations
├── simulator/              # Steady-state & micro-burst LoadGenerator (Phase 4)
├── benchmarks/             # In-process & wire-to-wire latency harness (Phase 4)
└── tests/                  # GoogleTest unit & concurrency stress suites
```

---

## Building & Running Tests

### Prerequisites
* Linux (x86_64)
* `g++` (C++17) or `clang++`
* `cmake` (>= 3.16)
* GoogleTest (auto-detected via `find_package(GTest)` or fetched via `FetchContent`)

### Release Build (Benchmarking)
```bash
cmake -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
ctest --test-dir build-release --output-on-failure
```

### Debug + ASan / UBSan Build
```bash
cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug -DLOB_ENABLE_ASAN=ON
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure
```

### ThreadSanitizer (TSan) Build
```bash
cmake -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DLOB_ENABLE_TSAN=ON
cmake --build build-tsan -j
ctest --test-dir build-tsan --output-on-failure
```

---

## Implementation Roadmap

- [x] **Phase 1 — Core Limit Order Book:** Intrusive `Order`/`PriceLevel`, FIFO price-time matching, cancel, priority-preserving/resetting modify, and GoogleTest unit suite (`feat/phase-1-core-order-book`).
- [ ] **Phase 2 — Object Pool & Binary Replay Engine:** Fixed-capacity `ObjectPool<Order>`, packed wire structs (`Messages.hpp`), and 1M-order deterministic replay verification.
- [ ] **Phase 3 — Lock-Free SPSC Queue & Linux `epoll` Networking:** Cache-line-padded `SPSCQueue`, `TcpSession` stream framing, `EpollServer`, `UdpPublisher`, CPU core pinning, and TSan verification.
- [ ] **Phase 4 — Load Generator, Benchmarks & Linux `perf` Profiling:** Steady/micro-burst traffic simulator, p50/p99/p99.9 latency histograms, `perf stat` counters, and before/after optimization analysis.

---

## Benchmarks & Profiling

> *To be populated in Phase 4 with reproducible hardware specs, compiler flags, steady vs. micro-burst latency percentiles (p50 / p90 / p99 / p99.9 / max), `perf stat` hardware counters, and before/after optimization comparisons.*
