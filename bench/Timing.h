#pragma once

#include <chrono>
#include <cstdint>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#define ORDERBOOK_HAS_TSC 1
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace ob::bench
{

// Cycle counter for per-operation latency. On x86 this is the invariant TSC (constant rate
// regardless of frequency scaling); the lfence stops the CPU from moving the read across the
// work being timed. Elsewhere it falls back to steady_clock nanoseconds.
inline std::uint64_t Ticks()
{
#ifdef ORDERBOOK_HAS_TSC
    _mm_lfence();
    const std::uint64_t t = __rdtsc();
    _mm_lfence();
    return t;
#else
    return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

// Ticks per nanosecond, measured against steady_clock over ~200 ms.
inline double TicksPerNanosecond()
{
#ifdef ORDERBOOK_HAS_TSC
    const auto wallStart = std::chrono::steady_clock::now();
    const std::uint64_t tickStart = Ticks();
    while (std::chrono::steady_clock::now() - wallStart < std::chrono::milliseconds(200)) { }
    const std::uint64_t tickEnd = Ticks();
    const auto wallNs = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - wallStart).count();
    return static_cast<double>(tickEnd - tickStart) / wallNs;
#else
    using Period = std::chrono::steady_clock::period;
    return static_cast<double>(Period::den) / (1e9 * static_cast<double>(Period::num));
#endif
}

// Pin the benchmark thread to one core and raise its priority to cut scheduler noise.
inline void PinCurrentThread(unsigned core)
{
#ifdef _WIN32
    SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{ 1 } << core);
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#elif defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(static_cast<std::size_t>(core), &set);
    pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#else
    (void)core;
#endif
}

} // namespace ob::bench
