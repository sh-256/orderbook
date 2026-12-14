#include "orderbook/FastOrderbook.h"

#include <algorithm>
#include <cassert>

namespace ob
{

namespace
{

// True if `a` is a better price than `b` for an order resting on side S.
template <Side S>
constexpr bool Better(Price a, Price b)
{
    if constexpr (S == Side::Buy)
        return a > b;
    else
        return a < b;
}

// True if an incoming order on side S with limit `limit` can trade with a resting level at `levelPrice`.
template <Side S>
constexpr bool Crosses(Price limit, Price levelPrice)
{
    if constexpr (S == Side::Buy)
        return limit >= levelPrice;
    else
        return limit <= levelPrice;
}

// Levels this close to the best price are found by a linear scan from the back;
// anything further away uses binary search.
constexpr std::size_t kLinearScanLevels = 16;

} // namespace

FastOrderbook::FastOrderbook(std::size_t expectedOrders, std::size_t expectedLevels)
    : index_{ expectedOrders }
{
    nodes_.reserve(expectedOrders);
    bids_.reserve(expectedLevels);
    asks_.reserve(expectedLevels);
    trades_.reserve(1024);
}

// Index of the first level that is strictly better than `price`; a level for `price`
// itself, if any, sits just before it.
template <Side S>
std::size_t FastOrderbook::InsertPosition(const std::vector<Level>& levels, Price price)
{
    std::size_t position = levels.size();
    const std::size_t scanLimit = position > kLinearScanLevels ? position - kLinearScanLevels : 0;
    while (position > scanLimit && Better<S>(levels[position - 1].price_, price))
        --position;

    if (position != scanLimit || position == 0)
        return position;

    // Still better than `price` after the linear scan: binary search the far levels.
    const auto first = levels.begin();
    const auto it = std::partition_point(first, first + static_cast<std::ptrdiff_t>(position),
        [price](const Level& level) { return !Better<S>(level.price_, price); });
    return static_cast<std::size_t>(it - first);
}

template <Side S>
std::size_t FastOrderbook::FindLevel(const std::vector<Level>& levels, Price price)
{
    const std::size_t position = InsertPosition<S>(levels, price);
    assert(position > 0 && levels[position - 1].price_ == price);
    return position - 1;
}

template <Side S>
FastOrderbook::Level& FastOrderbook::LevelOf(const Node& node)
{
    auto& levels = LevelsOf<S>();
    return levels[FindLevel<S>(levels, node.price_)];
}

std::uint32_t FastOrderbook::AllocateNode()
{
    if (freeHead_ != kNil)
    {
        const std::uint32_t node = freeHead_;
        freeHead_ = nodes_[node].next_;
        return node;
    }
    nodes_.emplace_back();
    return static_cast<std::uint32_t>(nodes_.size() - 1);
}

void FastOrderbook::FreeNode(std::uint32_t node)
{
    nodes_[node].next_ = freeHead_;
    freeHead_ = node;
}

template <Side S>
Volume FastOrderbook::AvailableToMatch(Price price, Quantity wanted) const
{
    const auto& levels = LevelsOf<Opposite(S)>();
    Volume available = 0;
    for (auto it = levels.rbegin(); it != levels.rend() && available < wanted; ++it)
    {
        if (!Crosses<S>(price, it->price_))
            break;
        available += it->quantity_;
    }
    return available;
}

template <Side S>
void FastOrderbook::Match(OrderType type, OrderId orderId, Price price, Quantity& remaining)
{
    auto& levels = LevelsOf<Opposite(S)>();
    while (remaining > 0 && !levels.empty())
    {
        Level& level = levels.back();
        if (type != OrderType::Market && !Crosses<S>(price, level.price_))
            break;

        while (remaining > 0 && level.head_ != kNil)
        {
            const std::uint32_t restingIndex = level.head_;
            Node& resting = nodes_[restingIndex];
            const Quantity quantity = std::min(remaining, resting.remaining_);
            remaining -= quantity;
            resting.remaining_ -= quantity;
            level.quantity_ -= quantity;

            const TradeInfo incomingFill{ orderId, level.price_, quantity };
            const TradeInfo restingFill{ resting.id_, level.price_, quantity };
            if constexpr (S == Side::Buy)
                trades_.emplace_back(incomingFill, restingFill);
            else
                trades_.emplace_back(restingFill, incomingFill);

            if (resting.remaining_ == 0)
            {
                level.head_ = resting.next_;
                if (level.head_ != kNil)
                    nodes_[level.head_].prev_ = kNil;
                else
                    level.tail_ = kNil;
                index_.Erase(resting.id_);
                FreeNode(restingIndex);
            }
        }

        if (level.head_ == kNil)
            levels.pop_back();
    }
}

template <Side S>
void FastOrderbook::Rest(OrderType type, OrderId orderId, Price price, Quantity quantity)
{
    const std::uint32_t nodeIndex = AllocateNode();

    auto& levels = LevelsOf<S>();
    const std::size_t position = InsertPosition<S>(levels, price);
    Level* level;
    if (position > 0 && levels[position - 1].price_ == price)
        level = &levels[position - 1];
    else
        level = &*levels.insert(levels.begin() + static_cast<std::ptrdiff_t>(position),
            Level{ price, 0, kNil, kNil });

    nodes_[nodeIndex] = Node{ orderId, price, quantity, level->tail_, kNil, S, type };
    if (level->tail_ != kNil)
        nodes_[level->tail_].next_ = nodeIndex;
    else
        level->head_ = nodeIndex;
    level->tail_ = nodeIndex;
    level->quantity_ += quantity;

    index_.Insert(orderId, nodeIndex);
}

template <Side S>
void FastOrderbook::Remove(std::uint32_t nodeIndex)
{
    const Node& node = nodes_[nodeIndex];
    auto& levels = LevelsOf<S>();
    const std::size_t levelIndex = FindLevel<S>(levels, node.price_);
    Level& level = levels[levelIndex];

    if (node.prev_ != kNil)
        nodes_[node.prev_].next_ = node.next_;
    else
        level.head_ = node.next_;
    if (node.next_ != kNil)
        nodes_[node.next_].prev_ = node.prev_;
    else
        level.tail_ = node.prev_;
    level.quantity_ -= node.remaining_;

    if (level.head_ == kNil)
        levels.erase(levels.begin() + static_cast<std::ptrdiff_t>(levelIndex));

    index_.Erase(node.id_);
    FreeNode(nodeIndex);
}

template <Side S>
std::span<const Trade> FastOrderbook::AddImpl(OrderType type, OrderId orderId, Price price, Quantity quantity)
{
    if (halted_)
    {
        if (Rests(type))
            Rest<S>(type, orderId, price, quantity);
        return trades_;
    }

    const auto& opposite = LevelsOf<Opposite(S)>();
    switch (type)
    {
    case OrderType::Market:
        if (opposite.empty())
            return {};
        break;
    case OrderType::FillAndKill:
        if (opposite.empty() || !Crosses<S>(price, opposite.back().price_))
            return {};
        break;
    case OrderType::FillOrKill:
        if (AvailableToMatch<S>(price, quantity) < quantity)
            return {};
        break;
    case OrderType::GoodTillCancel:
    case OrderType::GoodForDay:
        break;
    }

    Quantity remaining = quantity;
    Match<S>(type, orderId, price, remaining);
    if (remaining > 0 && Rests(type))
        Rest<S>(type, orderId, price, remaining);
    return trades_;
}

std::span<const Trade> FastOrderbook::AddOrder(OrderType type, OrderId orderId, Side side, Price price, Quantity quantity)
{
    trades_.clear();
    if (quantity <= 0 || (type != OrderType::Market && price <= 0) || index_.Contains(orderId))
        return {};

    return side == Side::Buy
        ? AddImpl<Side::Buy>(type, orderId, price, quantity)
        : AddImpl<Side::Sell>(type, orderId, price, quantity);
}

bool FastOrderbook::CancelOrder(OrderId orderId)
{
    const std::uint32_t node = index_.Find(orderId);
    if (node == OrderIdMap::kNotFound)
        return false;

    if (nodes_[node].side_ == Side::Buy)
        Remove<Side::Buy>(node);
    else
        Remove<Side::Sell>(node);
    return true;
}

std::span<const Trade> FastOrderbook::ModifyOrder(const OrderModify& modify)
{
    trades_.clear();
    const std::uint32_t nodeIndex = index_.Find(modify.GetOrderId());
    if (nodeIndex == OrderIdMap::kNotFound)
        return {};

    Node& node = nodes_[nodeIndex];
    if (modify.GetSide() != node.side_ || modify.GetQuantity() <= 0 || modify.GetPrice() <= 0)
        return {};

    if (modify.GetPrice() == node.price_ && modify.GetQuantity() <= node.remaining_)
    {
        Level& level = node.side_ == Side::Buy ? LevelOf<Side::Buy>(node) : LevelOf<Side::Sell>(node);
        level.quantity_ -= node.remaining_ - modify.GetQuantity();
        node.remaining_ = modify.GetQuantity();
        return {};
    }

    const OrderType type = node.type_;
    CancelOrder(modify.GetOrderId());
    return AddOrder(type, modify.GetOrderId(), modify.GetSide(), modify.GetPrice(), modify.GetQuantity());
}

bool FastOrderbook::ReduceOrder(OrderId orderId, Quantity quantity)
{
    const std::uint32_t nodeIndex = index_.Find(orderId);
    if (nodeIndex == OrderIdMap::kNotFound || quantity <= 0)
        return false;

    Node& node = nodes_[nodeIndex];
    if (quantity > node.remaining_)
        return false;
    if (quantity == node.remaining_)
        return CancelOrder(orderId);

    Level& level = node.side_ == Side::Buy ? LevelOf<Side::Buy>(node) : LevelOf<Side::Sell>(node);
    level.quantity_ -= quantity;
    node.remaining_ -= quantity;
    return true;
}

std::size_t FastOrderbook::PruneGoodForDayOrders()
{
    OrderIds expired;
    for (const auto* levels : { &bids_, &asks_ })
    {
        for (const Level& level : *levels)
        {
            for (std::uint32_t node = level.head_; node != kNil; node = nodes_[node].next_)
            {
                if (nodes_[node].type_ == OrderType::GoodForDay)
                    expired.push_back(nodes_[node].id_);
            }
        }
    }

    for (const OrderId orderId : expired)
        CancelOrder(orderId);
    return expired.size();
}

std::optional<OrderView> FastOrderbook::GetOrder(OrderId orderId) const
{
    const std::uint32_t nodeIndex = index_.Find(orderId);
    if (nodeIndex == OrderIdMap::kNotFound)
        return std::nullopt;
    const Node& node = nodes_[nodeIndex];
    return OrderView{ node.side_, node.type_, node.price_, node.remaining_ };
}

OrderbookLevelInfos FastOrderbook::GetOrderInfos() const
{
    const auto collect = [](const std::vector<Level>& levels)
    {
        LevelInfos infos;
        infos.reserve(levels.size());
        for (auto it = levels.rbegin(); it != levels.rend(); ++it)
            infos.push_back(LevelInfo{ it->price_, it->quantity_ });
        return infos;
    };
    return OrderbookLevelInfos{ collect(bids_), collect(asks_) };
}

TopOfBook FastOrderbook::GetTopOfBook() const
{
    TopOfBook top;
    if (!bids_.empty())
    {
        top.bidPrice_ = bids_.back().price_;
        top.bidQuantity_ = bids_.back().quantity_;
    }
    if (!asks_.empty())
    {
        top.askPrice_ = asks_.back().price_;
        top.askQuantity_ = asks_.back().quantity_;
    }
    return top;
}

} // namespace ob
