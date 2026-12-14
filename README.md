# Orderbook

[![CI](https://github.com/icylapras/orderbook/actions/workflows/ci.yml/badge.svg)](https://github.com/icylapras/orderbook/actions/workflows/ci.yml)

A low-latency limit order book and matching engine in C++20, validated by replaying a full
day of real NASDAQ market data and benchmarked against open-source engines.

- **Two engines with identical behaviour.** `Orderbook` (v1) is the textbook design: `std::map` of
  price levels holding a `std::list<shared_ptr<Order>>`. `FastOrderbook` (v2) is the optimised one:
  a pooled, index-linked order store, flat price-level arrays and a hand-written hash map.
  **v2 makes no heap allocations on the hot path**, which a test checks.
- **Real-market validation.** A NASDAQ TotalView-ITCH 5.0 parser rebuilds the book for all
  **8,713 symbols** from the full 30 Jan 2019 session (**368 million messages**). The replay has
  **zero** inconsistencies (no unknown order references, no rejected or crossed adds), and every
  book is empty at the close, as it should be.
- **Measured, not claimed.** In-process head-to-head benchmarks with per-operation latency
  percentiles, against the baseline and against [Liquibook](https://github.com/enewhuis/liquibook),
  with a conformance test proving Liquibook does exactly the same matching. On real ITCH data the
  replay is **2.5x faster than CppTrader's `MarketManager`** on the same file and machine.
- **Tested hard.** Typed unit tests run against all engines, randomised **differential tests**
  against an executable reference model, a zero-allocation test, parser tests at every buffer
  split, a two-thread lock-free queue stress test, and CI with AddressSanitizer, UBSan and ThreadSanitizer.

## Results

All numbers were measured on one machine: AMD Ryzen 5 5600H laptop (6 cores, 16 MB L3), Windows 11,
GCC 16.1 `-O3`, benchmark thread pinned to one core. They are reproducible with the commands in
[Reproducing](#reproducing).

### Synthetic order flow: 10 million operations, ~10k resting orders

Flow shaped like an exchange feed: passive orders clustered near the touch (most of them
cancelled), partial cancels, re-pricing, and aggressive orders. Every engine processes the same
pre-generated operations. Throughput is the median of 5 runs. Latency is timed per operation
with the CPU timestamp counter, with the 20 ns timer overhead subtracted.

| Engine | Throughput | vs baseline | p50 | p90 | p99 | p99.9 |
|---|---:|---:|---:|---:|---:|---:|
| **FastOrderbook (v2)** | **25.3M ops/s** | **3.8x** | **40 ns** | **70 ns** | **110 ns** | **461 ns** |
| Baseline (v1) | 6.75M ops/s | 1.0x | 130 ns | 230 ns | 571 ns | 1,152 ns |
| Liquibook | 0.50M ops/s | 0.07x | 331 ns | 6,322 ns | 13,015 ns | 19,257 ns |

Both of my engines produce exactly the same 1,648,014 fills. Liquibook produces 0.02% more,
because its `replace()` re-queues an order even when only its size shrinks, so it loses queue
priority. Latency by operation for FastOrderbook, p50 / p99: passive add 30 / 100 ns,
cancel 50 / 90 ns, aggressive (matching) order 50 / 150 ns, cancel-replace 70 / 170 ns.
The full table, including the other engines, is in `orderbook_compare`'s output.

**Why Liquibook is slow here.** It finds an order to cancel by scanning every order at that
price in a `std::multimap`, so a cancel costs O(queue length). With ~500 orders per level its
median cancel takes 3 �s. The micro-benchmarks below isolate this. On **Liquibook's own
benchmark** (inserts only, so no cancels), it does better than my baseline but is still
behind v2: **FastOrderbook 9.5M, Liquibook 6.3M, Baseline 3.1M inserts/s.**

Google Benchmark micro-benchmarks (`orderbook_micro`). Times are per iteration, and each
iteration is two operations:

| Benchmark (one iteration) | Baseline | **Fast** | Liquibook |
|---|---:|---:|---:|
| Add a passive order + cancel it, 1k-order book | 139 ns | **23.5 ns** | 105 ns |
| Add a passive order + cancel it, 100k-order book | 160 ns | **36.1 ns** | 1,654 ns |
| Rest an order + fully match it, 100k-order book | 285 ns | **36.1 ns** | 112 ns |
| Add at back + cancel mid-queue, queue of 10 | 133 ns | **22.2 ns** | 112 ns |
| Add at back + cancel mid-queue, queue of 100 | 132 ns | **22.1 ns** | 255 ns |
| Add at back + cancel mid-queue, queue of 1,000 | 133 ns | **22.9 ns** | 2,210 ns |

v2's cancel cost does not depend on queue length (an intrusive list removal), while Liquibook's grows linearly.

### Real NASDAQ data: full day of 30 Jan 2019

`itch_replay` streams the 11.2 GB uncompressed ITCH file from disk and rebuilds every symbol's book.

| Engine / mode | Time | Throughput | Per message |
|---|---:|---:|---:|
| Parse only (no book) | 6.9 s | 53.4M msg/s | 18.7 ns |
| **FastOrderbook, batched prefetch** | **54.0 s** | **6.82M msg/s** | **147 ns** |
| FastOrderbook, 2 threads (SPSC pipeline) | 54.3 s | 6.78M msg/s | 148 ns |
| FastOrderbook, no batching | 72.6 s | 5.08M msg/s | 197 ns |
| Baseline (v1) | 275.9 s | 1.34M msg/s | 749 ns |

368,366,634 messages: 164.7M adds, 158.3M deletes, 27.2M replaces, 12.9M executions and partial
cancels, and 8,805 trading-status changes, across 8,713 symbols. **Every engine and mode ends
with the same depth checksum, zero inconsistencies and an empty book for every symbol.**

**Against CppTrader, on the same file and machine.** [CppTrader](https://github.com/chronoxor/CppTrader)
is an open-source C++ trading platform with its own ITCH handler. Its `MarketManager`, which keeps
full per-order queues like this engine does, was built with the same compiler and run on the same file:

| Engine | Time | Throughput |
|---|---:|---:|
| **FastOrderbook, batched prefetch** | **54.0 s** | **6.82M msg/s** |
| FastOrderbook, no batching | 72.6 s | 5.08M msg/s |
| CppTrader `MarketManager` | 135.9 s | 2.71M msg/s |

Both read the same 368,366,634 messages and build 8,713 books. CppTrader's
`market_manager_optimized` variant, which drops per-order queues and keeps only aggregated levels,
crashed with a segfault on this file. It preallocates an order array indexed by order reference
number and sized for 300M references (tuned on the 2017 file), and the crash is most likely the
2019 day exceeding that. Enlarging it was not practical on a 16 GB machine.

Parsing is not the bottleneck: decoding alone costs 2.9 ns per message from memory. Rebuilding
the book is memory-latency bound, because 1.5M live orders are spread over 8.7k books and each
message lands on cold cache lines. Two changes target that:

1. **Batched software prefetch.** The replay decodes 16 messages, prefetches each one's
   order-index slot, and only then applies them, so the cache misses overlap instead of being
   paid one after another (`BookBuilder::ApplyBatch`). This gave about +30%.
2. **A two-thread pipeline** (parse | build, over a lock-free SPSC ring buffer). This gave
   **no gain** on preloaded data and was *slower* without consumer batching, because parsing is
   ~2% of the work, so a second thread only adds cross-core traffic. It helps only by overlapping
   disk reads. This is reported as measured rather than left out.

**Halts.** The first replay found 2 orders that crossed the book, both in one stock (EYEN)
at 07:27. ITCH trading-status messages showed EYEN was halted at 06:55 for pending news and
was quotation-only from 07:25 to 07:30. During that window NASDAQ accepts orders without
matching them, so the book legitimately crosses. Both engines now support halts (`SetHalted`):
orders rest without matching, and IOC/FOK/market orders are rejected. The replay drives this
from ITCH `H` messages, and the inconsistency count went to zero.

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

### Matching rules (both engines)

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

### FastOrderbook (v2)

| | Baseline v1 | FastOrderbook v2 |
|---|---|---|
| Orders | `shared_ptr<Order>` per order (heap allocation plus atomic reference count) | 32-byte nodes in one pooled `std::vector` with a free list |
| Queue at a price | `std::list` (a heap node per order) | Intrusive doubly linked list of 32-bit indices |
| Price levels | `std::map` (red-black tree, a node per level) | `std::vector` per side sorted worst → best, **best level at `back()`** |
| Find a level | O(log n) pointer chasing | Linear scan of the last 16 levels, then binary search |
| ID → order | `std::unordered_map` (node-based) | `OrderIdMap`: open addressing, Fibonacci hashing, backward-shift deletion |
| Trades | New `std::vector` per call | Reused internal buffer, returned as `std::span` |

Keeping the best level at the back of a contiguous array is based on an observation from
David Gross's CppCon 2024 talk *"When Nanoseconds Matter: Ultrafast Trading Systems in C++"*:
nearly all activity is within a few ticks of the touch, so adding or removing the best level is an O(1)
`push_back`/`pop_back`, and the scan touches one or two cache lines.

One measured lesson: an `OrderIdMap` reserved for 131k orders made the benchmark's ~10k-order book
spread its lookups over 4 MB of slots. Sizing it to the workload so it fits in L2 raised throughput
from 22.6M to 25.0M ops/s and **cut p99 latency from 381 ns to 120 ns**.

### Testing

| Test | What it shows |
|---|---|
| `tests/test_orderbook.cpp` | 27 behaviour tests, each run against Baseline, Fast **and** the reference model |
| `tests/test_differential.cpp` | Random adversarial flow (every order type, colliding IDs, invalid input, halts). Trades, return values, depth and top of book are compared **after every operation** against `ReferenceOrderbook`, a deliberately naive model. 60 runs of 20k ops, plus 1M ops of Fast vs Baseline |
| `tests/test_no_alloc.cpp` | Replaces global `operator new` with a counter: 1M random operations on `FastOrderbook` make **0 allocations** |
| `tests/test_order_id_map.cpp` | Hash map vs `std::unordered_map` under random insert/erase churn |
| `tests/test_itch.cpp` | Byte-exact ITCH encoder, field decoding, messages split at **every** buffer offset, malformed input, book rebuild, halts, engine checksum agreement |
| `tests/test_spsc_queue.cpp` | FIFO order, wraparound, and a 10M-item two-thread stress test (run under ThreadSanitizer in CI) |
| `tests/test_liquibook_conformance.cpp` | Liquibook produces the same trades as the reference model, so the benchmark compares equal work |

To check that the differential tests catch real bugs, two were injected on purpose: an
off-by-one in the fill-or-kill liquidity check, and one in the binary-search path. Both were
caught within milliseconds. The second was caught only by the wide-book variant, which exists
to exercise that path.

## Project layout

```
include/orderbook/        engines, types, OrderIdMap, SpscQueue
include/orderbook/itch/   ITCH 5.0 messages, parser, BookBuilder
src/                      engine implementations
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
./build/orderbook_compare --ops 10000000   # head-to-head benchmark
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
#include "orderbook/FastOrderbook.h"
using namespace ob;

FastOrderbook book;
book.AddOrder(OrderType::GoodTillCancel, 1, Side::Sell, 101, 10);
for (const Trade& t : book.AddOrder(OrderType::FillAndKill, 2, Side::Buy, 101, 4))
    ; // t.GetBidTrade() / t.GetAskTrade(): order 2 bought 4 @ 101 from order 1

book.ModifyOrder(OrderModify{ 1, Side::Sell, 101, 3 });  // reduce at same price: keeps priority
book.CancelOrder(1);
OrderbookLevelInfos depth = book.GetOrderInfos();       // per-level totals, best first
TopOfBook top = book.GetTopOfBook();
```
