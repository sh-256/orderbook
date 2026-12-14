#pragma once

#include <cstdint>

namespace ob
{

enum class OrderType : std::uint8_t
{
    // Rests on the book until filled or cancelled.
    GoodTillCancel,
    // Matches what it can immediately; the remainder is cancelled.
    // Rejected if nothing on the other side can match it.
    FillAndKill,
    // Fills completely and immediately, or is rejected without trading.
    FillOrKill,
    // Like GoodTillCancel, but removed by PruneGoodForDayOrders() at the end of the session.
    GoodForDay,
    // Matches against any price; the remainder is cancelled.
    // Rejected if the other side of the book is empty. The price field is ignored.
    Market,
};

// Whether an unfilled remainder of this order type stays on the book.
constexpr bool Rests(OrderType type)
{
    return type == OrderType::GoodTillCancel || type == OrderType::GoodForDay;
}

} // namespace ob
