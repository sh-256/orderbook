#include <gtest/gtest.h>

#include <random>
#include <unordered_map>

#include "orderbook/OrderIdMap.h"

namespace ob::test
{
namespace
{

TEST(OrderIdMap, BasicOperations)
{
    OrderIdMap map{ 4 };
    EXPECT_EQ(map.Size(), 0u);
    EXPECT_EQ(map.Find(7), OrderIdMap::kNotFound);
    EXPECT_TRUE(map.Insert(7, 70));
    EXPECT_FALSE(map.Insert(7, 71));
    EXPECT_EQ(map.Find(7), 70u);
    EXPECT_TRUE(map.Contains(7));
    EXPECT_TRUE(map.Erase(7));
    EXPECT_FALSE(map.Erase(7));
    EXPECT_EQ(map.Size(), 0u);
}

TEST(OrderIdMap, ZeroAndMaxKeysAreOrdinaryKeys)
{
    OrderIdMap map;
    EXPECT_TRUE(map.Insert(0, 1));
    EXPECT_TRUE(map.Insert(UINT64_MAX, 2));
    EXPECT_EQ(map.Find(0), 1u);
    EXPECT_EQ(map.Find(UINT64_MAX), 2u);
}

TEST(OrderIdMap, GrowsPastReservedCapacity)
{
    OrderIdMap map{ 1 };
    for (std::uint64_t key = 0; key < 100'000; ++key)
        ASSERT_TRUE(map.Insert(key * 3, static_cast<std::uint32_t>(key)));
    for (std::uint64_t key = 0; key < 100'000; ++key)
        ASSERT_EQ(map.Find(key * 3), key);
    EXPECT_EQ(map.Find(1), OrderIdMap::kNotFound);
}

TEST(OrderIdMap, ReserveAvoidsRehash)
{
    OrderIdMap map{ 1000 };
    const std::size_t capacity = map.Capacity();
    for (std::uint64_t key = 0; key < 1000; ++key)
        map.Insert(key, 0);
    EXPECT_EQ(map.Capacity(), capacity);
}

// Random churn against std::unordered_map. Keys come from a small range so the same
// keys are inserted and erased over and over, which stresses backward-shift deletion.
class OrderIdMapRandom : public ::testing::TestWithParam<std::uint64_t> { };

TEST_P(OrderIdMapRandom, MatchesUnorderedMap)
{
    std::mt19937_64 rng{ GetParam() };
    const std::uint64_t keySpace = 1 + GetParam() * 997;
    // Mix sequential, strided and fully random keys.
    const auto key = [&]() -> std::uint64_t
    {
        const std::uint64_t k = rng() % keySpace;
        switch (GetParam() % 3)
        {
        case 0: return k;
        case 1: return k << 32;
        default: return k * 0x1234'5678'9ABCull;
        }
    };

    OrderIdMap map{ 8 };
    std::unordered_map<std::uint64_t, std::uint32_t> expected;
    for (int i = 0; i < 200'000; ++i)
    {
        const std::uint64_t k = key();
        switch (rng() % 3)
        {
        case 0:
        {
            const auto value = static_cast<std::uint32_t>(rng() % 1'000'000);
            ASSERT_EQ(map.Insert(k, value), expected.emplace(k, value).second);
            break;
        }
        case 1:
            ASSERT_EQ(map.Erase(k), expected.erase(k) == 1);
            break;
        default:
        {
            const auto it = expected.find(k);
            ASSERT_EQ(map.Find(k), it == expected.end() ? OrderIdMap::kNotFound : it->second);
        }
        }
        ASSERT_EQ(map.Size(), expected.size());
    }
    for (const auto& [k, v] : expected)
        ASSERT_EQ(map.Find(k), v);
}

INSTANTIATE_TEST_SUITE_P(Seeds, OrderIdMapRandom, ::testing::Range<std::uint64_t>(1, 13));

} // namespace
} // namespace ob::test
