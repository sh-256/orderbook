// Checks that the Liquibook adapter used in the benchmarks really performs the same matching
// as our engines, so the head-to-head numbers compare equal work. Random flow restricted to
// the features both sides model identically: unique IDs, GoodTillCancel, FillAndKill and
// Market orders, and cancels.

#include <gtest/gtest.h>

#include <random>

#include "../bench/Engines.h"
#include "ReferenceOrderbook.h"

namespace ob::test
{
namespace
{

using bench::BenchOp;
using bench::OpKind;

class LiquibookConformance : public ::testing::TestWithParam<std::uint64_t> { };

TEST_P(LiquibookConformance, MatchesReferenceOnSharedFeatures)
{
    constexpr std::size_t kOps = 20'000;
    bench::Workload storage{ {}, kOps + 1 };
    bench::LiquibookEngine liquibook{ storage };
    Trades liquibookTrades;
    liquibook.book_.trades_ = &liquibookTrades;
    ReferenceOrderbook reference;

    std::mt19937_64 rng{ GetParam() };
    const auto uniform = [&](int lo, int hi) { return std::uniform_int_distribution<int>{ lo, hi }(rng); };
    OrderId nextId = 1;
    std::size_t totalTrades = 0;

    for (std::size_t i = 0; i < kOps; ++i)
    {
        BenchOp op{};
        if (uniform(0, 9) < 7 || nextId < 10)
        {
            const int t = uniform(0, 9);
            const OrderType type = t < 7 ? OrderType::GoodTillCancel : t < 9 ? OrderType::FillAndKill : OrderType::Market;
            op = BenchOp{ OpKind::Add, type, uniform(0, 1) ? Side::Buy : Side::Sell, nextId++,
                type == OrderType::Market ? 0 : 1000 + uniform(-10, 10), uniform(1, 20) };
        }
        else
        {
            op = BenchOp{ OpKind::Cancel, OrderType::GoodTillCancel, Side::Buy,
                static_cast<OrderId>(uniform(1, static_cast<int>(nextId - 1))), 0, 0 };
        }

        liquibookTrades.clear();
        liquibook.Apply(op);
        Trades expected;
        if (op.kind_ == OpKind::Add)
            expected = reference.AddOrder(op.type_, op.id_, op.side_, op.price_, op.quantity_);
        else
            reference.CancelOrder(op.id_);
        totalTrades += expected.size();

        ASSERT_EQ(liquibookTrades, expected) << "seed " << GetParam() << ", step " << i;
    }
    EXPECT_GT(totalTrades, kOps / 10);
}

INSTANTIATE_TEST_SUITE_P(Seeds, LiquibookConformance, ::testing::Range<std::uint64_t>(1, 6));

} // namespace
} // namespace ob::test
