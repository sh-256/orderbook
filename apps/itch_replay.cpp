// Replays a NASDAQ TotalView-ITCH 5.0 file and rebuilds every symbol's order book.
//
//   itch_replay FILE [--engine fast|baseline] [--threads 1|2] [--parse-only]
//               [--preload] [--max-bytes N] [--track SYMBOL --out top.csv]
//
// --threads 2 runs a two-stage pipeline: thread 1 reads and parses the file and pushes
// 40-byte BookEvents into a lock-free SPSC ring buffer; thread 2 applies them to the books.
// --preload reads the input into memory first so the timing excludes disk I/O.

#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "../bench/Timing.h"
#include "orderbook/SpscQueue.h"
#include "orderbook/itch/BookBuilder.h"
#include "orderbook/itch/ItchParser.h"

using namespace ob;
using namespace ob::itch;

namespace
{

struct Options
{
    std::string file_;
    std::string engine_{ "fast" };
    int threads_{ 1 };
    bool parseOnly_{ false };
    bool preload_{ false };
    std::size_t batch_{ 1 };
    std::uint64_t maxBytes_{ UINT64_MAX };
    std::string track_;
    std::string out_;
};

Options Parse(int argc, char** argv)
{
    Options o;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        const auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (arg == "--engine") o.engine_ = next();
        else if (arg == "--threads") o.threads_ = std::stoi(next());
        else if (arg == "--parse-only") o.parseOnly_ = true;
        else if (arg == "--preload") o.preload_ = true;
        else if (arg == "--batch") o.batch_ = std::stoull(next());
        else if (arg == "--max-bytes") o.maxBytes_ = std::stoull(next());
        else if (arg == "--track") o.track_ = next();
        else if (arg == "--out") o.out_ = next();
        else o.file_ = std::string{ arg };
    }
    return o;
}

// Feeds the parser either from memory (preloaded) or from the file in 64 MiB chunks.
class Input
{
public:
    Input(const Options& o) : maxBytes_{ o.maxBytes_ }
    {
        file_ = std::fopen(o.file_.c_str(), "rb");
        if (!file_)
            throw std::runtime_error("cannot open " + o.file_);
        if (o.preload_)
        {
            std::vector<std::uint8_t> chunk(kChunk);
            while (memory_.size() < maxBytes_)
            {
                const std::size_t n = std::fread(chunk.data(), 1, std::min<std::uint64_t>(kChunk, maxBytes_ - memory_.size()), file_);
                if (n == 0)
                    break;
                memory_.insert(memory_.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(n));
            }
            preloaded_ = true;
        }
        else
        {
            buffer_.resize(kChunk + 65536);
        }
    }
    ~Input() { if (file_) std::fclose(file_); }

    template <typename ParserT>
    std::uint64_t Run(ParserT& parser)
    {
        if (preloaded_)
            return parser.Parse(memory_);

        std::uint64_t total = 0;
        std::size_t carry = 0;
        while (total < maxBytes_)
        {
            const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(kChunk, maxBytes_ - total));
            const std::size_t n = std::fread(buffer_.data() + carry, 1, want, file_);
            if (n == 0)
                break;
            total += n;
            const std::size_t available = carry + n;
            const std::size_t consumed = parser.Parse(std::span<const std::uint8_t>(buffer_.data(), available));
            carry = available - consumed;
            std::memmove(buffer_.data(), buffer_.data() + consumed, carry);
        }
        return total;
    }

    std::uint64_t PreloadedBytes() const { return memory_.size(); }

private:
    static constexpr std::size_t kChunk = 64u << 20;
    std::FILE* file_{ nullptr };
    std::uint64_t maxBytes_;
    bool preloaded_{ false };
    std::vector<std::uint8_t> memory_;
    std::vector<std::uint8_t> buffer_;
};

// Collects events and hands them to the builder in batches (see BookBuilder::ApplyBatch).
template <typename Builder>
struct BatchingSink
{
    Builder& builder_;
    std::vector<BookEvent> batch_;
    std::size_t size_;

    BatchingSink(Builder& builder, std::size_t size) : builder_{ builder }, size_{ size } { batch_.reserve(size); }
    void operator()(const BookEvent& e)
    {
        batch_.push_back(e);
        if (batch_.size() == size_)
            Flush();
    }
    void Flush()
    {
        builder_.ApplyBatch(batch_);
        batch_.clear();
    }
};

struct CountingSink
{
    std::uint64_t events_{ 0 };
    void operator()(const BookEvent&) { ++events_; }
};

