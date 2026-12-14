#include <gtest/gtest.h>

#include <cstdint>
#include <thread>

#include "orderbook/SpscQueue.h"

namespace ob::test
{
namespace
{

TEST(SpscQueue, FifoFullAndEmpty)
{
    SpscQueue<int, 4> queue;
    int out = 0;
    EXPECT_FALSE(queue.TryPop(out));
    for (int i = 0; i < 4; ++i)
        EXPECT_TRUE(queue.TryPush(i));
    EXPECT_FALSE(queue.TryPush(99)) << "full";
    EXPECT_EQ(queue.SizeApprox(), 4u);
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(queue.TryPop(out));
        EXPECT_EQ(out, i);
    }
    EXPECT_FALSE(queue.TryPop(out));
}

TEST(SpscQueue, WrapsAroundManyTimes)
{
    SpscQueue<std::uint64_t, 8> queue;
    std::uint64_t out = 0;
    for (std::uint64_t i = 0; i < 1000; ++i)
    {
        ASSERT_TRUE(queue.TryPush(i));
        ASSERT_TRUE(queue.TryPush(i + 1'000'000));
        ASSERT_TRUE(queue.TryPop(out));
        ASSERT_EQ(out, i);
        ASSERT_TRUE(queue.TryPop(out));
        ASSERT_EQ(out, i + 1'000'000);
    }
}

// Two threads, a small queue (so it is constantly full or empty) and ten million items:
// every item must arrive exactly once and in order.
TEST(SpscQueue, TwoThreadStress)
{
    constexpr std::uint64_t kItems = 10'000'000;
    SpscQueue<std::uint64_t, 64> queue;

    std::thread producer([&]
    {
        for (std::uint64_t i = 0; i < kItems; ++i)
        {
            while (!queue.TryPush(i))
                CpuRelax();
        }
    });

    std::uint64_t expected = 0;
    std::uint64_t value = 0;
    while (expected < kItems)
    {
        if (!queue.TryPop(value))
        {
            CpuRelax();
            continue;
        }
        ASSERT_EQ(value, expected);
        ++expected;
    }
    producer.join();
    EXPECT_FALSE(queue.TryPop(value));
}

} // namespace
} // namespace ob::test
