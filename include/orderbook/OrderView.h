#pragma once

#include "OrderType.h"
#include "Side.h"
#include "Usings.h"

namespace ob
{

// Read-only snapshot of a resting order.
struct OrderView
{
    Side side_;
    OrderType type_;
    Price price_;
    Quantity remaining_;

    friend bool operator==(const OrderView&, const OrderView&) = default;
};

} // namespace ob
