#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>

#include "Order.h"
#include "OrderModify.h"
#include "OrderView.h"
#include "OrderbookLevelInfos.h"
#include "TopOfBook.h"
#include "Trade.h"
#include "Usings.h"

namespace ob
{

// Baseline (v1) limit order book with price-time priority.
//
// Kept deliberately close to the classic textbook design so it can be benchmarked
// against FastOrderbook: price levels in std::map, a std::list of shared_ptr<Order>
// per level, and an unordered_map from order ID to the order's list position.
class Orderbook
{
public:
    // Matches the order against the book, then rests any remainder (GoodTillCancel / GoodForDay).
    // Invalid orders (non-positive quantity, non-positive limit price, an ID already on the book)
    // and orders whose type cannot be satisfied are rejected and return no trades.
    Trades AddOrder(OrderPointer order);
    Trades AddOrder(OrderType type, OrderId orderId, Side side, Price price, Quantity quantity);

    // Returns false if no order with this ID is resting.
    bool CancelOrder(OrderId orderId);

    // See OrderModify for the priority rules. Rejected if the ID is unknown, the side differs,
    // or the new price/quantity is invalid.
    Trades ModifyOrder(const OrderModify& order);

    // Partial cancel / execution reported from outside: lowers the order's open quantity by
    // `quantity`, keeping its queue position, and removes it if nothing is left.
    // Returns false if the order is unknown or has less than `quantity` open.
    bool ReduceOrder(OrderId orderId, Quantity quantity);

    // End-of-session: cancels every GoodForDay order. Returns how many were cancelled.
    std::size_t PruneGoodForDayOrders();

    // Trading halt. While halted, limit orders (GoodTillCancel / GoodForDay) are accepted and
    // rest WITHOUT matching, so the book may lock or cross; FillAndKill, FillOrKill and Market
    // orders are rejected, and modifies do not match either. This is how exchanges treat a
    // halted or quotation-only symbol; on resumption the exchange runs a cross, which a feed
    // replay receives as ordinary execution messages.
    void SetHalted(bool halted) { halted_ = halted; }
    bool IsHalted() const { return halted_; }

    std::size_t Size() const;
    bool Contains(OrderId orderId) const { return orders_.contains(orderId); }
    std::optional<OrderView> GetOrder(OrderId orderId) const;
    OrderbookLevelInfos GetOrderInfos() const;
    TopOfBook GetTopOfBook() const;

private:
    struct OrderEntry
    {
        OrderPointer order_{ nullptr };
        OrderPointers::iterator location_;
    };

    using Bids = std::map<Price, OrderPointers, std::greater<Price>>;
    using Asks = std::map<Price, OrderPointers, std::less<Price>>;

    Bids bids_;
    Asks asks_;
    std::unordered_map<OrderId, OrderEntry> orders_;
    bool halted_{ false };

    bool CanFullyFill(Side side, Price price, Quantity quantity) const;
    bool CanMatch(Side side, Price price) const;

    template <typename Levels>
    void MatchAgainst(Order& incoming, Levels& opposite, Trades& trades);
};

} // namespace ob
