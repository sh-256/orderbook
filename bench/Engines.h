#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "Workload.h"
#include "orderbook/FastOrderbook.h"
#include "orderbook/Orderbook.h"

#ifdef ORDERBOOK_WITH_LIQUIBOOK
#include <book/order.h>
#include <book/order_book.h>
#endif

namespace ob::bench
{

// Each engine applies a BenchOp and returns the number of fills it produced, so the
// optimiser cannot discard the work and runs can be checked against each other.

struct BaselineEngine
{
    static constexpr std::string_view kName = "Baseline (v1: std::map + std::list<shared_ptr>)";
    Orderbook book_;

    explicit BaselineEngine(const Workload&) { }

    std::size_t Apply(const BenchOp& op)
    {
        switch (op.kind_)
        {
        case OpKind::Add: return book_.AddOrder(op.type_, op.id_, op.side_, op.price_, op.quantity_).size();
        case OpKind::Cancel: book_.CancelOrder(op.id_); return 0;
        case OpKind::Modify: return book_.ModifyOrder(OrderModify{ op.id_, op.side_, op.price_, op.quantity_ }).size();
        case OpKind::Reduce: book_.ReduceOrder(op.id_, op.quantity_); return 0;
        }
        return 0;
    }
    std::size_t Size() const { return book_.Size(); }
};

struct FastEngine
{
    static constexpr std::string_view kName = "FastOrderbook (v2)";
    FastOrderbook book_;

    explicit FastEngine(const Workload&) : book_{ 1u << 14, 1u << 10 } { }

    std::size_t Apply(const BenchOp& op)
    {
        switch (op.kind_)
        {
        case OpKind::Add: return book_.AddOrder(op.type_, op.id_, op.side_, op.price_, op.quantity_).size();
        case OpKind::Cancel: book_.CancelOrder(op.id_); return 0;
        case OpKind::Modify: return book_.ModifyOrder(OrderModify{ op.id_, op.side_, op.price_, op.quantity_ }).size();
        case OpKind::Reduce: book_.ReduceOrder(op.id_, op.quantity_); return 0;
        }
        return 0;
    }
    std::size_t Size() const { return book_.Size(); }
};

#ifdef ORDERBOOK_WITH_LIQUIBOOK

namespace lb = liquibook::book;

class LiquibookOrder final : public lb::Order
{
public:
    bool is_buy() const override { return buy_; }
    lb::Price price() const override { return price_; }
    lb::Quantity order_qty() const override { return quantity_; }

    OrderId id_{ 0 };
    bool buy_{ false };
    lb::Price price_{ 0 };
    lb::Quantity quantity_{ 0 };
    lb::Quantity open_{ 0 };  // kept up to date from fill callbacks, needed to express replaces
};

class LiquibookBook : public lb::OrderBook<LiquibookOrder*>
{
public:
    std::size_t fills_{ 0 };
    Trades* trades_{ nullptr };  // optional: record fills (used by the conformance test)

    void on_fill(LiquibookOrder* const& inbound, LiquibookOrder* const& resting, lb::Quantity quantity,
        lb::Price price, bool, bool) override
    {
        inbound->open_ -= quantity;
        resting->open_ -= quantity;
        ++fills_;
        if (trades_)
        {
            const TradeInfo in{ inbound->id_, static_cast<Price>(price), static_cast<Quantity>(quantity) };
            const TradeInfo rest{ resting->id_, static_cast<Price>(price), static_cast<Quantity>(quantity) };
            trades_->push_back(inbound->buy_ ? Trade{ in, rest } : Trade{ rest, in });
        }
    }
    void on_cancel(LiquibookOrder* const& order, lb::Quantity) override { order->open_ = 0; }
};

// Liquibook works on caller-owned order objects (it stores pointers). All of them are
// allocated before timing starts, indexed by order ID, which favours Liquibook slightly:
// a real caller would allocate per order and keep its own ID -> order map.
struct LiquibookEngine
{
    static constexpr std::string_view kName = "Liquibook (OCI, std::multimap)";
    LiquibookBook book_;
    std::vector<LiquibookOrder> orders_;

    explicit LiquibookEngine(const Workload& workload) : orders_(workload.maxId_ + 1) { }

    std::size_t Apply(const BenchOp& op)
    {
        LiquibookOrder& order = orders_[op.id_];
        const std::size_t before = book_.fills_;
        switch (op.kind_)
        {
        case OpKind::Add:
        {
            order.id_ = op.id_;
            order.buy_ = op.side_ == Side::Buy;
            order.price_ = op.type_ == OrderType::Market ? lb::MARKET_ORDER_PRICE : static_cast<lb::Price>(op.price_);
            order.quantity_ = order.open_ = static_cast<lb::Quantity>(op.quantity_);
            lb::OrderConditions conditions = lb::oc_no_conditions;
            if (op.type_ == OrderType::FillAndKill || op.type_ == OrderType::Market)
                conditions = lb::oc_immediate_or_cancel;
            else if (op.type_ == OrderType::FillOrKill)
                conditions = lb::oc_fill_or_kill;
            book_.add(&order, conditions);
            break;
        }
        case OpKind::Cancel:
            book_.cancel(&order);
            break;
        case OpKind::Modify:
        {
            const auto delta = static_cast<std::int64_t>(op.quantity_) - static_cast<std::int64_t>(order.open_);
            // open_ first: fills during the re-match are subtracted inside replace().
            // price_ after: replace() locates the order by its current (old) price.
            order.open_ = static_cast<lb::Quantity>(op.quantity_);
            book_.replace(&order, delta, static_cast<lb::Price>(op.price_));
            order.price_ = static_cast<lb::Price>(op.price_);
            break;
        }
        case OpKind::Reduce:
            book_.replace(&order, -static_cast<std::int64_t>(op.quantity_), lb::PRICE_UNCHANGED);
            break;
        }
        return book_.fills_ - before;
    }
    std::size_t Size() const { return 0; }
};

#endif

} // namespace ob::bench
