#pragma once

#include <format>
#include <list>
#include <memory>
#include <stdexcept>

#include "OrderType.h"
#include "Side.h"
#include "Usings.h"

namespace ob
{

class Order
{
public:
    Order(OrderType orderType, OrderId orderId, Side side, Price price, Quantity quantity)
        : orderType_{ orderType }
        , orderId_{ orderId }
        , side_{ side }
        , price_{ price }
        , initialQuantity_{ quantity }
        , remainingQuantity_{ quantity }
    { }

    OrderId GetOrderId() const { return orderId_; }
    Side GetSide() const { return side_; }
    Price GetPrice() const { return price_; }
    OrderType GetOrderType() const { return orderType_; }
    Quantity GetInitialQuantity() const { return initialQuantity_; }
    Quantity GetRemainingQuantity() const { return remainingQuantity_; }
    Quantity GetFilledQuantity() const { return GetInitialQuantity() - GetRemainingQuantity(); }
    bool IsFilled() const { return GetRemainingQuantity() == 0; }

    void Fill(Quantity quantity)
    {
        if (quantity > GetRemainingQuantity())
            throw std::logic_error(std::format(
                "Order ({}) cannot be filled for more than its remaining quantity.", GetOrderId()));

        remainingQuantity_ -= quantity;
    }

    // Shrinks the open quantity without a fill (a partial cancel). The order keeps its queue position.
    void ReduceTo(Quantity quantity)
    {
        if (quantity <= 0 || quantity > GetRemainingQuantity())
            throw std::logic_error(std::format(
                "Order ({}) can only be reduced to a quantity in (0, remaining].", GetOrderId()));

        initialQuantity_ -= remainingQuantity_ - quantity;
        remainingQuantity_ = quantity;
    }

private:
    OrderType orderType_;
    OrderId orderId_;
    Side side_;
    Price price_;
    Quantity initialQuantity_;
    Quantity remainingQuantity_;
};

using OrderPointer = std::shared_ptr<Order>;
using OrderPointers = std::list<OrderPointer>;

} // namespace ob
