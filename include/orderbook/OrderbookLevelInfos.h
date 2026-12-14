#pragma once

#include <utility>

#include "LevelInfo.h"

namespace ob
{

// Depth snapshot: total remaining quantity per price level, best price first on each side.
class OrderbookLevelInfos
{
public:
    OrderbookLevelInfos(LevelInfos bids, LevelInfos asks)
        : bids_{ std::move(bids) }
        , asks_{ std::move(asks) }
    { }

    const LevelInfos& GetBids() const { return bids_; }
    const LevelInfos& GetAsks() const { return asks_; }

    friend bool operator==(const OrderbookLevelInfos&, const OrderbookLevelInfos&) = default;

private:
    LevelInfos bids_;
    LevelInfos asks_;
};

} // namespace ob
