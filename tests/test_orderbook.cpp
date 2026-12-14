#include <gtest/gtest.h>

#include "BookAdapter.h"
#include "ReferenceOrderbook.h"
#include "orderbook/FastOrderbook.h"
#include "orderbook/Orderbook.h"

namespace ob::test
{
namespace
{

constexpr auto GTC = OrderType::GoodTillCancel;
constexpr auto FAK = OrderType::FillAndKill;
constexpr auto FOK = OrderType::FillOrKill;
constexpr auto GFD = OrderType::GoodForDay;
constexpr auto MKT = OrderType::Market;
constexpr auto Buy = Side::Buy;
constexpr auto Sell = Side::Sell;

Trade T(OrderId bid, OrderId ask, Price price, Quantity quantity)
{
    return Trade{ TradeInfo{ bid, price, quantity }, TradeInfo{ ask, price, quantity } };
}

OrderbookLevelInfos Depth(LevelInfos bids, LevelInfos asks)
{
    return OrderbookLevelInfos{ std::move(bids), std::move(asks) };
}

template <typename Book>
class OrderbookTest : public ::testing::Test
{
protected:
    BookAdapter<Book> b_;
};

using Books = ::testing::Types<Orderbook, FastOrderbook, ReferenceOrderbook>;

class BookNames
{
public:
    template <typename T>
    static std::string GetName(int)
    {
        if constexpr (std::is_same_v<T, Orderbook>) return "Baseline";
        else if constexpr (std::is_same_v<T, FastOrderbook>) return "Fast";
        else return "Reference";
    }
};

TYPED_TEST_SUITE(OrderbookTest, Books, BookNames);

TYPED_TEST(OrderbookTest, EmptyBook)
{
    EXPECT_EQ(this->b_.Size(), 0u);
    EXPECT_EQ(this->b_.Depth(), Depth({}, {}));
    EXPECT_FALSE(this->b_.Top().HasBid());
    EXPECT_FALSE(this->b_.Top().HasAsk());
}

TYPED_TEST(OrderbookTest, RestingOrdersAggregateByLevelBestFirst)
{
    auto& b = this->b_;
    EXPECT_TRUE(b.Add(GTC, 1, Buy, 99, 10).empty());
    EXPECT_TRUE(b.Add(GTC, 2, Buy, 100, 5).empty());
    EXPECT_TRUE(b.Add(GTC, 3, Buy, 99, 7).empty());
    EXPECT_TRUE(b.Add(GTC, 4, Sell, 102, 3).empty());
    EXPECT_TRUE(b.Add(GTC, 5, Sell, 101, 4).empty());

    EXPECT_EQ(b.Size(), 5u);
    EXPECT_EQ(b.Depth(), Depth({ { 100, 5 }, { 99, 17 } }, { { 101, 4 }, { 102, 3 } }));
    EXPECT_EQ(b.Top(), (TopOfBook{ 100, 5, 101, 4 }));
}

TYPED_TEST(OrderbookTest, FullFillRemovesBothOrders)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 10);
    EXPECT_EQ(b.Add(GTC, 2, Buy, 100, 10), Trades{ T(2, 1, 100, 10) });
    EXPECT_EQ(b.Size(), 0u);
    EXPECT_EQ(b.Depth(), Depth({}, {}));
}

TYPED_TEST(OrderbookTest, IncomingRemainderRests)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 4);
    EXPECT_EQ(b.Add(GTC, 2, Buy, 101, 10), Trades{ T(2, 1, 100, 4) });
    EXPECT_EQ(b.Depth(), Depth({ { 101, 6 } }, {}));
}

TYPED_TEST(OrderbookTest, RestingRemainderKeepsPriority)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 10);
    b.Add(GTC, 2, Sell, 100, 10);
    EXPECT_EQ(b.Add(GTC, 3, Buy, 100, 4), Trades{ T(3, 1, 100, 4) });
    EXPECT_EQ(b.Add(GTC, 4, Buy, 100, 8), (Trades{ T(4, 1, 100, 6), T(4, 2, 100, 2) }));
}

