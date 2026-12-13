This complete end-to-end engineering blueprint covers the architecture, data structures, binary wire protocol, concurrency design, Linux networking, and benchmarking strategy required to take this project from an empty directory to a portfolio-grade system.

---

## 1. End-to-End System Architecture

The engine uses a **Three-Stage Single-Writer Pipeline** designed to eliminate lock contention, prevent kernel context switches on the hot path, and isolate network I/O from order matching.

```text
+-----------------------------------------------------------------------------------+
|                                  LINUX HOST (OS)                                  |
|                                                                                   |
|  [External Clients / Feed Simulator]                                              |
|         |  TCP (Order Entry)               |  UDP (Market Data Feed)              |
|         v                                  v                                      |
|  +----------------------------------------------------+                           |
|  | THREAD 1: Network I/O & Ingress Gateway (Core 1)   |                           |
|  | - epoll_wait() non-blocking event loop             |                           |
|  | - TCP stream framing & checksum/length validation  |                           |
|  | - Zero-copy cast to fixed binary structs           |                           |
|  | - Stamps ingress timestamp (rdtsc / steady_clock)  |                           |
|  +----------------------------------------------------+                           |
|                            |                                                      |
|                            v  SPSC Ring Buffer #1 (Inbound Commands)              |
|                            |  [Power-of-2, alignas(64) head/tail, acquire/release]|
|                            v                                                      |
|  +----------------------------------------------------+                           |
|  | THREAD 2: Matching Engine Core (Core 2 - Pinned)   |                           |
|  | - Busy-polls Inbound SPSC Queue (zero syscalls)    |                           |
|  | - Executes Price-Time Priority (FIFO) matching     |                           |
|  | - Pre-allocated ObjectPool (zero heap allocations) |                           |
|  | - Stamps match-completion timestamp                |                           |
|  +----------------------------------------------------+                           |
|                            |                                                      |
|                            v  SPSC Ring Buffer #2 (Outbound Events)               |
|                            |  [Trades, Acks, Rejects, Top-of-Book Deltas]         |
|                            v                                                      |
|  +----------------------------------------------------+                           |
|  | THREAD 3: Egress Publisher & Logger (Core 3)       |                           |
|  | - Drains Outbound SPSC Queue                       |                           |
|  | - Broadcasts UDP multicast market-data updates     |                           |
|  | - Sends TCP execution reports back to clients      |                           |
|  | - Writes binary/structured audit log to disk       |                           |
|  +----------------------------------------------------+                           |
+-----------------------------------------------------------------------------------+

```

### Key Architectural Guarantees

* **Single-Writer Principle:** Only Thread 2 mutates the `OrderBook` state. Because no other thread reads or writes the book directly, you need zero mutexes, read-write locks, or atomic operations inside matching logic.


* **Zero Hot-Path Allocations:** All `Order` objects, queue slots, and socket read buffers are allocated at startup. No `new`, `delete`, `malloc`, or dynamic `std::vector` resizing occurs while processing orders.


* **Deterministic Recovery / Replay:** Because every state transition in Thread 2 is driven purely by the deterministic sequence of binary messages entering SPSC Ring Buffer #1, replaying a recorded binary log produces the exact same order book state and trade sequence every time.



---

## 2. Repository Structure & Build Configuration

Organize the repository so any reviewer can immediately distinguish core engine logic, concurrency primitives, networking, and verification suites:

