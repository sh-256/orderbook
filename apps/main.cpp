#include <iostream>

#include "orderbook/FastOrderbook.h"

using namespace ob;

int main()
{
    FastOrderbook book;

    book.AddOrder(OrderType::GoodTillCancel, 1, Side::Sell, 101, 10);
    book.AddOrder(OrderType::GoodTillCancel, 2, Side::Sell, 102, 5);
    book.AddOrder(OrderType::GoodTillCancel, 3, Side::Buy, 99, 8);

    for (const Trade& trade : book.AddOrder(OrderType::FillAndKill, 4, Side::Buy, 102, 12))
    {
        std::cout << "trade: bid " << trade.GetBidTrade().orderId_
                  << " / ask " << trade.GetAskTrade().orderId_
                  << "  " << trade.GetBidTrade().quantity_ << " @ " << trade.GetBidTrade().price_ << '\n';
    }

    const OrderbookLevelInfos depth = book.GetOrderInfos();
    std::cout << "bids:";
    for (const LevelInfo& level : depth.GetBids())
        std::cout << ' ' << level.quantity_ << '@' << level.price_;
    std::cout << "\nasks:";
    for (const LevelInfo& level : depth.GetAsks())
        std::cout << ' ' << level.quantity_ << '@' << level.price_;
    std::cout << '\n';
}
