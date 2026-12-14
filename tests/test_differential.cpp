// Randomised differential testing: run the same long random order flow through an
// optimised book and through ReferenceOrderbook, and require identical trades, return
// values and depth after every single operation.

#include <gtest/gtest.h>

#include <format>
#include <string>

#include "BookAdapter.h"
#include "RandomOrderFlow.h"
#include "ReferenceOrderbook.h"
#include "orderbook/FastOrderbook.h"
#include "orderbook/Orderbook.h"

namespace ob::test
{
namespace
{

std::string Describe(const Op& op)
{
    return std::visit([](const auto& o) -> std::string
    {
        using T = std::decay_t<decltype(o)>;
        if constexpr (std::is_same_v<T, AddOp>)
            return std::format("Add(type={}, id={}, side={}, price={}, qty={})",
                static_cast<int>(o.type_), o.id_, static_cast<int>(o.side_), o.price_, o.quantity_);
        else if constexpr (std::is_same_v<T, CancelOp>)
            return std::format("Cancel(id={})", o.id_);
        else if constexpr (std::is_same_v<T, ModifyOp>)
            return std::format("Modify(id={}, side={}, price={}, qty={})",
                o.id_, static_cast<int>(o.side_), o.price_, o.quantity_);
        else if constexpr (std::is_same_v<T, ReduceOp>)
            return std::format("Reduce(id={}, qty={})", o.id_, o.quantity_);
        else if constexpr (std::is_same_v<T, HaltOp>)
            return std::format("Halt({})", o.halted_);
        else
            return "Prune()";
    }, op);
}

// Applies one operation; returns trades plus the bool/size result folded into a string so
// that every observable effect is compared.
template <typename Book>
std::pair<Trades, std::size_t> Apply(BookAdapter<Book>& book, const Op& op)
{
    return std::visit([&](const auto& o) -> std::pair<Trades, std::size_t>
    {
        using T = std::decay_t<decltype(o)>;
        if constexpr (std::is_same_v<T, AddOp>)
            return { book.Add(o.type_, o.id_, o.side_, o.price_, o.quantity_), 0 };
        else if constexpr (std::is_same_v<T, CancelOp>)
            return { {}, book.Cancel(o.id_) };
        else if constexpr (std::is_same_v<T, ModifyOp>)
            return { book.Modify(o.id_, o.side_, o.price_, o.quantity_), 0 };
        else if constexpr (std::is_same_v<T, ReduceOp>)
            return { {}, book.Reduce(o.id_, o.quantity_) };
        else if constexpr (std::is_same_v<T, HaltOp>)
        {
            book.Halt(o.halted_);
            return { {}, 0 };
        }
        else
            return { {}, book.Prune() };
    }, op);
}

template <typename Book, typename Expected>
void RunDifferential(std::uint64_t seed, FlowConfig config, int operations)
{
    BookAdapter<Book> actual;
    BookAdapter<Expected> expected;
    RandomOrderFlow flow{ seed, config };
    std::size_t trades = 0;

    for (int i = 0; i < operations; ++i)
    {
        const Op op = flow.Next();
        const auto got = Apply(actual, op);
        const auto want = Apply(expected, op);
        trades += want.first.size();

        ASSERT_EQ(got, want) << "seed " << seed << ", step " << i << ": " << Describe(op);
        ASSERT_EQ(actual.Size(), expected.Size()) << "seed " << seed << ", step " << i << ": " << Describe(op);
        ASSERT_EQ(actual.Depth(), expected.Depth()) << "seed " << seed << ", step " << i << ": " << Describe(op);
        ASSERT_EQ(actual.Top(), expected.Top()) << "seed " << seed << ", step " << i << ": " << Describe(op);
    }

    // Guard against a generator that never exercises matching.
    EXPECT_GT(trades, static_cast<std::size_t>(operations / 20));
}

class Differential : public ::testing::TestWithParam<std::uint64_t> { };

// Tight range: few levels, constant crossing.
TEST_P(Differential, BaselineMatchesReference)
{
    RunDifferential<Orderbook, ReferenceOrderbook>(GetParam(), FlowConfig{}, 20'000);
}

TEST_P(Differential, FastMatchesReference)
{
    RunDifferential<FastOrderbook, ReferenceOrderbook>(GetParam(), FlowConfig{}, 20'000);
}

// Wide range: many sparse levels, so FastOrderbook takes its binary-search path.
TEST_P(Differential, FastMatchesReferenceWideBook)
{
    RunDifferential<FastOrderbook, ReferenceOrderbook>(GetParam(),
        FlowConfig{ .midPrice_ = 10'000, .halfRange_ = 400, .idRange_ = 2'000, .maxQuantity_ = 50 }, 20'000);
}

INSTANTIATE_TEST_SUITE_P(Seeds, Differential, ::testing::Range<std::uint64_t>(1, 21));

// Longer run with a bigger book: the two optimised books against each other
// (the reference is too slow at this size).
TEST(DifferentialLong, FastMatchesBaselineMillionOps)
{
    RunDifferential<FastOrderbook, Orderbook>(12345,
        FlowConfig{ .midPrice_ = 50'000, .halfRange_ = 200, .idRange_ = 50'000, .maxQuantity_ = 100 }, 1'000'000);
}

} // namespace
} // namespace ob::test
