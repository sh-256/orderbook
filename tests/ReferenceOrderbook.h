#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "orderbook/OrderModify.h"
#include "orderbook/OrderType.h"
#include "orderbook/OrderView.h"
#include "orderbook/OrderbookLevelInfos.h"
#include "orderbook/Side.h"
#include "orderbook/TopOfBook.h"
#include "orderbook/Trade.h"

namespace ob::test
{

// Executable specification of the matching rules: every resting order in one flat vector,
// with linear scans everywhere. Slow, but short enough to check by eye. The randomised
// differential tests check Orderbook against it.
class ReferenceOrderbook
{
public:
    Trades AddOrder(OrderType type, OrderId id, Side side, Price price, Quantity quantity)
    {
        if (quantity <= 0 || (type != OrderType::Market && price <= 0) || Find(id))
            return {};
        if (halted_)
        {
            if (Rests(type))
                book_.push_back(Entry{ id, type, side, price, quantity, nextSequence_++ });
            return {};
        }

        const auto crosses = [&](const Entry& resting)
        {
            if (resting.side_ == side)
                return false;
            if (type == OrderType::Market)
                return true;
            return side == Side::Buy ? price >= resting.price_ : price <= resting.price_;
        };

        Volume available = 0;
        for (const Entry& resting : book_)
        {
            if (crosses(resting))
                available += resting.quantity_;
        }
        if ((type == OrderType::Market || type == OrderType::FillAndKill) && available == 0)
            return {};
        if (type == OrderType::FillOrKill && available < quantity)
            return {};

        Trades trades;
        Quantity remaining = quantity;
        while (remaining > 0)
        {
            // Best crossing order: best price, then earliest arrival.
            std::optional<std::size_t> best;
            for (std::size_t i = 0; i < book_.size(); ++i)
            {
                if (!crosses(book_[i]))
                    continue;
                if (!best)
                {
                    best = i;
                    continue;
                }
                const Entry& a = book_[i];
                const Entry& b = book_[*best];
                const bool betterPrice = side == Side::Buy ? a.price_ < b.price_ : a.price_ > b.price_;
                if (betterPrice || (a.price_ == b.price_ && a.sequence_ < b.sequence_))
                    best = i;
            }
            if (!best)
                break;

            Entry& resting = book_[*best];
            const Quantity fill = std::min(remaining, resting.quantity_);
            remaining -= fill;
            resting.quantity_ -= fill;
            const TradeInfo incomingFill{ id, resting.price_, fill };
            const TradeInfo restingFill{ resting.id_, resting.price_, fill };
            trades.push_back(side == Side::Buy ? Trade{ incomingFill, restingFill } : Trade{ restingFill, incomingFill });
            if (resting.quantity_ == 0)
                book_.erase(book_.begin() + static_cast<std::ptrdiff_t>(*best));
        }

        if (remaining > 0 && Rests(type))
            book_.push_back(Entry{ id, type, side, price, remaining, nextSequence_++ });
        return trades;
    }

    bool CancelOrder(OrderId id)
    {
        const auto it = std::find_if(book_.begin(), book_.end(), [id](const Entry& e) { return e.id_ == id; });
        if (it == book_.end())
            return false;
        book_.erase(it);
        return true;
    }

    Trades ModifyOrder(const OrderModify& modify)
    {
        Entry* entry = Find(modify.GetOrderId());
        if (!entry || entry->side_ != modify.GetSide() || modify.GetQuantity() <= 0 || modify.GetPrice() <= 0)
            return {};
        if (modify.GetPrice() == entry->price_ && modify.GetQuantity() <= entry->quantity_)
        {
            entry->quantity_ = modify.GetQuantity();
            return {};
        }
        const OrderType type = entry->type_;
        CancelOrder(modify.GetOrderId());
        return AddOrder(type, modify.GetOrderId(), modify.GetSide(), modify.GetPrice(), modify.GetQuantity());
    }

    bool ReduceOrder(OrderId id, Quantity quantity)
    {
        Entry* entry = Find(id);
        if (!entry || quantity <= 0 || quantity > entry->quantity_)
            return false;
        entry->quantity_ -= quantity;
        if (entry->quantity_ == 0)
            CancelOrder(id);
        return true;
    }

    std::size_t PruneGoodForDayOrders()
    {
        return static_cast<std::size_t>(std::erase_if(book_,
            [](const Entry& e) { return e.type_ == OrderType::GoodForDay; }));
    }

    std::size_t Size() const { return book_.size(); }

    std::optional<OrderView> GetOrder(OrderId id) const
    {
        const auto it = std::find_if(book_.begin(), book_.end(), [id](const Entry& e) { return e.id_ == id; });
        if (it == book_.end())
            return std::nullopt;
        return OrderView{ it->side_, it->type_, it->price_, it->quantity_ };
    }
    void SetHalted(bool halted) { halted_ = halted; }

    OrderbookLevelInfos GetOrderInfos() const
    {
        std::map<Price, Volume, std::greater<>> bids;
        std::map<Price, Volume> asks;
        for (const Entry& e : book_)
        {
            if (e.side_ == Side::Buy)
                bids[e.price_] += e.quantity_;
            else
                asks[e.price_] += e.quantity_;
        }
        LevelInfos bidInfos;
        LevelInfos askInfos;
        for (const auto& [price, quantity] : bids)
            bidInfos.push_back(LevelInfo{ price, quantity });
        for (const auto& [price, quantity] : asks)
            askInfos.push_back(LevelInfo{ price, quantity });
        return OrderbookLevelInfos{ bidInfos, askInfos };
    }

    TopOfBook GetTopOfBook() const
    {
        const OrderbookLevelInfos infos = GetOrderInfos();
        TopOfBook top;
        if (!infos.GetBids().empty())
            top = TopOfBook{ infos.GetBids()[0].price_, infos.GetBids()[0].quantity_, 0, 0 };
        if (!infos.GetAsks().empty())
        {
            top.askPrice_ = infos.GetAsks()[0].price_;
            top.askQuantity_ = infos.GetAsks()[0].quantity_;
        }
        return top;
    }

private:
    struct Entry
    {
        OrderId id_;
        OrderType type_;
        Side side_;
        Price price_;
        Quantity quantity_;
        std::uint64_t sequence_;
    };

    std::vector<Entry> book_;
    std::uint64_t nextSequence_{ 0 };
    bool halted_{ false };

    Entry* Find(OrderId id)
    {
        const auto it = std::find_if(book_.begin(), book_.end(), [id](const Entry& e) { return e.id_ == id; });
        return it == book_.end() ? nullptr : &*it;
    }
};

} // namespace ob::test
