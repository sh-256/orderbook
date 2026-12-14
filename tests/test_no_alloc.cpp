// Proves the "no allocation on the hot path" claim: this executable replaces the global
// operator new with a counting one, then runs a million random operations through a
// FastOrderbook whose capacity was reserved up front. Built as its own test binary so the
// replacement does not affect the other tests.

#include <gtest/gtest.h>

#include <cstdlib>
#include <new>
#include <vector>

#include "RandomOrderFlow.h"
#include "orderbook/FastOrderbook.h"
#include "orderbook/Orderbook.h"

namespace
{
bool g_counting = false;
std::size_t g_allocations = 0;
} // namespace

void* operator new(std::size_t size)
{
    if (g_counting)
        ++g_allocations;
    if (void* p = std::malloc(size == 0 ? 1 : size))
        return p;
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace ob::test
{
namespace
{

class AllocationCounter
{
public:
    AllocationCounter() { g_allocations = 0; g_counting = true; }
    ~AllocationCounter() { g_counting = false; }
    std::size_t Count() const { return g_allocations; }
};

const FlowConfig kFlow{ .midPrice_ = 50'000, .halfRange_ = 200, .idRange_ = 50'000, .maxQuantity_ = 100 };

template <typename Book>
std::size_t CountAllocations(Book& book, int operations)
{
    RandomOrderFlow flow{ 7, kFlow };
    AllocationCounter counter;
    for (int i = 0; i < operations; ++i)
    {
        std::visit([&](const auto& o)
        {
            using T = std::decay_t<decltype(o)>;
            if constexpr (std::is_same_v<T, AddOp>)
                book.AddOrder(o.type_, o.id_, o.side_, o.price_, o.quantity_);
            else if constexpr (std::is_same_v<T, CancelOp>)
                book.CancelOrder(o.id_);
            else if constexpr (std::is_same_v<T, ModifyOp>)
                book.ModifyOrder(OrderModify{ o.id_, o.side_, o.price_, o.quantity_ });
            else if constexpr (std::is_same_v<T, ReduceOp>)
                book.ReduceOrder(o.id_, o.quantity_);
            else if constexpr (std::is_same_v<T, HaltOp>)
                book.SetHalted(o.halted_);
            // PruneOp skipped: end-of-day housekeeping, not hot path.
        }, flow.Next());
    }
    return counter.Count();
}

TEST(NoAllocation, CounterWorks)
{
    AllocationCounter counter;
    std::vector<int> v(10);
    EXPECT_GE(counter.Count(), 1u);
}

TEST(NoAllocation, FastOrderbookHotPathNeverAllocates)
{
    // Capacity covers the flow: at most 50k live IDs and 401 price levels per side.
    FastOrderbook book{ 1u << 16, 1u << 12 };
    EXPECT_EQ(CountAllocations(book, 1'000'000), 0u);
}

TEST(NoAllocation, BaselineAllocatesForComparison)
{
    Orderbook book;
    EXPECT_GT(CountAllocations(book, 100'000), 100'000u);
}

} // namespace
} // namespace ob::test
