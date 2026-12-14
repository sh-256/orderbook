#pragma once

#include <vector>

#include "TradeInfo.h"

namespace ob
{

// One fill between a bid and an ask. Both sides carry the execution price,
// which is the price of the order that was resting on the book.
class Trade
{
public:
    Trade(const TradeInfo& bidTrade, const TradeInfo& askTrade)
        : bidTrade_{ bidTrade }
        , askTrade_{ askTrade }
    { }

    const TradeInfo& GetBidTrade() const { return bidTrade_; }
    const TradeInfo& GetAskTrade() const { return askTrade_; }

    friend bool operator==(const Trade&, const Trade&) = default;

private:
    TradeInfo bidTrade_;
    TradeInfo askTrade_;
};

using Trades = std::vector<Trade>;

} // namespace ob
