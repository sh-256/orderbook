// Google Benchmark micro-benchmarks of single operations, run against each engine.

#include <benchmark/benchmark.h>

#include <memory>

#include "Engines.h"

using namespace ob;
using namespace ob::bench;

namespace
{

constexpr OrderId kIdSpace = 4'000'000;
const Workload kStorage{ {}, kIdSpace };  // sizes Liquibook's order store

BenchOp Add(OrderType type, OrderId id, Side side, Price price, Quantity quantity)
{
    return BenchOp{ OpKind::Add, type, side, id, price, quantity };
}
BenchOp Cancel(OrderId id) { return BenchOp{ OpKind::Cancel, OrderType::GoodTillCancel, Side::Buy, id, 0, 0 }; }

// Book with `orders` resting orders spread over 200 levels per side around 10,000.
template <typename Engine>
void Populate(Engine& engine, OrderId& nextId, std::int64_t orders)
{
    for (std::int64_t i = 0; i < orders; ++i)
    {
        const bool buy = i % 2 == 0;
        const Price offset = 1 + (i / 2) % 200;
        engine.Apply(Add(OrderType::GoodTillCancel, nextId++, buy ? Side::Buy : Side::Sell,
            buy ? 10'000 - offset : 10'000 + offset, 100));
    }
}

// Fresh engine with `orders` resting orders. When a benchmark runs out of order IDs it
// rebuilds the engine with the timer paused (rare: once every few million iterations).
template <typename Engine>
std::unique_ptr<Engine> Fresh(OrderId& nextId, std::int64_t orders)
{
    auto engine = std::make_unique<Engine>(kStorage);
    nextId = 1;
    Populate(*engine, nextId, orders);
    return engine;
}

// Add a passive order one tick behind the touch, then cancel it.
template <typename Engine>
void BM_AddCancel(benchmark::State& state)
{
    OrderId nextId = 1;
    auto engine = Fresh<Engine>(nextId, state.range(0));
    for (auto _ : state)
    {
        if (nextId >= kIdSpace - 1)
        {
            state.PauseTiming();
            engine = Fresh<Engine>(nextId, state.range(0));
            state.ResumeTiming();
        }
        const OrderId id = nextId++;
        benchmark::DoNotOptimize(engine->Apply(Add(OrderType::GoodTillCancel, id, Side::Buy, 9'998, 100)));
        benchmark::DoNotOptimize(engine->Apply(Cancel(id)));
    }
    state.SetItemsProcessed(state.iterations() * 2);
}

// Rest an ask at the touch, then hit it with an aggressive buy: one full match per iteration.
template <typename Engine>
void BM_Match(benchmark::State& state)
{
    OrderId nextId = 1;
    auto engine = Fresh<Engine>(nextId, state.range(0));
    for (auto _ : state)
    {
        if (nextId >= kIdSpace - 2)
        {
            state.PauseTiming();
            engine = Fresh<Engine>(nextId, state.range(0));
            state.ResumeTiming();
        }
        engine->Apply(Add(OrderType::GoodTillCancel, nextId++, Side::Sell, 10'000, 100));
        benchmark::DoNotOptimize(engine->Apply(Add(OrderType::FillAndKill, nextId++, Side::Buy, 10'000, 100)));
    }
    state.SetItemsProcessed(state.iterations() * 2);
}

// Cancel from the middle of one long queue at a single price.
// Separates O(1) cancel (iterator / intrusive list) from a scan of the queue.
// The queue starts as orders 1..L. Each iteration adds order n at the back and cancels order
// n - L/2. After warm-up the queue is [1 .. L/2] followed by the L/2 newest orders, so it keeps
// length L and the cancelled order always sits halfway down it.
template <typename Engine>
void BM_CancelMidQueue(benchmark::State& state)
{
    const auto queueLength = static_cast<OrderId>(state.range(0));
    std::unique_ptr<Engine> engine;
    OrderId next = 0;
    const auto fresh = [&]
    {
        engine = std::make_unique<Engine>(kStorage);
        for (OrderId id = 1; id <= queueLength; ++id)
            engine->Apply(Add(OrderType::GoodTillCancel, id, Side::Buy, 10'000, 100));
        next = queueLength + 1;
    };
    fresh();
    for (auto _ : state)
    {
        if (next >= kIdSpace - 1)
        {
            state.PauseTiming();
            fresh();
            state.ResumeTiming();
        }
        engine->Apply(Add(OrderType::GoodTillCancel, next, Side::Buy, 10'000, 100));
        engine->Apply(Cancel(next - queueLength / 2));
        ++next;
    }
    state.SetItemsProcessed(state.iterations() * 2);
}

} // namespace

#ifdef ORDERBOOK_WITH_LIQUIBOOK
#define REGISTER(Bench, ...) \
    BENCHMARK_TEMPLATE(Bench, BaselineEngine)->__VA_ARGS__; \
    BENCHMARK_TEMPLATE(Bench, FastEngine)->__VA_ARGS__; \
    BENCHMARK_TEMPLATE(Bench, LiquibookEngine)->__VA_ARGS__
#else
#define REGISTER(Bench, ...) \
    BENCHMARK_TEMPLATE(Bench, BaselineEngine)->__VA_ARGS__; \
    BENCHMARK_TEMPLATE(Bench, FastEngine)->__VA_ARGS__
#endif

REGISTER(BM_AddCancel, Arg(1'000)->Arg(100'000));
REGISTER(BM_Match, Arg(1'000)->Arg(100'000));
REGISTER(BM_CancelMidQueue, Arg(10)->Arg(100)->Arg(1'000));

BENCHMARK_MAIN();