```text
lob-matching-engine/
├── CMakeLists.txt                  # Root build configuration (C++17, flags, targets)
├── README.md                       # Architecture diagrams, build steps, benchmark results
├── include/
│   ├── common/
│   │   ├── Types.hpp               # Fixed-point Price, Quantity, OrderId, Timestamp, Side
│   │   └── Constants.hpp           # Cache line size (64), ring buffer sizes, tick sizes
│   ├── core/
│   │   ├── Order.hpp               # Intrusive doubly-linked list node struct
│   │   ├── ObjectPool.hpp          # Pre-allocated flat memory pool with free-list
│   │   ├── PriceLevel.hpp          # FIFO queue of Orders at a single price tick
│   │   └── OrderBook.hpp           # Bid/Ask trees + O(1) OrderId lookup map + matching logic
│   ├── protocol/
│   │   └── Messages.hpp            # Packed binary wire structs (Add, Modify, Cancel, Exec)
│   ├── concurrency/
│   │   └── SPSCQueue.hpp           # Lock-free cache-line-padded circular ring buffer
│   ├── network/
│   │   ├── TcpSession.hpp          # Per-connection circular byte buffer for TCP framing
│   │   ├── EpollServer.hpp         # Non-blocking TCP order-entry & UDP feed receiver
│   │   └── UdpPublisher.hpp        # Multicast/unicast market data broadcaster
│   └── utils/
│       ├── CpuAffinity.hpp         # pthread_setaffinity_np wrapper
│       ├── Clock.hpp               # rdtsc & std::chrono high-res timing utilities
│       └── LatencyTracker.hpp      # Histogram/percentile calculator (p50, p99, p99.9)
├── src/
│   ├── core/
│   │   └── OrderBook.cpp
│   ├── network/
│   │   ├── EpollServer.cpp
│   │   └── UdpPublisher.cpp
│   └── main.cpp                    # Wires threads, pins cores, handles SIGINT shutdown
├── simulator/
│   └── LoadGenerator.cpp           # Standalone executable generating steady & burst traffic
├── benchmarks/
│   └── EngineBenchmark.cpp         # In-process & wire-to-wire latency benchmark harness
└── tests/
    ├── test_order_book.cpp         # Unit tests for matching, sweeps, cancels, modifies
    ├── test_object_pool.cpp        # Memory pool exhaustion and reuse tests
    ├── test_spsc_queue.cpp         # Multi-threaded stress test for lock-free correctness
    └── test_protocol.cpp           # Framing, partial reads, and binary serialization tests

```

### Root `CMakeLists.txt` Design

* Set `CMAKE_CXX_STANDARD 17` and `CMAKE_CXX_STANDARD_REQUIRED ON`.
* Define build profiles:
* **Release:** `-O3 -march=native -DNDEBUG` (used for benchmarking and profiling).


* **Debug / Sanitizers:** `-O1 -g -Wall -Wextra -Wpedantic -fsanitize=address,undefined` (and a separate `TSAN` option using `-fsanitize=thread` since ASan and TSan cannot run simultaneously).




* Pull **GoogleTest** automatically via `FetchContent` so cloning and running `ctest` works out of the box on any Linux machine.



---

## 3. Detailed Component Specifications

### A. Core Domain Types (`include/common/Types.hpp`)

* `OrderId`: `uint64_t`
* `Price`: `int64_t` (fixed-point integer scaled by $10^4$, e.g., `$125.50` = `1255000`, avoiding IEEE-754 floating-point rounding bugs).


* `Quantity`: `uint32_t`
* `Timestamp`: `uint64_t` (nanoseconds or TSC ticks)
* `Side`: `enum class Side : uint8_t { Buy = 0, Sell = 1 };`
* `OrderType`: `enum class OrderType : uint8_t { Limit = 0, Market = 1 };`

### B. Data Structures & Algorithmic Complexity (`include/core/`)

To guarantee predictable $O(1)$ cancellations and modifications without searching linked lists:

1. **Intrusive `Order` Node:** Each `Order` struct contains `Order* prev` and `Order* next` pointers directly inside the struct, plus a pointer to its parent `PriceLevel*`. This eliminates separate list-node heap allocations (`std::list` allocates a node wrapper per insert).
2. **`ObjectPool<Order>`:** Allocates a single contiguous `std::vector<Order>` (e.g., 1,000,000 slots) at startup. Unused slots are chained together via an intrusive `next` free-list index/pointer. `allocate()` and `deallocate()` run in $O(1)$ time with zero syscalls.


