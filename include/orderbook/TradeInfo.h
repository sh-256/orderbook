#pragma once

#include "Usings.h"

namespace ob
{

struct TradeInfo
{
    OrderId orderId_;
    Price price_;
    Quantity quantity_;

    friend bool operator==(const TradeInfo&, const TradeInfo&) = default;
};

} // namespace ob