TYPED_TEST(OrderbookTest, TradesAtRestingPrice)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 105, 5);
    EXPECT_EQ(b.Add(GTC, 2, Sell, 100, 5), Trades{ T(1, 2, 105, 5) });
}

TYPED_TEST(OrderbookTest, PriceThenTimePriorityAcrossLevels)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 101, 5);
    b.Add(GTC, 2, Sell, 100, 5);
    b.Add(GTC, 3, Sell, 101, 5);
    b.Add(GTC, 4, Sell, 102, 5);
    EXPECT_EQ(b.Add(GTC, 5, Buy, 101, 12),
        (Trades{ T(5, 2, 100, 5), T(5, 1, 101, 5), T(5, 3, 101, 2) }));
    EXPECT_EQ(b.Depth(), Depth({}, { { 101, 3 }, { 102, 5 } }));
}

TYPED_TEST(OrderbookTest, SellSweepsBidsFromHighest)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 98, 5);
    b.Add(GTC, 2, Buy, 100, 5);
    b.Add(GTC, 3, Buy, 99, 5);
    EXPECT_EQ(b.Add(GTC, 4, Sell, 99, 20), (Trades{ T(2, 4, 100, 5), T(3, 4, 99, 5) }));
    EXPECT_EQ(b.Depth(), Depth({ { 98, 5 } }, { { 99, 10 } }));
}

TYPED_TEST(OrderbookTest, NoTradeWhenPricesDoNotCross)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 101, 5);
    EXPECT_TRUE(b.Add(GTC, 2, Buy, 100, 5).empty());
    EXPECT_EQ(b.Size(), 2u);
}

TYPED_TEST(OrderbookTest, RejectsInvalidOrders)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 100, 5);
    EXPECT_TRUE(b.Add(GTC, 1, Sell, 100, 5).empty()) << "duplicate ID";
    EXPECT_TRUE(b.Add(GTC, 2, Sell, 100, 0).empty()) << "zero quantity";
    EXPECT_TRUE(b.Add(GTC, 3, Sell, 100, -4).empty()) << "negative quantity";
    EXPECT_TRUE(b.Add(GTC, 4, Sell, 0, 5).empty()) << "zero price";
    EXPECT_TRUE(b.Add(GFD, 5, Sell, -1, 5).empty()) << "negative price";
    EXPECT_EQ(b.Size(), 1u);
    EXPECT_EQ(b.Depth(), Depth({ { 100, 5 } }, {}));
}

TYPED_TEST(OrderbookTest, IdCanBeReusedAfterOrderLeavesBook)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 100, 5);
    b.Add(GTC, 2, Sell, 100, 5);
    EXPECT_TRUE(b.Add(GTC, 1, Buy, 90, 5).empty());
    EXPECT_TRUE(b.Cancel(1));
    EXPECT_TRUE(b.Add(GTC, 1, Buy, 80, 5).empty());
    EXPECT_EQ(b.Depth(), Depth({ { 80, 5 } }, {}));
}

TYPED_TEST(OrderbookTest, Cancel)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 100, 5);
    b.Add(GTC, 2, Buy, 100, 6);
    b.Add(GTC, 3, Buy, 99, 7);
    EXPECT_TRUE(b.Cancel(1));
    EXPECT_FALSE(b.Cancel(1));
    EXPECT_FALSE(b.Cancel(42));
    EXPECT_EQ(b.Depth(), Depth({ { 100, 6 }, { 99, 7 } }, {}));
    EXPECT_TRUE(b.Cancel(3));
    EXPECT_EQ(b.Depth(), Depth({ { 100, 6 } }, {}));
}

TYPED_TEST(OrderbookTest, CancelMiddleOfQueueKeepsOrderOfOthers)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 1);
    b.Add(GTC, 2, Sell, 100, 1);
    b.Add(GTC, 3, Sell, 100, 1);
    EXPECT_TRUE(b.Cancel(2));
    EXPECT_EQ(b.Add(GTC, 4, Buy, 100, 2), (Trades{ T(4, 1, 100, 1), T(4, 3, 100, 1) }));
}

