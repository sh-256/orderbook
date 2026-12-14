#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>

#ifdef _MSC_VER
#include <intrin.h>
#endif

namespace ob
{

// Bounded lock-free single-producer / single-consumer ring buffer.
//
// - One atomic index per side, each written by only one thread: no CAS, no locks.
//   Publishing is a release store, observing is an acquire load.
// - The producer's fields and the consumer's fields sit on separate cache lines, so the two
//   threads do not false-share.
// - Each side keeps a cached copy of the other side's index and only re-reads the shared
//   atomic when the cache says the queue looks full/empty, which removes most cross-core
//   cache-line traffic. (Design as in Erik Rigtorp's SPSCQueue.)
// - Capacity is a power of two, so wrapping is a mask, and indices grow without wrapping.
template <typename T, std::size_t Capacity>
class SpscQueue
{
    static_assert(std::has_single_bit(Capacity), "Capacity must be a power of two");
    static_assert(std::is_trivially_copyable_v<T>);

public:
    SpscQueue() : buffer_{ std::make_unique<T[]>(Capacity) } { }

    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    // Producer thread only.
    bool TryPush(const T& value)
    {
        const std::size_t tail = producer_.tail_.load(std::memory_order_relaxed);
        if (tail - producer_.cachedHead_ == Capacity)
        {
            producer_.cachedHead_ = consumer_.head_.load(std::memory_order_acquire);
            if (tail - producer_.cachedHead_ == Capacity)
                return false;
        }
        buffer_[tail & kMask] = value;
        producer_.tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    // Consumer thread only.
    bool TryPop(T& out)
    {
        const std::size_t head = consumer_.head_.load(std::memory_order_relaxed);
        if (head == consumer_.cachedTail_)
        {
            consumer_.cachedTail_ = producer_.tail_.load(std::memory_order_acquire);
            if (head == consumer_.cachedTail_)
                return false;
        }
        out = buffer_[head & kMask];
        consumer_.head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Approximate when called while the other thread is active.
    std::size_t SizeApprox() const
    {
        return producer_.tail_.load(std::memory_order_acquire) - consumer_.head_.load(std::memory_order_acquire);
    }

    static constexpr std::size_t CapacityValue() { return Capacity; }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    // std::hardware_destructive_interference_size is 64 on x86 but warns as ABI-unstable in GCC.
    static constexpr std::size_t kCacheLine = 64;

    struct alignas(kCacheLine) ProducerSide
    {
        std::atomic<std::size_t> tail_{ 0 };
        std::size_t cachedHead_{ 0 };
    };
    struct alignas(kCacheLine) ConsumerSide
    {
        std::atomic<std::size_t> head_{ 0 };
        std::size_t cachedTail_{ 0 };
    };

    ProducerSide producer_;
    ConsumerSide consumer_;
    std::unique_ptr<T[]> buffer_;
};

// Spin-loop hint: tells the CPU this is a busy-wait (frees pipeline resources for the
// sibling hyperthread and avoids a memory-order mis-speculation penalty on exit).
inline void CpuRelax()
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}

} // namespace ob
