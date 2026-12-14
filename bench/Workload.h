#pragma once

#include <cstdint>
#include <random>
#include <vector>

#include "orderbook/FastOrderbook.h"

namespace ob::bench
{

enum class OpKind : std::uint8_t { Add, Cancel, Modify, Reduce };

struct BenchOp
{
    OpKind kind_;
    OrderType type_;
    Side side_;
    OrderId id_;
    Price price_;
    Quantity quantity_;
};

struct Workload
{
    std::vector<BenchOp> ops_;
    OrderId maxId_{ 0 };
};

struct FlowConfig
{
    std::size_t operations_{ 10'000'000 };
    std::size_t targetOrders_{ 10'000 };  // steady-state number of resting orders
    std::uint64_t seed_{ 42 };
};

// Synthetic order flow shaped like an exchange feed: passive limit orders clustered near the
// touch (geometric distance from the best price), most of them cancelled, some partially
// cancelled or re-priced, and a few aggressive orders that take liquidity.
//
// The generator runs every operation through its own FastOrderbook so it only cancels or
// modifies orders that are actually live, the same way a real participant would.
inline Workload GenerateRealisticFlow(const FlowConfig& config)
{
    std::mt19937_64 rng{ config.seed_ };
    const auto uniform = [&](int lo, int hi) { return std::uniform_int_distribution<int>{ lo, hi }(rng); };
    std::geometric_distribution<int> depthOffset{ 0.3 };  // ticks behind the touch, mean ~2.3
    std::uniform_real_distribution<double> unit{ 0.0, 1.0 };

    FastOrderbook sim{ config.targetOrders_ * 4 };
    std::vector<OrderId> candidates;  // superset of live orders; stale entries dropped lazily
    candidates.reserve(config.targetOrders_ * 4);

    Workload workload;
    workload.ops_.reserve(config.operations_);
    OrderId nextId = 1;
    constexpr Price kStartMid = 100'000;

    const auto pickLive = [&]() -> std::optional<OrderId>
    {
        while (!candidates.empty())
        {
            const std::size_t i = static_cast<std::size_t>(uniform(0, static_cast<int>(candidates.size()) - 1));
            const OrderId id = candidates[i];
            if (sim.Contains(id))
                return id;
            candidates[i] = candidates.back();
            candidates.pop_back();
        }
        return std::nullopt;
    };

    const auto apply = [&](const BenchOp& op)
    {
        switch (op.kind_)
        {
        case OpKind::Add: sim.AddOrder(op.type_, op.id_, op.side_, op.price_, op.quantity_); break;
        case OpKind::Cancel: sim.CancelOrder(op.id_); break;
        case OpKind::Modify: sim.ModifyOrder(OrderModify{ op.id_, op.side_, op.price_, op.quantity_ }); break;
        case OpKind::Reduce: sim.ReduceOrder(op.id_, op.quantity_); break;
        }
        workload.ops_.push_back(op);
    };

    while (workload.ops_.size() < config.operations_)
    {
        const TopOfBook top = sim.GetTopOfBook();
        const double r = unit(rng);
        const std::size_t live = sim.Size();

        enum { Passive, Cancel, Reduce, Modify, Aggressive } kind;
        if (r < 0.48) kind = Passive;
        else if (r < 0.84) kind = Cancel;
        else if (r < 0.89) kind = Reduce;
        else if (r < 0.94) kind = Modify;
        else kind = Aggressive;

        // Keep the book near its target size.
        if (kind == Passive && live > config.targetOrders_ * 11 / 10)
            kind = Cancel;
        if (kind != Passive && live < config.targetOrders_ / 2)
            kind = Passive;
        if (kind == Aggressive && (!top.HasBid() || !top.HasAsk()))
            kind = Passive;

        const Side side = uniform(0, 1) ? Side::Buy : Side::Sell;
        switch (kind)
        {
        case Passive:
        {
            const Price bestBid = top.HasBid() ? top.bidPrice_ : (top.HasAsk() ? top.askPrice_ - 1 : kStartMid - 1);
            const Price bestAsk = top.HasAsk() ? top.askPrice_ : bestBid + 1;
            Price price;
            if (bestAsk - bestBid > 1 && unit(rng) < 0.15)
                price = side == Side::Buy ? bestBid + 1 : bestAsk - 1;  // improve the touch
            else
                price = side == Side::Buy ? bestBid - depthOffset(rng) : bestAsk + depthOffset(rng);
            price = std::max<Price>(price, 1);
            const Quantity quantity = 100 * uniform(1, 10);
            const OrderId id = nextId++;
            candidates.push_back(id);
            apply(BenchOp{ OpKind::Add, OrderType::GoodTillCancel, side, id, price, quantity });
            break;
        }
        case Cancel:
            if (const auto id = pickLive())
                apply(BenchOp{ OpKind::Cancel, OrderType::GoodTillCancel, Side::Buy, *id, 0, 0 });
            break;
        case Reduce:
            if (const auto id = pickLive())
            {
                const auto order = *sim.GetOrder(*id);
                if (order.remaining_ > 100)
                    apply(BenchOp{ OpKind::Reduce, order.type_, order.side_, *id, 0, 100 });
            }
            break;
        case Modify:
            if (const auto id = pickLive())
            {
                const auto order = *sim.GetOrder(*id);
                const Price step = uniform(1, 2);
                const Price price = order.side_ == Side::Buy ? order.price_ - step : order.price_ + step;
                if (price > 0)
                    apply(BenchOp{ OpKind::Modify, order.type_, order.side_, *id, price, order.remaining_ });
            }
            break;
        case Aggressive:
        {
            const bool market = unit(rng) < 0.2;
            const Price limit = side == Side::Buy ? top.askPrice_ + uniform(0, 2) : top.bidPrice_ - uniform(0, 2);
            const OrderType type = market ? OrderType::Market : OrderType::FillAndKill;
            apply(BenchOp{ OpKind::Add, type, side, nextId++, market ? 0 : limit, 100 * uniform(1, 20) });
            break;
        }
        }
    }

    workload.maxId_ = nextId;
    return workload;
}

// Liquibook's own throughput test (test/perf/pt_order_book.cpp), reproduced so its published
// "inserts per second" can be compared on equal terms: alternating buys at 1880-1889 and sells
// at 1884-1893, quantity 100-1000, all resting limit orders.
inline Workload GenerateLiquibookInsertTest(std::size_t orders, std::uint64_t seed = 1)
{
    std::mt19937_64 rng{ seed };
    const auto uniform = [&](int lo, int hi) { return std::uniform_int_distribution<int>{ lo, hi }(rng); };
    Workload workload;
    workload.ops_.reserve(orders);
    for (std::size_t i = 0; i < orders; ++i)
    {
        const bool buy = i % 2 == 0;
        const Price price = uniform(0, 9) + (buy ? 1880 : 1884);
        workload.ops_.push_back(BenchOp{ OpKind::Add, OrderType::GoodTillCancel, buy ? Side::Buy : Side::Sell,
            static_cast<OrderId>(i + 1), price, 100 * uniform(1, 10) });
    }
    workload.maxId_ = orders + 1;
    return workload;
}

} // namespace ob::bench
