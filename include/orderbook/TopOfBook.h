#pragma once

#include "Usings.h"

namespace ob
{

// Best bid and ask. A quantity of 0 means that side of the book is empty,
// and the matching price is then meaningless.
struct TopOfBook
{
    Price bidPrice_{ 0 };
    Volume bidQuantity_{ 0 };
    Price askPrice_{ 0 };
    Volume askQuantity_{ 0 };

    bool HasBid() const { return bidQuantity_ > 0; }
    bool HasAsk() const { return askQuantity_ > 0; }

    friend bool operator==(const TopOfBook&, const TopOfBook&) = default;
};

} // namespace ob
