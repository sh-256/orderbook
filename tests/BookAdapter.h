#pragma once

#include <span>

#include "orderbook/OrderModify.h"
#include "orderbook/OrderType.h"
#include "orderbook/Side.h"
#include "orderbook/Usings.h"
#include "orderbook/OrderbookLevelInfos.h"
#include "orderbook/TopOfBook.h"
#include "orderbook/Trade.h"

namespace ob::test
{

inline Trades ToTrades(const Trades& trades) { return trades; }
inline Trades ToTrades(std::span<const Trade> trades) { return Trades(trades.begin(), trades.end()); }

// One interface over Orderbook and ReferenceOrderbook, so every
// test runs unchanged against all three.
template <typename Book>
struct BookAdapter
{
    Book book_;

    Trades Add(OrderType type, OrderId id, Side side, Price price, Quantity quantity)
    {
        return ToTrades(book_.AddOrder(type, id, side, price, quantity));
    }
    Trades Modify(OrderId id, Side side, Price price, Quantity quantity)
    {
        return ToTrades(book_.ModifyOrder(OrderModify{ id, side, price, quantity }));
    }
    bool Cancel(OrderId id) { return book_.CancelOrder(id); }
    bool Reduce(OrderId id, Quantity quantity) { return book_.ReduceOrder(id, quantity); }
    std::size_t Prune() { return book_.PruneGoodForDayOrders(); }
    void Halt(bool halted) { book_.SetHalted(halted); }
    std::size_t Size() const { return book_.Size(); }
    OrderbookLevelInfos Depth() const { return book_.GetOrderInfos(); }
    TopOfBook Top() const { return book_.GetTopOfBook(); }
};

} // namespace ob::test