template <typename Book>
int Replay(const Options& o)
{
    Input input{ o };
    BookBuilder<Book> builder{ o.track_ };
    ParseStats parseStats;
    std::uint64_t events = 0;

    const auto start = std::chrono::steady_clock::now();
    if (o.parseOnly_)
    {
        CountingSink sink;
        EventAdapter<CountingSink> adapter{ sink };
        Parser parser{ adapter };
        input.Run(parser);
        parseStats = parser.Stats();
        events = sink.events_;
    }
    else if (o.threads_ == 1 && o.batch_ <= 1)
    {
        EventAdapter<BookBuilder<Book>> adapter{ builder };
        Parser parser{ adapter };
        bench::PinCurrentThread(2);
        input.Run(parser);
        parseStats = parser.Stats();
        events = builder.Stats().events_;
    }
    else if (o.threads_ == 1)
    {
        BatchingSink<BookBuilder<Book>> sink{ builder, o.batch_ };
        EventAdapter<BatchingSink<BookBuilder<Book>>> adapter{ sink };
        Parser parser{ adapter };
        bench::PinCurrentThread(2);
        input.Run(parser);
        sink.Flush();
        parseStats = parser.Stats();
        events = builder.Stats().events_;
    }
    else
    {
        // Two-stage pipeline: producer parses, consumer (this thread) builds books.
        auto queue = std::make_unique<SpscQueue<BookEvent, 1u << 16>>();
        std::uint64_t producerStalls = 0;
        std::thread producer([&]
        {
            bench::PinCurrentThread(2);
            const auto push = [&](const BookEvent& e)
            {
                while (!queue->TryPush(e))
                {
                    ++producerStalls;
                    CpuRelax();
                }
            };
            EventAdapter<decltype(push)> adapter{ push };
            Parser parser{ adapter };
            input.Run(parser);
            parseStats = parser.Stats();
            push(BookEvent{ BookEvent::Kind::End, 0, 0, 0, 0, 0, 0, 0 });
        });

        bench::PinCurrentThread(4);
        // Drain up to --batch events at a time so the consumer can prefetch (ApplyBatch).
        std::vector<BookEvent> batch;
        batch.reserve(std::max<std::size_t>(o.batch_, 1));
        BookEvent e{};
        bool done = false;
        while (!done)
        {
            while (batch.size() < std::max<std::size_t>(o.batch_, 1) && queue->TryPop(e))
            {
                if (e.kind_ == BookEvent::Kind::End)
                {
                    done = true;
                    break;
                }
                batch.push_back(e);
            }
            if (batch.empty())
            {
                CpuRelax();
                continue;
            }
            builder.ApplyBatch(batch);
            batch.clear();
        }
        producer.join();
        events = builder.Stats().events_;
        std::cout << std::format("producer stalls (queue full): {}\n", producerStalls);
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    const auto& s = builder.Stats();
    std::cout << std::format("engine: {}  threads: {}  batch: {}  mode: {}{}\n", o.engine_, o.threads_, o.batch_,
        o.parseOnly_ ? "parse-only" : "full replay", o.preload_ ? " (preloaded, no disk I/O in timing)" : " (streaming from disk)");
    std::cout << std::format("messages: {}  book events: {}  malformed: {}\n", parseStats.messages_, events, parseStats.malformed_);
    std::cout << std::format("time: {:.3f} s  throughput: {:.2f} M msg/s  ({:.1f} ns/msg)\n", seconds,
        static_cast<double>(parseStats.messages_) / seconds / 1e6, seconds * 1e9 / static_cast<double>(parseStats.messages_));
    if (o.parseOnly_)
        return 0;

    std::cout << std::format("adds: {}  reduces (exec/cancel): {}  deletes: {}  replaces: {}  trading-status msgs: {}\n",
        s.adds_, s.reduces_, s.deletes_, s.replaces_, s.tradingActions_);
    std::cout << std::format("consistency: unknown orders {}  rejected adds {}  crossed adds {}\n", s.unknownOrders_, s.rejectedAdds_, s.crossedAdds_);
    for (const auto& a : builder.Anomalies())
        std::cout << std::format("  anomaly: {} [{}] t={:.6f}s ref={} new={} side={} shares={} price={}\n", a.what_, a.symbol_,
            static_cast<double>(a.event_.timestamp_) / 1e9, a.event_.reference_, a.event_.newReference_,
            a.event_.side_ ? a.event_.side_ : '-', a.event_.shares_, a.event_.price_);
    std::cout << std::format("books: {}  resting orders at end: {}  depth checksum: {:016x}\n", builder.BookCount(), builder.RestingOrders(), builder.DepthChecksum());

    if (!o.track_.empty())
    {
        std::cout << std::format("tracked {}: {} top-of-book changes in regular hours\n", o.track_, builder.Samples().size());
        if (!o.out_.empty())
        {
            std::ofstream out{ o.out_ };
            out << "timestamp_ns,bid_price,bid_size,ask_price,ask_size\n";
            for (const TopSample& t : builder.Samples())
                out << t.timestamp_ << ',' << t.top_.bidPrice_ << ',' << t.top_.bidQuantity_ << ',' << t.top_.askPrice_ << ',' << t.top_.askQuantity_ << '\n';
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    const Options o = Parse(argc, argv);
    if (o.file_.empty())
    {
        std::cerr << "usage: itch_replay FILE [--engine fast|baseline] [--threads 1|2] [--parse-only] [--preload] [--max-bytes N] [--track SYMBOL --out FILE]\n";
        return 2;
    }
    try
    {
        return o.engine_ == "baseline" ? Replay<Orderbook>(o) : Replay<FastOrderbook>(o);
    }
    catch (const std::exception& e)
    {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
