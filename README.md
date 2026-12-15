# Orderbook

[![CI](https://github.com/sh-256/orderbook/actions/workflows/ci.yml/badge.svg)](https://github.com/sh-256/orderbook/actions/workflows/ci.yml)

A low-latency limit order book and matching engine in C++20. It is validated by replaying a full
day of real NASDAQ market data and benchmarked against open-source engines.

- **No allocations on the hot path.** Orders live in a pooled, index-linked store, price levels
  are flat arrays, and order IDs are looked up in a hand-written hash map. A test counts every
  heap allocation to prove it.
- **Real-market validation.** A NASDAQ TotalView-ITCH 5.0 parser rebuilds the book for all
  **8,713 symbols** from the full 30 Jan 2019 session (**368 million messages**). The replay has
  **zero** inconsistencies (no unknown order references, no rejected or crossed adds), and every
  book is empty at the close, as it should be.
- **Benchmarked against other engines.** It runs **~50x faster than
  [Liquibook](https://github.com/enewhuis/liquibook)** on the same order flow, with a conformance
  test proving both do exactly the same matching. On real ITCH data the replay is **2.5x faster
  than [CppTrader](https://github.com/chronoxor/CppTrader)'s `MarketManager`** on the same file and machine.
- **Tested hard.** Unit tests, randomised **differential tests** against an executable reference
  model, a zero-allocation test, parser tests at every buffer split, a two-thread lock-free queue
  stress test, and CI with AddressSanitizer, UBSan and ThreadSanitizer.

## Results

All numbers were measured on one machine: AMD Ryzen 5 5600H laptop (6 cores, 16 MB L3), Windows 11,
GCC 16.1 `-O3`, benchmark thread pinned to one core. They are reproducible with the commands in
[Reproducing](#reproducing).

### Synthetic order flow: 10 million operations, ~10k resting orders

Flow shaped like an exchange feed: passive orders clustered near the touch (most of them
cancelled), partial cancels, re-pricing, and aggressive orders. Both engines process the same
pre-generated operations. Throughput is the median of 5 runs. Latency is timed per operation
with the CPU timestamp counter, with the 20 ns timer overhead subtracted.

| Engine | Throughput | p50 | p90 | p99 | p99.9 |
|---|---:|---:|---:|---:|---:|
| **Orderbook** | **25.3M ops/s** | **40 ns** | **70 ns** | **110 ns** | **461 ns** |
| Liquibook | 0.50M ops/s | 331 ns | 6,322 ns | 13,015 ns | 19,257 ns |

Latency by operation, p50 / p99: passive add 30 / 100 ns, cancel 50 / 90 ns, aggressive
(matching) order 50 / 150 ns, cancel-replace 70 / 170 ns, partial cancel 40 / 70 ns.

Orderbook produces 1,648,014 fills. Liquibook produces 0.02% more, because its `replace()`
re-queues an order even when only its size shrinks, so it loses queue priority.

**Why Liquibook is slow here.** It finds an order to cancel by scanning every order at that
price in a `std::multimap`, so a cancel costs O(queue length). With ~500 orders per level its
median cancel takes 3 µs. On **Liquibook's own benchmark** (inserts only, so no cancels) the gap
is smaller: **Orderbook 9.5M vs Liquibook 6.3M inserts/s.**

Google Benchmark micro-benchmarks (`orderbook_micro`). Times are per iteration, and each
iteration is two operations:

| Benchmark (one iteration) | **Orderbook** | Liquibook |
|---|---:|---:|
| Add a passive order + cancel it, 1k-order book | **23.5 ns** | 105 ns |
| Add a passive order + cancel it, 100k-order book | **36.1 ns** | 1,654 ns |
| Rest an order + fully match it, 100k-order book | **36.1 ns** | 112 ns |
| Add at back + cancel mid-queue, queue of 10 | **22.2 ns** | 112 ns |
| Add at back + cancel mid-queue, queue of 100 | **22.1 ns** | 255 ns |
| Add at back + cancel mid-queue, queue of 1,000 | **22.9 ns** | 2,210 ns |

Cancelling is an intrusive-list removal, so its cost does not depend on queue length.
Liquibook's grows linearly.

### Real NASDAQ data: full day of 30 Jan 2019

`itch_replay` streams the 11.2 GB uncompressed ITCH file from disk and rebuilds every symbol's book.

| Mode | Time | Throughput | Per message |
|---|---:|---:|---:|
| Parse only (no book) | 6.9 s | 53.4M msg/s | 18.7 ns |
| **Full replay, batched prefetch** | **54.0 s** | **6.82M msg/s** | **147 ns** |
| Full replay, 2 threads (SPSC pipeline) | 54.3 s | 6.78M msg/s | 148 ns |
| Full replay, one message at a time | 72.6 s | 5.08M msg/s | 197 ns |

368,366,634 messages: 164.7M adds, 158.3M deletes, 27.2M replaces, 12.9M executions and partial
cancels, and 8,805 trading-status changes, across 8,713 symbols. **Every mode ends with the same
depth checksum, zero inconsistencies and an empty book for every symbol.**

**Against CppTrader, on the same file and machine.** CppTrader is an open-source C++ trading
platform with its own ITCH handler. Its `MarketManager` keeps full per-order queues, as this
engine does. It was built with the same compiler and run on the same file:

| Engine | Time | Throughput |
|---|---:|---:|
| **Orderbook, batched prefetch** | **54.0 s** | **6.82M msg/s** |
| Orderbook, one message at a time | 72.6 s | 5.08M msg/s |
| CppTrader `MarketManager` | 135.9 s | 2.71M msg/s |

Both read the same 368,366,634 messages and build 8,713 books. CppTrader's
`market_manager_optimized` variant, which drops per-order queues and keeps only aggregated levels,
crashed with a segfault on this file. It preallocates an order array indexed by order reference
number and sized for 300M references (tuned on the 2017 file), and the crash is most likely the
2019 day exceeding that. Enlarging it was not practical on a 16 GB machine.

**Where the time goes.** Decoding costs 2.9 ns per message from memory, so parsing is not the
bottleneck. Rebuilding the book is memory-latency bound, because 1.5M live orders are spread over
8.7k books and each message lands on cold cache lines.

- **Batched software prefetch** targets that. The replay decodes 16 messages, prefetches each
  one's order-index slot, and only then applies them, so the cache misses overlap instead of being
  paid one after another (`BookBuilder::ApplyBatch`).
- **A two-thread pipeline** (parse | build, over a lock-free SPSC ring buffer) brings nothing
  measurable. Parsing is ~2% of the work, so a second thread mainly adds cross-core traffic.

**Halts.** During a trading halt NASDAQ accepts orders without matching them, so the book can
legitimately cross. On this day EYEN was halted at 06:55 for pending news and was quotation-only
from 07:25 to 07:30, and two incoming orders crossed the book in that window. The engine supports
halts (`SetHalted`): orders rest without matching, and IOC/FOK/market orders are rejected. The
replay switches it on and off from ITCH `H` messages.

### Microstructure: does the visible queue predict the next price move?

From the replayed book, every change of AAPL's and MSFT's top of book during regular hours is
recorded. Each state is then labelled with the direction of the next mid-price change.

![Order book imbalance vs next mid move](docs/imbalance.png)

| Imbalance | AAPL P(up) | MSFT P(up) |
|---|---:|---:|
| -1.0 to -0.8 (ask queue dominates) | 34.8% | 15.3% |
| -0.2 to 0.0 | 49.0% | 48.3% |
| 0.0 to 0.2 | 55.5% | 54.8% |
| 0.8 to 1.0 (bid queue dominates) | 71.0% | 87.8% |

Using one-tick spreads only, the sign of the imbalance predicts the direction of the next mid
move **62.1% of the time for AAPL and 66.0% for MSFT**. When the imbalance is at least 0.6 in
either direction, that rises to **67.1% and 79.3%** (590k AAPL and 971k MSFT top-of-book states).

This is a descriptive, in-sample statistic for a single day. It ignores the spread, fees and
latency, so it is not a trading strategy. It does show the replayed book carries the
well-known queue-imbalance signal. Full table: [docs/imbalance.md](docs/imbalance.md).

## Design

### Matching rules

- **Price-time priority.** Best price first, then first in, first out. Trades execute at the
  resting order's price.
- **Order types.**
  - `GoodTillCancel`: rests until filled or cancelled.
  - `GoodForDay`: like `GoodTillCancel`, but removed by `PruneGoodForDayOrders()`.
  - `FillAndKill` (IOC): matches what it can, then cancels the rest. Rejected if nothing can match.
  - `FillOrKill`: fills completely within its limit, or is rejected without trading.
  - `Market`: matches at any price, then cancels the rest. Rejected if the other side is empty.
- **Modify.** Lowering the quantity at the same price keeps queue priority. Any other change is a
  cancel-replace to the back of the queue. Changing the side is rejected.
- **`ReduceOrder`.** A partial cancel or externally reported execution, keeping priority (ITCH `E`/`C`/`X`).
- **Halts.** See above.
- **Validation.** Quantity ≤ 0, a limit price ≤ 0 or a duplicate ID is rejected with no effect.

### Data layout

| Part | Implementation | Why |
|---|---|---|
| Orders | 32-byte nodes in one pooled `std::vector` with a free list | No per-order heap allocation or reference counting; two orders per cache line |
| Queue at a price | Intrusive doubly linked list of 32-bit indices | O(1) append, O(1) cancel from anywhere in the queue |
| Price levels | One `std::vector` per side, sorted worst → best, **best level at `back()`** | Adding or removing the best level is an O(1) `push_back`/`pop_back` on contiguous memory |
| Finding a level | Linear scan of the last 16 levels, then binary search | Nearly all activity is within a few ticks of the touch |
| ID → order | `OrderIdMap`: open addressing, Fibonacci hashing, backward-shift deletion | One flat array, so a lookup is usually one cache line; no tombstones under constant churn |
| Trades | Reused internal buffer, returned as `std::span` | A call that trades does not allocate either |

Keeping the best level at the back of a contiguous array follows an observation from David Gross's
CppCon 2024 talk *"When Nanoseconds Matter: Ultrafast Trading Systems in C++"*: almost all order
flow is near the top of the book, so the scan from the back usually touches one or two cache lines.

The hash map is sized for the expected number of live orders, so the hot part of it stays in L2.

### Testing

| Test | What it shows |
|---|---|
| `tests/test_orderbook.cpp` | 27 behaviour tests, each run against the engine **and** the reference model |
| `tests/test_differential.cpp` | Random adversarial flow (every order type, colliding IDs, invalid input, halts). Trades, return values, depth and top of book are compared **after every operation** against `ReferenceOrderbook`, a deliberately naive executable model. 40 runs of 20k ops plus a 300k-op run |
| `tests/test_no_alloc.cpp` | Replaces global `operator new` with a counter: 1M random operations make **0 allocations** |
| `tests/test_order_id_map.cpp` | Hash map vs `std::unordered_map` under random insert/erase churn |
| `tests/test_itch.cpp` | Byte-exact ITCH encoder, field decoding, messages split at **every** buffer offset, malformed input, book rebuild, halts, and the same final checksum as the reference model |
| `tests/test_spsc_queue.cpp` | FIFO order, wraparound, and a 10M-item two-thread stress test (run under ThreadSanitizer in CI) |
| `tests/test_liquibook_conformance.cpp` | Liquibook produces the same trades as the reference model, so the benchmark compares equal work |

To check that the differential tests catch real bugs, two were injected on purpose: an
off-by-one in the fill-or-kill liquidity check, and one in the binary-search path. Both were
caught within milliseconds. The second was caught only by the wide-book variant, which exists
to exercise that path.

## Project layout

```
include/orderbook/        engine, types, OrderIdMap, SpscQueue
include/orderbook/itch/   ITCH 5.0 messages, parser, BookBuilder
src/                      engine implementation
apps/                     demo, itch_replay
bench/                    workload generator, engine adapters, compare (throughput + latency), micro (Google Benchmark)
tests/                    GoogleTest suites and the reference model
scripts/                  ITCH download, imbalance study
```

## Reproducing

Requirements: CMake 3.24+, a C++20 compiler (GCC 13+ or Clang 18+), and Ninja. GoogleTest,
Google Benchmark and Liquibook are fetched at configure time.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build                     # all tests
./build/orderbook_compare --ops 10000000   # head-to-head benchmark vs Liquibook
./build/orderbook_micro                    # Google Benchmark micro-benchmarks

# Real data: ~4.8 GB download, 11.2 GB uncompressed
./scripts/fetch_itch.sh
./build/itch_replay data/01302019.NASDAQ_ITCH50 --batch 16
./build/itch_replay data/01302019.NASDAQ_ITCH50 --batch 16 --track AAPL --out data/AAPL_top.csv
python scripts/imbalance_study.py data/AAPL_top.csv data/MSFT_top.csv --out docs/imbalance
```

Sanitizers: `-DORDERBOOK_SANITIZE=address,undefined` (or `thread`).

## Usage

```cpp
#include "orderbook/Orderbook.h"
using namespace ob;

Orderbook book;
book.AddOrder(OrderType::GoodTillCancel, 1, Side::Sell, 101, 10);
for (const Trade& t : book.AddOrder(OrderType::FillAndKill, 2, Side::Buy, 101, 4))
    ; // t.GetBidTrade() / t.GetAskTrade(): order 2 bought 4 @ 101 from order 1

book.ModifyOrder(OrderModify{ 1, Side::Sell, 101, 3 });  // reduce at same price: keeps priority
book.CancelOrder(1);
OrderbookLevelInfos depth = book.GetOrderInfos();       // per-level totals, best first
TopOfBook top = book.GetTopOfBook();
```
