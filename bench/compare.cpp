// Head-to-head benchmark: the same pre-generated order flow through each engine.
//
//   orderbook_compare [--ops N] [--runs R] [--core C]
//
// Throughput: median of R full runs, no per-op timing.
// Latency: one extra run timing every operation with the TSC, timer overhead subtracted.

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <iostream>
#include <string>
#include <vector>

#include "Engines.h"
#include "Timing.h"

using namespace ob;
using namespace ob::bench;

namespace
{

struct Options
{
    std::size_t operations_{ 10'000'000 };
    int runs_{ 5 };
    unsigned core_{ 2 };
};

Options Parse(int argc, char** argv)
{
    Options options;
    for (int i = 1; i + 1 < argc; i += 2)
    {
        const std::string_view key = argv[i];
        const std::string_view value = argv[i + 1];
        std::size_t number = 0;
        std::from_chars(value.data(), value.data() + value.size(), number);
        if (key == "--ops") options.operations_ = number;
        else if (key == "--runs") options.runs_ = static_cast<int>(number);
        else if (key == "--core") options.core_ = static_cast<unsigned>(number);
    }
    return options;
}

enum class Category { Add, Aggressive, Cancel, Modify, Reduce, Count };
constexpr const char* kCategoryNames[] = { "add (passive)", "aggressive", "cancel", "modify", "reduce" };

Category Classify(const BenchOp& op)
{
    switch (op.kind_)
    {
    case OpKind::Add: return Rests(op.type_) ? Category::Add : Category::Aggressive;
    case OpKind::Cancel: return Category::Cancel;
    case OpKind::Modify: return Category::Modify;
    case OpKind::Reduce: return Category::Reduce;
    }
    return Category::Add;
}

struct Result
{
    std::string name_;
    double opsPerSecond_{ 0 };
    std::size_t fills_{ 0 };
    // Per category: p50, p90, p99, p99.9 in nanoseconds.
    std::vector<std::array<double, 4>> percentiles_;
    std::array<double, 4> overall_{};
};

std::array<double, 4> Percentiles(std::vector<std::uint32_t>& samples, double ticksPerNs, double overheadTicks)
{
    std::array<double, 4> out{};
    if (samples.empty())
        return out;
    std::sort(samples.begin(), samples.end());
    constexpr double kQuantiles[] = { 0.50, 0.90, 0.99, 0.999 };
    for (std::size_t i = 0; i < 4; ++i)
    {
        const auto index = static_cast<std::size_t>(kQuantiles[i] * static_cast<double>(samples.size() - 1));
        out[i] = std::max(0.0, static_cast<double>(samples[index]) - overheadTicks) / ticksPerNs;
    }
    return out;
}

double TimerOverheadTicks()
{
    std::vector<std::uint32_t> samples(1'000'000);
    for (auto& s : samples)
    {
        const auto start = Ticks();
        s = static_cast<std::uint32_t>(Ticks() - start);
    }
    std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(samples.size() / 2), samples.end());
    return samples[samples.size() / 2];
}

template <typename Engine>
Result Run(const Workload& workload, const Options& options, double ticksPerNs, double overheadTicks, bool latency)
{
    Result result;
    result.name_ = std::string{ Engine::kName };

    std::vector<double> rates;
    for (int run = 0; run < options.runs_; ++run)
    {
        Engine engine{ workload };
        std::size_t fills = 0;
        const auto start = std::chrono::steady_clock::now();
        for (const BenchOp& op : workload.ops_)
            fills += engine.Apply(op);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        rates.push_back(static_cast<double>(workload.ops_.size()) / seconds);
        result.fills_ = fills;
    }
    std::sort(rates.begin(), rates.end());
    result.opsPerSecond_ = rates[rates.size() / 2];

    if (!latency)
        return result;

    std::vector<std::vector<std::uint32_t>> samples(static_cast<std::size_t>(Category::Count));
    for (auto& s : samples)
        s.reserve(workload.ops_.size());
    std::vector<std::uint32_t> all;
    all.reserve(workload.ops_.size());

    Engine engine{ workload };
    std::size_t fills = 0;
    for (const BenchOp& op : workload.ops_)
    {
        const auto start = Ticks();
        fills += engine.Apply(op);
        const auto elapsed = static_cast<std::uint32_t>(std::min<std::uint64_t>(Ticks() - start, UINT32_MAX));
        samples[static_cast<std::size_t>(Classify(op))].push_back(elapsed);
        all.push_back(elapsed);
    }
    if (fills != result.fills_)
        std::cerr << "warning: fill count changed between runs\n";

    for (auto& s : samples)
        result.percentiles_.push_back(Percentiles(s, ticksPerNs, overheadTicks));
    result.overall_ = Percentiles(all, ticksPerNs, overheadTicks);
    return result;
}