3. **Sorted Book Sides:**
* **Bids:** `std::map<Price, PriceLevel, std::greater<Price>>` (highest bid at `begin()`).


* **Asks:** `std::map<Price, PriceLevel, std::less<Price>>` (lowest ask at `begin()`).


* *(Phase 4 Optimization Step)*: Cache `best_bid_` and `best_ask_` pointers directly on the `OrderBook` so top-of-book checks avoid tree traversal, and optionally benchmark a flat tick-indexed array against `std::map`.




4. **Order Lookup Table:** `std::unordered_map<OrderId, Order*>` pre-reserved with `.reserve(MAX_ORDERS)` at startup so rehashing never triggers mid-session.



### C. Binary Wire Protocol (`include/protocol/Messages.hpp`)

Use `#pragma pack(push, 1)` with explicit field ordering (largest types first) to avoid unaligned memory access penalties. Every message starts with a fixed 4-byte header:

```cpp
#pragma pack(push, 1)
struct MsgHeader {
    uint16_t length;   // Total message size in bytes (including header)
    uint8_t  type;     // 1=Add, 2=Cancel, 3=Modify, 4=ExecReport, 5=BookUpdate
    uint8_t  version;  // Protocol version (1)
};

struct AddOrderMsg {
    MsgHeader header;
    uint64_t  order_id;
    int64_t   price;
    uint32_t  quantity;
    uint8_t   side;       // 0 = Buy, 1 = Sell
    uint8_t   order_type; // 0 = Limit, 1 = Market
    uint64_t  client_ts;  // For end-to-end latency measurement
};

struct CancelOrderMsg {
    MsgHeader header;
    uint64_t  order_id;
    uint64_t  client_ts;
};

struct ModifyOrderMsg {
    MsgHeader header;
    uint64_t  order_id;
    int64_t   new_price;
    uint32_t  new_quantity;
    uint64_t  client_ts;
};

struct ExecutionReportMsg {
    MsgHeader header;
    uint64_t  maker_order_id;
    uint64_t  taker_order_id;
    int64_t   exec_price;
    uint32_t  exec_qty;
    uint64_t  engine_in_ts;
    uint64_t  engine_out_ts;
};
#pragma pack(pop)

```

### D. Lock-Free SPSC Ring Buffer (`include/concurrency/SPSCQueue.hpp`)

* **Capacity:** Must be a power of two ($2^N$, e.g., `65536` slots) so index wrapping uses bitwise `index & (Capacity - 1)` instead of expensive integer division (`%`).


* **Cache-Line Isolation:** Pad `head_` (written only by producer) and `tail_` (written only by consumer) with `alignas(64)` so they sit on separate L1 cache lines, eliminating false sharing.


* **Memory Ordering:**
* Producer writes payload into `buffer_[head & mask]`, then commits with `head_.store(next_head, std::memory_order_release)`.


* Consumer reads `head_.load(std::memory_order_acquire)`, reads `buffer_[tail & mask]`, then commits with `tail_.store(next_tail, std::memory_order_release)`.


* Each thread loads its *own* index using `std::memory_order_relaxed` since no other thread writes to it.





---

## 4. Phased Implementation Plan & Checklists

### Phase 1: Single-Threaded Core Limit Order Book (Days 1–5)

1. Initialize the CMake project structure and configure GoogleTest via `FetchContent`.


2. Implement `Order`, `PriceLevel`, and `OrderBook` using `std::map` + intrusive doubly-linked lists + `std::unordered_map`.


3. Implement matching rules:
* **Aggressive Limit / Market Order:** Walk opposite side from best price (`begin()`). Match FIFO within each `PriceLevel`. Remove empty `PriceLevel` entries immediately. If a Limit order has remaining quantity and cannot cross the spread anymore, rest it on its own side; if a Market order has remaining quantity when the opposite book empties, cancel the remainder.
* **Cancel:** $O(1)$ lookup in `unordered_map`, unlink from `PriceLevel` doubly-linked list, decrement level volume, erase price level if empty, remove from map.
* **Modify (Cancel/Replace):** If `new_price == old_price` and `new_quantity <= old_quantity`, update quantity in-place (preserves FIFO priority). Otherwise, unlink and re-insert at the tail of the target `PriceLevel` (resets FIFO priority).