TYPED_TEST(OrderbookTest, FillAndKillRejectedWithoutCross)
{
    auto& b = this->b_;
    EXPECT_TRUE(b.Add(FAK, 1, Buy, 100, 5).empty());
    b.Add(GTC, 2, Sell, 101, 5);
    EXPECT_TRUE(b.Add(FAK, 3, Buy, 100, 5).empty());
    EXPECT_EQ(b.Size(), 1u);
}

TYPED_TEST(OrderbookTest, FillAndKillRemainderIsCancelled)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 3);
    b.Add(GTC, 2, Sell, 102, 3);
    EXPECT_EQ(b.Add(FAK, 3, Buy, 101, 10), Trades{ T(3, 1, 100, 3) });
    EXPECT_EQ(b.Depth(), Depth({}, { { 102, 3 } }));
}

TYPED_TEST(OrderbookTest, FillOrKillNeedsFullQuantityWithinLimit)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 3);
    b.Add(GTC, 2, Sell, 101, 3);
    b.Add(GTC, 3, Sell, 103, 100);
    EXPECT_TRUE(b.Add(FOK, 4, Buy, 101, 7).empty()) << "only 6 available at or below 101";
    EXPECT_EQ(b.Size(), 3u);
    EXPECT_EQ(b.Add(FOK, 5, Buy, 101, 6), (Trades{ T(5, 1, 100, 3), T(5, 2, 101, 3) }));
    EXPECT_EQ(b.Depth(), Depth({}, { { 103, 100 } }));
}

TYPED_TEST(OrderbookTest, FillOrKillSell)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 100, 5);
    EXPECT_TRUE(b.Add(FOK, 2, Sell, 100, 6).empty());
    EXPECT_EQ(b.Add(FOK, 3, Sell, 99, 5), Trades{ T(1, 3, 100, 5) });
}

TYPED_TEST(OrderbookTest, MarketOrderSweepsAndNeverRests)
{
    auto& b = this->b_;
    EXPECT_TRUE(b.Add(MKT, 1, Buy, 0, 5).empty()) << "nothing to match";
    EXPECT_EQ(b.Size(), 0u);

    b.Add(GTC, 2, Sell, 100, 2);
    b.Add(GTC, 3, Sell, 500, 2);
    EXPECT_EQ(b.Add(MKT, 4, Buy, 0, 10), (Trades{ T(4, 2, 100, 2), T(4, 3, 500, 2) }));
    EXPECT_EQ(b.Size(), 0u);
}

TYPED_TEST(OrderbookTest, MarketSell)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 100, 2);
    b.Add(GTC, 2, Buy, 1, 5);
    EXPECT_EQ(b.Add(MKT, 3, Sell, 0, 3), (Trades{ T(1, 3, 100, 2), T(2, 3, 1, 1) }));
    EXPECT_EQ(b.Depth(), Depth({ { 1, 4 } }, {}));
}

TYPED_TEST(OrderbookTest, GoodForDayPrunedAtEndOfDay)
{
    auto& b = this->b_;
    b.Add(GFD, 1, Buy, 100, 5);
    b.Add(GTC, 2, Buy, 100, 5);
    b.Add(GFD, 3, Sell, 105, 5);
    EXPECT_EQ(b.Prune(), 2u);
    EXPECT_EQ(b.Size(), 1u);
    EXPECT_EQ(b.Depth(), Depth({ { 100, 5 } }, {}));
    EXPECT_EQ(b.Prune(), 0u);
}

TYPED_TEST(OrderbookTest, ModifyReduceAtSamePriceKeepsPriority)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 10);
    b.Add(GTC, 2, Sell, 100, 10);
    EXPECT_TRUE(b.Modify(1, Sell, 100, 4).empty());
    EXPECT_EQ(b.Depth(), Depth({}, { { 100, 14 } }));
    EXPECT_EQ(b.Add(GTC, 3, Buy, 100, 5), (Trades{ T(3, 1, 100, 4), T(3, 2, 100, 1) }));
}