void PrintThroughput(const std::string& title, const Workload& workload, const std::vector<Result>& results)
{
    std::cout << std::format("\n### {} ({:L} operations)\n\n", title, workload.ops_.size());
    std::cout << "| Engine | Throughput (M ops/s) | Fills | vs Baseline |\n|---|---:|---:|---:|\n";
    const double baseline = results.front().opsPerSecond_;
    for (const Result& r : results)
        std::cout << std::format("| {} | {:.2f} | {} | {:.1f}x |\n", r.name_, r.opsPerSecond_ / 1e6, r.fills_, r.opsPerSecond_ / baseline);
}

void PrintLatency(const std::vector<Result>& results)
{
    std::cout << "\nLatency per operation, ns (timer overhead subtracted)\n\n";
    std::cout << "| Engine | Operation | p50 | p90 | p99 | p99.9 |\n|---|---|---:|---:|---:|---:|\n";
    for (const Result& r : results)
    {
        if (r.percentiles_.empty())
            continue;
        const auto& o = r.overall_;
        std::cout << std::format("| {} | **all** | {:.0f} | {:.0f} | {:.0f} | {:.0f} |\n", r.name_, o[0], o[1], o[2], o[3]);
        for (std::size_t c = 0; c < r.percentiles_.size(); ++c)
        {
            const auto& p = r.percentiles_[c];
            std::cout << std::format("| | {} | {:.0f} | {:.0f} | {:.0f} | {:.0f} |\n", kCategoryNames[c], p[0], p[1], p[2], p[3]);
        }
    }
}

template <typename... Engines>
std::vector<Result> RunAll(const Workload& workload, const Options& options, double ticksPerNs, double overhead, bool latency)
{
    std::vector<Result> results;
    (results.push_back(Run<Engines>(workload, options, ticksPerNs, overhead, latency)), ...);
    return results;
}

} // namespace

int main(int argc, char** argv)
{
    const Options options = Parse(argc, argv);
    PinCurrentThread(options.core_);

    const double ticksPerNs = TicksPerNanosecond();
    const double overhead = TimerOverheadTicks();
    std::cout << std::format("TSC: {:.3f} ticks/ns, timer overhead {:.0f} ticks ({:.1f} ns), {} runs per engine\n",
        ticksPerNs, overhead, overhead / ticksPerNs, options.runs_);

    const Workload realistic = GenerateRealisticFlow(FlowConfig{ .operations_ = options.operations_ });
    const Workload inserts = GenerateLiquibookInsertTest(2'000'000);

#ifdef ORDERBOOK_WITH_LIQUIBOOK
#define ENGINES BaselineEngine, FastEngine, LiquibookEngine
#else
#define ENGINES BaselineEngine, FastEngine
#endif

    const auto realisticResults = RunAll<ENGINES>(realistic, options, ticksPerNs, overhead, true);
    PrintThroughput("Realistic flow: 48% passive add, 36% cancel, 5% reduce, 5% modify, 6% aggressive; ~10k resting orders",
        realistic, realisticResults);
    PrintLatency(realisticResults);

    const auto insertResults = RunAll<ENGINES>(inserts, options, ticksPerNs, overhead, false);
    PrintThroughput("Liquibook's own insert test (pt_order_book.cpp pattern)", inserts, insertResults);
}