4. **Phase 1 Exit Criteria:** All unit tests pass (exact fill, partial fill, multi-level sweep, crossed book prevention, empty book market order, modify priority retention vs. reset, duplicate/missing OrderId handling).



### Phase 2: Object Pool & Binary Replay Engine (Days 6–9)

1. Build `ObjectPool<Order>` with a fixed capacity and intrusive free-list; integrate it into `OrderBook` so zero heap allocations occur after initialization.


2. Implement packed binary structs in `Messages.hpp` with `static_assert(sizeof(...))` checks to verify compiler packing.


3. Build a binary file reader/writer and generate a deterministic test tape of **1,000,000 mixed orders** (Adds, Modifies, Cancels, Sweeps).


4. **Phase 2 Exit Criteria:** Replay the 1M-message binary file twice and verify identical final book snapshots (top 10 bid/ask levels and total traded volume).



### Phase 3: Lock-Free SPSC Queue & Linux `epoll` Networking (Days 10–15)

1. Implement `SPSCQueue<T, Capacity>` and run a dedicated multi-threaded GoogleTest stress test passing 50 million sequential integers between two pinned threads, verifying zero lost, duplicated, or reordered items.


2. Implement `TcpSession` with a per-connection fixed ring buffer to handle TCP stream framing (partial headers, split payloads, and multiple coalesced messages in a single `recv()` call).


3. Implement `EpollServer` using `epoll_create1(0)` and `O_NONBLOCK` sockets (`TCP_NODELAY` enabled to disable Nagle's algorithm) for order entry, plus a non-blocking UDP socket for market-data feed ingestion.


4. Wire Thread 1 (`EpollServer`), Thread 2 (`OrderBook`), and Thread 3 (`UdpPublisher` + Audit Logger) via two `SPSCQueue` instances, pinning each thread to a distinct physical core via `pthread_setaffinity_np`.


5. **Phase 3 Exit Criteria:** Run cleanly under `-fsanitize=address` and `-fsanitize=thread` with zero warnings or race detections.



### Phase 4: Simulator, Benchmarking & Linux Profiling (Days 16–21)

1. Build the standalone `LoadGenerator` executable capable of:
* **Steady-state mode:** Configurable constant rate (e.g., 100,000 msgs/sec) using token-bucket pacing.


* **Micro-burst mode:** Firing 50,000 back-to-back orders in <10ms followed by idle gaps to stress ring-buffer depth and cache behavior.




2. Instrument `LatencyTracker` using `std::chrono::steady_clock` (and optionally `__rdtsc()` calibrated against monotonic clock) to measure:
* **Internal Engine Latency:** Queue pop $\rightarrow$ Match complete $\rightarrow$ Outbound queue push.
* **Wire-to-Wire Latency:** `recv()` return $\rightarrow$ Execution report `send()`.




3. Collect and document **p50, p90, p99, p99.9, and max latency** alongside sustained throughput (orders/sec).


4. Profile with Linux `perf`:
* `perf stat -e cache-references,cache-misses,branches,branch-misses,context-switches ./engine`


* Verify near-zero voluntary/involuntary context switches on the pinned matching engine core.



---

## 5. Verification & Portfolio Documentation Checklist

Before presenting the repository in interviews, ensure your `README.md` includes:

* **Architecture & Threading Diagram:** Explaining the single-writer pattern and cache-line padding.


* **Benchmark Table:** Comparing steady load vs. burst load across p50, p99, and p99.9 latencies, specifying your CPU model, Linux kernel version, and compiler flags.


* **Before/After Optimization Proof:** A brief section showing a measurable improvement you achieved (e.g., tail-latency drop after replacing `std::list` with an intrusive list + `ObjectPool`, or disabling Nagle's algorithm with `TCP_NODELAY`).