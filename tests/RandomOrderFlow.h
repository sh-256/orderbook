#pragma once

#include <cstdint>
#include <random>
#include <variant>

#include "orderbook/OrderType.h"
#include "orderbook/Side.h"
#include "orderbook/Usings.h"

namespace ob::test
{

struct AddOp { OrderType type_; OrderId id_; Side side_; Price price_; Quantity quantity_; };
struct CancelOp { OrderId id_; };
struct ModifyOp { OrderId id_; Side side_; Price price_; Quantity quantity_; };
struct ReduceOp { OrderId id_; Quantity quantity_; };
struct PruneOp { };
struct HaltOp { bool halted_; };
using Op = std::variant<AddOp, CancelOp, ModifyOp, ReduceOp, PruneOp, HaltOp>;

struct FlowConfig
{
    Price midPrice_{ 1000 };
    Price halfRange_{ 10 };    // limit prices drawn from mid +/- halfRange
    OrderId idRange_{ 400 };   // small, so IDs collide and get reused
    Quantity maxQuantity_{ 20 };
};

// Random but adversarial order flow: narrow price range (lots of crossing), every order type,
// colliding IDs, invalid quantities/prices now and then, and cancels/modifies of unknown IDs.
class RandomOrderFlow
{
public:
    RandomOrderFlow(std::uint64_t seed, FlowConfig config) : rng_{ seed }, config_{ config } { }

    Op Next()
    {
        const int kind = Uniform(0, 99);
        if (kind < 55)
        {
            static constexpr OrderType kTypes[] = {
                OrderType::GoodTillCancel, OrderType::GoodTillCancel, OrderType::GoodTillCancel,
                OrderType::GoodForDay, OrderType::FillAndKill, OrderType::FillOrKill, OrderType::Market };
            const OrderType type = kTypes[Uniform(0, 6)];
            return AddOp{ type, Id(), RandomSide(), RandomPrice(), RandomQuantity() };
        }
        if (kind < 75)
            return CancelOp{ Id() };
        if (kind < 90)
            return ModifyOp{ Id(), RandomSide(), RandomPrice(), RandomQuantity() };
        if (kind < 99)
            return ReduceOp{ Id(), RandomQuantity() };
        if (Uniform(0, 1) == 0)
            return PruneOp{};
        // Halts are short: resume with high probability so most of the flow still matches.
        halted_ = !halted_ && Uniform(0, 3) == 0;
        return HaltOp{ halted_ };
    }

private:
    std::mt19937_64 rng_;
    FlowConfig config_;
    bool halted_{ false };

    int Uniform(int lo, int hi) { return std::uniform_int_distribution<int>{ lo, hi }(rng_); }
    OrderId Id() { return std::uniform_int_distribution<OrderId>{ 1, config_.idRange_ }(rng_); }
    Side RandomSide() { return Uniform(0, 1) ? Side::Buy : Side::Sell; }

    Price RandomPrice()
    {
        if (Uniform(0, 199) == 0)
            return 0;  // invalid limit price
        return config_.midPrice_ + std::uniform_int_distribution<Price>{ -config_.halfRange_, config_.halfRange_ }(rng_);
    }

    Quantity RandomQuantity()
    {
        if (Uniform(0, 199) == 0)
            return 0;  // invalid quantity
        return Uniform(1, config_.maxQuantity_);
    }
};

} // namespace ob::test
