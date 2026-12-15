#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "OrderIdMap.h"
#include "OrderModify.h"
#include "OrderView.h"
#include "OrderType.h"
#include "OrderbookLevelInfos.h"
#include "Side.h"
#include "TopOfBook.h"
#include "Trade.h"
#include "Usings.h"

namespace ob
{

// Limit order book and matching engine with price-time priority.
//
// Data layout:
// - Orders live in one preallocated pool (a vector of 32-byte nodes) and are linked into
//   their price level by 32-bit indices: an intrusive FIFO list, no per-order heap allocation
//   and no reference counting.
// - Each side's price levels are a std::vector sorted from worst to best price, so the best
//   level is back(). Almost all activity happens near the top of the book, so finding a level
//   scans a few contiguous entries from the back, and adding or removing the best level is an
//   O(1) push/pop. Far-away levels fall back to a binary search.
// - Order ID -> node lookup uses OrderIdMap, an open-addressing table.
// - Trades are written into a buffer owned by the book and returned as a span, so a call that
//   trades does not allocate either.
//
// With capacity reserved up front, no operation on the hot path allocates memory
// (verified by tests/test_no_alloc.cpp). If a capacity is exceeded, the containers grow,
// which is correct but allocates.
class Orderbook
{
public:
    // Capacity hints: the book allocates nothing on the hot path until these are exceeded.
    explicit Orderbook(std::size_t expectedOrders = 1u << 16, std::size_t expectedLevels = 1u << 10);

    // Matches the order against the book, then rests any remainder (GoodTillCancel / GoodForDay).
    // Invalid orders (non-positive quantity, non-positive limit price, an ID already on the book)
    // and orders whose type cannot be satisfied are rejected and return no trades.
    // The returned span points into an internal buffer and is valid until the next
    // AddOrder or ModifyOrder call.
    std::span<const Trade> AddOrder(OrderType type, OrderId orderId, Side side, Price price, Quantity quantity);

    // See OrderModify for the priority rules. Rejected if the ID is unknown, the side differs,
    // or the new price/quantity is invalid.
    std::span<const Trade> ModifyOrder(const OrderModify& modify);

    // Returns false if no order with this ID is resting.
    bool CancelOrder(OrderId orderId);

    // Partial cancel / execution reported from outside: lowers the order's open quantity by
    // `quantity`, keeping its queue position, and removes it if nothing is left.
    // Returns false if the order is unknown or has less than `quantity` open.
    bool ReduceOrder(OrderId orderId, Quantity quantity);

    // End of session: cancels every GoodForDay order. Returns how many were cancelled.
    std::size_t PruneGoodForDayOrders();

    // Trading halt. While halted, limit orders (GoodTillCancel / GoodForDay) are accepted and
    // rest WITHOUT matching, so the book may lock or cross; FillAndKill, FillOrKill and Market
    // orders are rejected, and modifies do not match either. This is how exchanges treat a
    // halted or quotation-only symbol; on resumption the exchange runs a cross, which a feed
    // replay receives as ordinary execution messages.
    void SetHalted(bool halted) { halted_ = halted; }
    bool IsHalted() const { return halted_; }

    std::size_t Size() const { return index_.Size(); }
    bool Contains(OrderId orderId) const { return index_.Contains(orderId); }
    void Prefetch(OrderId orderId) const { index_.Prefetch(orderId); }
    std::optional<OrderView> GetOrder(OrderId orderId) const;
    OrderbookLevelInfos GetOrderInfos() const;
    TopOfBook GetTopOfBook() const;

private:
    static constexpr std::uint32_t kNil = UINT32_MAX;

    struct Node
    {
        OrderId id_;
        Price price_;
        Quantity remaining_;
        std::uint32_t prev_;
        std::uint32_t next_;
        Side side_;
        OrderType type_;
    };
    static_assert(sizeof(Node) == 32);

    struct Level
    {
        Price price_;
        Volume quantity_;
        std::uint32_t head_;
        std::uint32_t tail_;
    };
    static_assert(sizeof(Level) == 24);

    std::vector<Node> nodes_;
    std::uint32_t freeHead_{ kNil };
    std::vector<Level> bids_;  // ascending price: best bid at back()
    std::vector<Level> asks_;  // descending price: best ask at back()
    OrderIdMap index_;
    std::vector<Trade> trades_;
    bool halted_{ false };

    template <Side S> std::vector<Level>& LevelsOf() { return S == Side::Buy ? bids_ : asks_; }
    template <Side S> const std::vector<Level>& LevelsOf() const { return S == Side::Buy ? bids_ : asks_; }

    template <Side S> static std::size_t InsertPosition(const std::vector<Level>& levels, Price price);
    template <Side S> static std::size_t FindLevel(const std::vector<Level>& levels, Price price);

    template <Side S> std::span<const Trade> AddImpl(OrderType type, OrderId orderId, Price price, Quantity quantity);
    template <Side S> void Match(OrderType type, OrderId orderId, Price price, Quantity& remaining);
    template <Side S> Volume AvailableToMatch(Price price, Quantity wanted) const;
    template <Side S> void Rest(OrderType type, OrderId orderId, Price price, Quantity quantity);
    template <Side S> void Remove(std::uint32_t node);
    template <Side S> Level& LevelOf(const Node& node);

    std::uint32_t AllocateNode();
    void FreeNode(std::uint32_t node);
};

} // namespace ob
