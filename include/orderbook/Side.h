#pragma once

#include <cstdint>

namespace ob
{

enum class Side : std::uint8_t
{
    Buy,
    Sell,
};

constexpr Side Opposite(Side side)
{
    return side == Side::Buy ? Side::Sell : Side::Buy;
}

} // namespace ob
