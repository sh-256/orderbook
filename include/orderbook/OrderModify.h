#pragma once

#include <memory>

#include "Order.h"
#include "OrderType.h"
#include "Side.h"
#include "Usings.h"

namespace ob
{

// Request to change a resting order's price and/or quantity.
// Lowering the quantity at the same price keeps the order's place in the queue;
// any other change is a cancel-replace and sends it to the back of its new level.
class OrderModify
{
public:
    OrderModify(OrderId orderId, Side side, Price price, Quantity quantity)
        : orderId_{ orderId }
        , price_{ price }
        , side_{ side }
        , quantity_{ quantity }
    { }

    OrderId GetOrderId() const { return orderId_; }
    Price GetPrice() const { return price_; }
    Side GetSide() const { return side_; }
    Quantity GetQuantity() const { return quantity_; }

    OrderPointer ToOrderPointer(OrderType type) const
    {
        return std::make_shared<Order>(type, GetOrderId(), GetSide(), GetPrice(), GetQuantity());
    }

private:
    OrderId orderId_;
    Price price_;
    Side side_;
    Quantity quantity_;
};

} // namespace ob
