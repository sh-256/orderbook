#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ob
{

// Open-addressing hash map from a 64-bit order ID to a 32-bit pool index.
//
// - Linear probing over one flat array of 16-byte slots, so a lookup is usually
//   a single cache line.
// - Fibonacci (multiplicative) hashing: exchange order IDs are often sequential,
//   and the top bits of id * 2^64/phi spread them evenly.
// - Backward-shift deletion instead of tombstones, so probe lengths do not decay
//   under the constant insert/erase churn of an order book.
// - Load factor capped at 1/2. Reserve() up front and the hot path never allocates.
class OrderIdMap
{
public:
    static constexpr std::uint32_t kNotFound = UINT32_MAX;

    explicit OrderIdMap(std::size_t expectedSize = 16) { Reserve(expectedSize); }

    std::size_t Size() const { return size_; }
    std::size_t Capacity() const { return slots_.size(); }

    // Makes room for `count` entries without rehashing.
    void Reserve(std::size_t count)
    {
        const std::size_t needed = std::bit_ceil(std::max<std::size_t>(count * 2, 16));
        if (needed > slots_.size())
            Rehash(needed);
    }

    std::uint32_t Find(std::uint64_t key) const
    {
        for (std::size_t i = Home(key);; i = (i + 1) & mask_)
        {
            const Slot& slot = slots_[i];
            if (slot.value_ == kNotFound)
                return kNotFound;
            if (slot.key_ == key)
                return slot.value_;
        }
    }

    bool Contains(std::uint64_t key) const { return Find(key) != kNotFound; }

    // Starts loading the key's home slot into cache, so a later Find/Insert/Erase on it
    // does not stall on memory. Used to overlap cache misses across a batch of messages.
    void Prefetch(std::uint64_t key) const
    {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(&slots_[Home(key)]);
#else
        (void)key;
#endif
    }

    // Returns false (and changes nothing) if the key is already present.
    // `value` must not be kNotFound.
    bool Insert(std::uint64_t key, std::uint32_t value)
    {
        if ((size_ + 1) * 2 > slots_.size())
            Rehash(slots_.size() * 2);

        for (std::size_t i = Home(key);; i = (i + 1) & mask_)
        {
            Slot& slot = slots_[i];
            if (slot.value_ == kNotFound)
            {
                slot = Slot{ key, value };
                ++size_;
                return true;
            }
            if (slot.key_ == key)
                return false;
        }
    }

    bool Erase(std::uint64_t key)
    {
        std::size_t hole = Home(key);
        for (;; hole = (hole + 1) & mask_)
        {
            if (slots_[hole].value_ == kNotFound)
                return false;
            if (slots_[hole].key_ == key)
                break;
        }

        // Backward-shift: pull later entries of the same probe run into the hole,
        // so every remaining key stays reachable from its home slot.
        for (std::size_t next = (hole + 1) & mask_; slots_[next].value_ != kNotFound; next = (next + 1) & mask_)
        {
            const std::size_t home = Home(slots_[next].key_);
            const std::size_t distanceFromHome = (next - home) & mask_;
            const std::size_t distanceFromHole = (next - hole) & mask_;
            if (distanceFromHome >= distanceFromHole)
            {
                slots_[hole] = slots_[next];
                hole = next;
            }
        }

        slots_[hole].value_ = kNotFound;
        --size_;
        return true;
    }

    void Clear()
    {
        for (Slot& slot : slots_)
            slot.value_ = kNotFound;
        size_ = 0;
    }

private:
    struct Slot
    {
        std::uint64_t key_{ 0 };
        std::uint32_t value_{ kNotFound };
    };

    std::vector<Slot> slots_;
    std::size_t mask_{ 0 };
    int shift_{ 64 };
    std::size_t size_{ 0 };

    std::size_t Home(std::uint64_t key) const
    {
        return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> shift_);
    }

    void Rehash(std::size_t newCapacity)
    {
        std::vector<Slot> old = std::move(slots_);
        slots_.assign(newCapacity, Slot{});
        mask_ = newCapacity - 1;
        shift_ = 64 - std::countr_zero(newCapacity);
        size_ = 0;
        for (const Slot& slot : old)
        {
            if (slot.value_ != kNotFound)
                Insert(slot.key_, slot.value_);
        }
    }
};

} // namespace ob
