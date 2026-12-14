#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "../FastOrderbook.h"
#include "../Orderbook.h"
#include "ItchMessages.h"

namespace ob::itch
{

// Compact, fixed-size form of the ITCH messages that matter for the book. This is what
// travels through the SPSC queue in the two-thread pipeline (40 bytes).
struct BookEvent
{
    enum class Kind : std::uint8_t { Add, Reduce, Delete, Replace, Directory, TradingAction, SystemEvent, End };

    Kind kind_;
    char side_;               // Add: 'B'/'S'; SystemEvent: event code; TradingAction: state
    std::uint16_t locate_;
    std::uint32_t shares_;
    std::uint32_t price_;
    std::uint64_t reference_;  // Directory: the 8-char symbol, copied in
    std::uint64_t newReference_;
    std::uint64_t timestamp_;
};
static_assert(sizeof(BookEvent) == 40);

// Turns parsed ITCH messages into BookEvents and hands them to a sink (a BookBuilder
// directly, or the producer side of a queue).
template <typename Sink>
struct EventAdapter
{
    Sink& sink_;

    void OnSystemEvent(const SystemEvent& m)
    {
        sink_(BookEvent{ BookEvent::Kind::SystemEvent, m.eventCode_, m.header_.stockLocate_, 0, 0, 0, 0, m.header_.timestamp_ });
    }
    void OnStockDirectory(const StockDirectory& m)
    {
        std::uint64_t symbol = 0;
        std::memcpy(&symbol, m.stock_.data(), 8);
        sink_(BookEvent{ BookEvent::Kind::Directory, 0, m.header_.stockLocate_, 0, 0, symbol, 0, m.header_.timestamp_ });
    }
    void OnStockTradingAction(const StockTradingAction& m)
    {
        sink_(BookEvent{ BookEvent::Kind::TradingAction, m.tradingState_, m.header_.stockLocate_, 0, 0, 0, 0, m.header_.timestamp_ });
    }
    void OnAddOrder(const AddOrder& m)
    {
        sink_(BookEvent{ BookEvent::Kind::Add, m.side_, m.header_.stockLocate_, m.shares_, m.price_, m.orderReference_, 0, m.header_.timestamp_ });
    }
    void OnOrderExecuted(const OrderExecuted& m) { Reduce(m.header_, m.orderReference_, m.shares_); }
    void OnOrderExecutedWithPrice(const OrderExecutedWithPrice& m) { Reduce(m.header_, m.orderReference_, m.shares_); }
    void OnOrderCancel(const OrderCancel& m) { Reduce(m.header_, m.orderReference_, m.shares_); }
    void OnOrderDelete(const OrderDelete& m)
    {
        sink_(BookEvent{ BookEvent::Kind::Delete, 0, m.header_.stockLocate_, 0, 0, m.orderReference_, 0, m.header_.timestamp_ });
    }
    void OnOrderReplace(const OrderReplace& m)
    {
        sink_(BookEvent{ BookEvent::Kind::Replace, 0, m.header_.stockLocate_, m.shares_, m.price_,
            m.originalOrderReference_, m.newOrderReference_, m.header_.timestamp_ });
    }

private:
    void Reduce(const Header& h, std::uint64_t reference, std::uint32_t shares)
    {
        sink_(BookEvent{ BookEvent::Kind::Reduce, 0, h.stockLocate_, shares, 0, reference, 0, h.timestamp_ });
    }
};

struct ReplayStats
{
    std::uint64_t events_{ 0 };
    std::uint64_t adds_{ 0 };
    std::uint64_t reduces_{ 0 };
    std::uint64_t deletes_{ 0 };
    std::uint64_t replaces_{ 0 };
    std::uint64_t tradingActions_{ 0 };
    // Consistency checks: on a correct replay of a correct feed all of these stay 0.
    std::uint64_t unknownOrders_{ 0 };  // reduce/delete/replace of an order not on the book
    std::uint64_t rejectedAdds_{ 0 };   // e.g. duplicate reference number
    std::uint64_t crossedAdds_{ 0 };    // an add that traded against the book
};

// Top of book for one symbol after a change, for the microstructure study.
struct TopSample
{
    std::uint64_t timestamp_;
    TopOfBook top_;
};

// Rebuilds the full depth-of-book for every symbol from ITCH events, one order book per
// stock locate code. ITCH reports executions of resting orders explicitly, so an add should
// never cross the book; the replay checks that, and counts any reference to an unknown order.
template <typename Book>
class BookBuilder
{
public:
    // Optionally records the top of book of `trackSymbol` every time it changes during
    // regular trading hours (09:30-16:00 ET).
    explicit BookBuilder(std::string trackSymbol = {}) : trackSymbol_{ std::move(trackSymbol) }
    {
        trackSymbol_.resize(8, ' ');  // ITCH symbols are space padded
    }

    void operator()(const BookEvent& e) { Apply(e); }

    // Applies a batch in two passes: first issue a prefetch for every event's order-index
    // slot, then apply them. The cache misses of the whole batch overlap instead of being
    // paid one after another.
    void ApplyBatch(std::span<const BookEvent> events)
    {
        if constexpr (requires(const Book& b) { b.Prefetch(OrderId{}); })
        {
            for (const BookEvent& e : events)
            {
                if (e.kind_ <= BookEvent::Kind::Replace)
                    BookFor(e.locate_).Prefetch(e.reference_);
            }
        }
        for (const BookEvent& e : events)
            Apply(e);
    }

