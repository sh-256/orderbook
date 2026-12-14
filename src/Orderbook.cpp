#include "orderbook/Orderbook.h"

#include <algorithm>
#include <numeric>
#include <vector>

namespace ob
{

namespace
{

bool Crosses(const Order& incoming, Price restingPrice)
{
    if (incoming.GetOrderType() == OrderType::Market)
        return true;
    return incoming.GetSide() == Side::Buy
        ? incoming.GetPrice() >= restingPrice
        : incoming.GetPrice() <= restingPrice;
}

Volume LevelQuantity(const OrderPointers& orders)
{
    return std::accumulate(orders.begin(), orders.end(), Volume{ 0 },
        [](Volume sum, const OrderPointer& order) { return sum + order->GetRemainingQuantity(); });
}

} // namespace

bool Orderbook::CanMatch(Side side, Price price) const
{
    if (side == Side::Buy)
        return !asks_.empty() && price >= asks_.begin()->first;
    return !bids_.empty() && price <= bids_.begin()->first;
}

bool Orderbook::CanFullyFill(Side side, Price price, Quantity quantity) const
{
    Volume available = 0;
    const auto accumulate = [&](const auto& levels, auto crosses)
    {
        for (const auto& [levelPrice, orders] : levels)
        {
            if (!crosses(levelPrice))
                return false;
            available += LevelQuantity(orders);
            if (available >= quantity)
                return true;
        }
        return false;
    };

    if (side == Side::Buy)
        return accumulate(asks_, [price](Price p) { return price >= p; });
    return accumulate(bids_, [price](Price p) { return price <= p; });
}

template <typename Levels>
void Orderbook::MatchAgainst(Order& incoming, Levels& opposite, Trades& trades)
{
    while (!incoming.IsFilled() && !opposite.empty())
    {
        auto levelIt = opposite.begin();
        auto& [levelPrice, orders] = *levelIt;
        if (!Crosses(incoming, levelPrice))
            break;

        while (!incoming.IsFilled() && !orders.empty())
        {
            Order& resting = *orders.front();
            const Quantity quantity = std::min(
                incoming.GetRemainingQuantity(), resting.GetRemainingQuantity());

            incoming.Fill(quantity);
            resting.Fill(quantity);

            const TradeInfo incomingFill{ incoming.GetOrderId(), levelPrice, quantity };
            const TradeInfo restingFill{ resting.GetOrderId(), levelPrice, quantity };
            if (incoming.GetSide() == Side::Buy)
                trades.emplace_back(incomingFill, restingFill);
            else
                trades.emplace_back(restingFill, incomingFill);

            if (resting.IsFilled())
            {
                orders_.erase(resting.GetOrderId());
                orders.pop_front();
            }
        }

        if (orders.empty())
            opposite.erase(levelIt);
    }
}

Trades Orderbook::AddOrder(OrderPointer order)
{
    if (!order || order->GetRemainingQuantity() <= 0 || orders_.contains(order->GetOrderId()))
        return {};

    const OrderType type = order->GetOrderType();
    const Side side = order->GetSide();
    if (type != OrderType::Market && order->GetPrice() <= 0)
        return {};

    if (halted_ && !Rests(type))
        return {};

    switch (halted_ ? OrderType::GoodTillCancel : type)
    {
    case OrderType::Market:
        if (side == Side::Buy ? asks_.empty() : bids_.empty())
            return {};
        break;
    case OrderType::FillAndKill:
        if (!CanMatch(side, order->GetPrice()))
            return {};
        break;
    case OrderType::FillOrKill:
        if (!CanFullyFill(side, order->GetPrice(), order->GetRemainingQuantity()))
            return {};
        break;
    case OrderType::GoodTillCancel:
    case OrderType::GoodForDay:
        break;
    }

    // The book is never crossed between calls, so only the incoming order can trade:
    // match it first, then rest whatever is left.
    Trades trades;
    if (!halted_)
    {
        if (side == Side::Buy)
            MatchAgainst(*order, asks_, trades);
        else
            MatchAgainst(*order, bids_, trades);
    }

    if (order->IsFilled() || !Rests(type))
        return trades;

    OrderPointers& level = side == Side::Buy
        ? bids_[order->GetPrice()]
        : asks_[order->GetPrice()];
    level.push_back(order);
    orders_.emplace(order->GetOrderId(), OrderEntry{ order, std::prev(level.end()) });
    return trades;
}

Trades Orderbook::AddOrder(OrderType type, OrderId orderId, Side side, Price price, Quantity quantity)
{
    return AddOrder(std::make_shared<Order>(type, orderId, side, price, quantity));
}

bool Orderbook::CancelOrder(OrderId orderId)
{
    const auto entryIt = orders_.find(orderId);
    if (entryIt == orders_.end())
        return false;

    const OrderPointer order = entryIt->second.order_;
    const auto location = entryIt->second.location_;
    orders_.erase(entryIt);

    const auto removeFrom = [&](auto& levels)
    {
        const auto levelIt = levels.find(order->GetPrice());
        levelIt->second.erase(location);
        if (levelIt->second.empty())
            levels.erase(levelIt);
    };

    if (order->GetSide() == Side::Buy)
        removeFrom(bids_);
    else
        removeFrom(asks_);
    return true;
}

Trades Orderbook::ModifyOrder(const OrderModify& modify)
{
    const auto entryIt = orders_.find(modify.GetOrderId());
    if (entryIt == orders_.end())
        return {};

    Order& existing = *entryIt->second.order_;
    if (modify.GetSide() != existing.GetSide() || modify.GetQuantity() <= 0 || modify.GetPrice() <= 0)
        return {};

    if (modify.GetPrice() == existing.GetPrice()
        && modify.GetQuantity() <= existing.GetRemainingQuantity())
    {
        existing.ReduceTo(modify.GetQuantity());
        return {};
    }

    const OrderType type = existing.GetOrderType();
    CancelOrder(modify.GetOrderId());
    return AddOrder(modify.ToOrderPointer(type));
}

bool Orderbook::ReduceOrder(OrderId orderId, Quantity quantity)
{
    const auto entryIt = orders_.find(orderId);
    if (entryIt == orders_.end() || quantity <= 0)
        return false;

    Order& order = *entryIt->second.order_;
    if (quantity > order.GetRemainingQuantity())
        return false;
    if (quantity == order.GetRemainingQuantity())
        return CancelOrder(orderId);

    order.ReduceTo(order.GetRemainingQuantity() - quantity);
    return true;
}

std::size_t Orderbook::PruneGoodForDayOrders()
{
    OrderIds expired;
    for (const auto& [orderId, entry] : orders_)
    {
        if (entry.order_->GetOrderType() == OrderType::GoodForDay)
            expired.push_back(orderId);
    }

    for (const OrderId orderId : expired)
        CancelOrder(orderId);
    return expired.size();
}

std::size_t Orderbook::Size() const
{
    return orders_.size();
}

std::optional<OrderView> Orderbook::GetOrder(OrderId orderId) const
{
    const auto entryIt = orders_.find(orderId);
    if (entryIt == orders_.end())
        return std::nullopt;
    const Order& order = *entryIt->second.order_;
    return OrderView{ order.GetSide(), order.GetOrderType(), order.GetPrice(), order.GetRemainingQuantity() };
}

OrderbookLevelInfos Orderbook::GetOrderInfos() const
{
    LevelInfos bidInfos;
    LevelInfos askInfos;
    bidInfos.reserve(bids_.size());
    askInfos.reserve(asks_.size());

    for (const auto& [price, orders] : bids_)
        bidInfos.push_back(LevelInfo{ price, LevelQuantity(orders) });
    for (const auto& [price, orders] : asks_)
        askInfos.push_back(LevelInfo{ price, LevelQuantity(orders) });

    return OrderbookLevelInfos{ std::move(bidInfos), std::move(askInfos) };
}

TopOfBook Orderbook::GetTopOfBook() const
{
    TopOfBook top;
    if (!bids_.empty())
    {
        top.bidPrice_ = bids_.begin()->first;
        top.bidQuantity_ = LevelQuantity(bids_.begin()->second);
    }
    if (!asks_.empty())
    {
        top.askPrice_ = asks_.begin()->first;
        top.askQuantity_ = LevelQuantity(asks_.begin()->second);
    }
    return top;
}

} // namespace ob