TYPED_TEST(OrderbookTest, ModifyIncreaseLosesPriority)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 10);
    b.Add(GTC, 2, Sell, 100, 10);
    EXPECT_TRUE(b.Modify(1, Sell, 100, 11).empty());
    EXPECT_EQ(b.Add(GTC, 3, Buy, 100, 5), Trades{ T(3, 2, 100, 5) });
}

TYPED_TEST(OrderbookTest, ModifyPriceCanTrade)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 102, 10);
    b.Add(GTC, 2, Buy, 100, 4);
    EXPECT_EQ(b.Modify(2, Buy, 103, 4), Trades{ T(2, 1, 102, 4) });
    EXPECT_EQ(b.Depth(), Depth({}, { { 102, 6 } }));
}

TYPED_TEST(OrderbookTest, ModifyRejectsBadRequests)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Buy, 100, 10);
    EXPECT_TRUE(b.Modify(2, Buy, 100, 5).empty()) << "unknown ID";
    EXPECT_TRUE(b.Modify(1, Sell, 100, 5).empty()) << "side change";
    EXPECT_TRUE(b.Modify(1, Buy, 100, 0).empty()) << "zero quantity";
    EXPECT_TRUE(b.Modify(1, Buy, 0, 5).empty()) << "zero price";
    EXPECT_EQ(b.Depth(), Depth({ { 100, 10 } }, {}));
}

TYPED_TEST(OrderbookTest, ModifyKeepsOrderType)
{
    auto& b = this->b_;
    b.Add(GFD, 1, Buy, 100, 10);
    b.Modify(1, Buy, 101, 10);
    EXPECT_EQ(b.Prune(), 1u);
    EXPECT_EQ(b.Size(), 0u);
}

TYPED_TEST(OrderbookTest, ReduceOrder)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 10);
    b.Add(GTC, 2, Sell, 100, 10);
    EXPECT_FALSE(b.Reduce(3, 1)) << "unknown ID";
    EXPECT_FALSE(b.Reduce(1, 11)) << "more than open";
    EXPECT_FALSE(b.Reduce(1, 0));
    EXPECT_TRUE(b.Reduce(1, 7));
    EXPECT_EQ(b.Depth(), Depth({}, { { 100, 13 } }));
    EXPECT_EQ(b.Add(GTC, 3, Buy, 100, 4), (Trades{ T(3, 1, 100, 3), T(3, 2, 100, 1) }));
    EXPECT_TRUE(b.Reduce(2, 9));
    EXPECT_EQ(b.Size(), 0u);
}

TYPED_TEST(OrderbookTest, HaltedBookRestsWithoutMatching)
{
    auto& b = this->b_;
    b.Add(GTC, 1, Sell, 100, 5);
    b.Halt(true);
    EXPECT_TRUE(b.Add(GTC, 2, Buy, 101, 3).empty()) << "crosses, but must not trade while halted";
    EXPECT_TRUE(b.Add(FAK, 3, Buy, 101, 3).empty());
    EXPECT_TRUE(b.Add(FOK, 4, Buy, 101, 3).empty());
    EXPECT_TRUE(b.Add(MKT, 5, Buy, 0, 3).empty());
    EXPECT_TRUE(b.Modify(2, Buy, 102, 3).empty()) << "re-priced order still must not trade";
    EXPECT_EQ(b.Size(), 2u);
    EXPECT_EQ(b.Depth(), Depth({ { 102, 3 } }, { { 100, 5 } })) << "book is crossed";

    b.Halt(false);
    EXPECT_EQ(b.Add(GTC, 6, Buy, 100, 2), Trades{ T(6, 1, 100, 2) });
    EXPECT_TRUE(b.Reduce(2, 3)) << "the halt cross arrives as executions";
    EXPECT_EQ(b.Depth(), Depth({}, { { 100, 3 } }));
}

} // namespace
} // namespace ob::test