    void Apply(const BookEvent& e)
    {
        ++stats_.events_;
        switch (e.kind_)
        {
        case BookEvent::Kind::Add:
        {
            ++stats_.adds_;
            Book& book = BookFor(e.locate_);
            const std::size_t before = book.Size();
            const auto trades = book.AddOrder(OrderType::GoodTillCancel, e.reference_,
                e.side_ == 'B' ? Side::Buy : Side::Sell, e.price_, static_cast<Quantity>(e.shares_));
            if (!trades.empty())
                RecordAnomaly(e, "crossed add", ++stats_.crossedAdds_);
            else if (book.Size() == before)
                RecordAnomaly(e, "rejected add", ++stats_.rejectedAdds_);
            break;
        }
        case BookEvent::Kind::Reduce:
            ++stats_.reduces_;
            if (!BookFor(e.locate_).ReduceOrder(e.reference_, static_cast<Quantity>(e.shares_)))
                RecordAnomaly(e, "reduce of unknown order", ++stats_.unknownOrders_);
            break;
        case BookEvent::Kind::Delete:
            ++stats_.deletes_;
            if (!BookFor(e.locate_).CancelOrder(e.reference_))
                RecordAnomaly(e, "delete of unknown order", ++stats_.unknownOrders_);
            break;
        case BookEvent::Kind::Replace:
        {
            ++stats_.replaces_;
            Book& book = BookFor(e.locate_);
            const auto original = book.GetOrder(e.reference_);
            if (!original)
            {
                RecordAnomaly(e, "replace of unknown order", ++stats_.unknownOrders_);
                break;
            }
            book.CancelOrder(e.reference_);
            const auto trades = book.AddOrder(OrderType::GoodTillCancel, e.newReference_, original->side_,
                e.price_, static_cast<Quantity>(e.shares_));
            if (!trades.empty())
                RecordAnomaly(e, "crossed replace", ++stats_.crossedAdds_);
            break;
        }
        case BookEvent::Kind::Directory:
            symbols_[e.locate_] = e.reference_;
            if (std::memcmp(&e.reference_, trackSymbol_.data(), 8) == 0)
                trackLocate_ = e.locate_;
            return;
        case BookEvent::Kind::TradingAction:
            // Anything other than 'T' (trading) means orders are accepted but not matched.
            ++stats_.tradingActions_;
            BookFor(e.locate_).SetHalted(e.side_ != 'T');
            return;
        case BookEvent::Kind::SystemEvent:
        case BookEvent::Kind::End:
            return;
        }

        if (e.locate_ == trackLocate_ && e.timestamp_ >= kMarketOpen && e.timestamp_ < kMarketClose)
        {
            const TopOfBook top = books_[e.locate_]->GetTopOfBook();
            if (samples_.empty() || !(samples_.back().top_ == top))
                samples_.push_back(TopSample{ e.timestamp_, top });
        }
    }

    struct Anomaly
    {
        const char* what_;
        BookEvent event_;
        std::string symbol_;
    };

    const ReplayStats& Stats() const { return stats_; }
    const std::vector<Anomaly>& Anomalies() const { return anomalies_; }
    const std::vector<TopSample>& Samples() const { return samples_; }
    bool TrackedSymbolFound() const { return trackLocate_ != kNoLocate; }

    std::size_t BookCount() const
    {
        std::size_t count = 0;
        for (const auto& book : books_)
            count += book != nullptr;
        return count;
    }

    std::size_t RestingOrders() const
    {
        std::size_t count = 0;
        for (const auto& book : books_)
            count += book ? book->Size() : 0;
        return count;
    }

    // FNV-1a over every book's full depth. Two engines that end the day with the same
    // checksum hold the same book for every symbol.
    std::uint64_t DepthChecksum() const
    {
        std::uint64_t hash = 1469598103934665603ull;
        const auto mix = [&hash](std::uint64_t value)
        {
            for (int i = 0; i < 8; ++i)
            {
                hash ^= (value >> (8 * i)) & 0xFF;
                hash *= 1099511628211ull;
            }
        };
        for (std::size_t locate = 0; locate < books_.size(); ++locate)
        {
            if (!books_[locate])
                continue;
            mix(locate);
            const OrderbookLevelInfos depth = books_[locate]->GetOrderInfos();
            for (const auto* side : { &depth.GetBids(), &depth.GetAsks() })
            {
                for (const LevelInfo& level : *side)
                {
                    mix(static_cast<std::uint64_t>(level.price_));
                    mix(static_cast<std::uint64_t>(level.quantity_));
                }
                mix(UINT64_MAX);
            }
        }
        return hash;
    }

private:
    static constexpr std::uint64_t kMarketOpen = 34'200'000'000'000ull;   // 09:30:00 in ns after midnight
    static constexpr std::uint64_t kMarketClose = 57'600'000'000'000ull;  // 16:00:00
    static constexpr std::uint32_t kNoLocate = UINT32_MAX;

    std::vector<std::unique_ptr<Book>> books_ = std::vector<std::unique_ptr<Book>>(65536);
    ReplayStats stats_;
    std::string trackSymbol_;
    std::uint32_t trackLocate_{ kNoLocate };
    std::vector<TopSample> samples_;
    std::vector<std::uint64_t> symbols_ = std::vector<std::uint64_t>(65536);
    std::vector<Anomaly> anomalies_;

    void RecordAnomaly(const BookEvent& e, const char* what, std::uint64_t count)
    {
        if (count > 20)
            return;
        std::string symbol(8, ' ');
        std::memcpy(symbol.data(), &symbols_[e.locate_], 8);
        anomalies_.push_back(Anomaly{ what, e, symbol });
    }

    Book& BookFor(std::uint16_t locate)
    {
        auto& book = books_[locate];
        if (!book)
        {
            // Thousands of symbols, most with a few hundred live orders: start small and grow.
            if constexpr (std::is_same_v<Book, FastOrderbook>)
                book = std::make_unique<Book>(256, 64);
            else
                book = std::make_unique<Book>();
        }
        return *book;
    }
};

} // namespace ob::itch
