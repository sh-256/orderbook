#pragma once

#include <cstdint>
#include <vector>

namespace ob
{

// Prices are integer ticks. With NASDAQ ITCH data one tick is $0.0001,
// so a 32-bit price would overflow above ~$214k; 64 bits removes the limit.
using Price = std::int64_t;
using Quantity = std::int32_t;
// Sum of many quantities (a whole price level), so it gets the wider type.
using Volume = std::int64_t;
using OrderId = std::uint64_t;
using OrderIds = std::vector<OrderId>;

} // namespace ob
