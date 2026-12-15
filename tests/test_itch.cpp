#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ReferenceOrderbook.h"
#include "orderbook/itch/BookBuilder.h"
#include "orderbook/itch/ItchParser.h"

namespace ob::itch
{
namespace
{

// Builds ITCH 5.0 messages byte by byte (big-endian), each with its 2-byte length prefix.
class Encoder
{
public:
    std::vector<std::uint8_t> bytes_;

    Encoder& SystemEvent(std::uint64_t ts, char code) { Begin('S', 0, ts); Put8(code); return End(); }
    Encoder& Directory(std::uint16_t locate, const std::string& symbol)
    {
        Begin('R', locate, 0);
        std::string padded = symbol;
        padded.resize(8, ' ');
        for (char c : padded) Put8(c);
        for (int i = 0; i < 39 - 19; ++i) Put8(0);  // remaining directory fields
        return End();
    }
    Encoder& Add(std::uint16_t locate, std::uint64_t ts, std::uint64_t ref, char side, std::uint32_t shares, std::uint32_t price, bool withMpid = false)
    {
        Begin(withMpid ? 'F' : 'A', locate, ts);
        PutN(ref, 8); Put8(side); PutN(shares, 4);
        for (char c : std::string("TEST    ")) Put8(c);
        PutN(price, 4);
        if (withMpid) PutN(0x4D504944, 4);
        return End();
    }
    Encoder& Executed(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares) { Begin('E', locate, 1); PutN(ref, 8); PutN(shares, 4); PutN(99, 8); return End(); }
    Encoder& ExecutedWithPrice(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares) { Begin('C', locate, 1); PutN(ref, 8); PutN(shares, 4); PutN(99, 8); Put8('Y'); PutN(123, 4); return End(); }
    Encoder& Cancel(std::uint16_t locate, std::uint64_t ref, std::uint32_t shares) { Begin('X', locate, 1); PutN(ref, 8); PutN(shares, 4); return End(); }
    Encoder& Delete(std::uint16_t locate, std::uint64_t ref) { Begin('D', locate, 1); PutN(ref, 8); return End(); }
    Encoder& Replace(std::uint16_t locate, std::uint64_t ts, std::uint64_t oldRef, std::uint64_t newRef, std::uint32_t shares, std::uint32_t price)
    {
        Begin('U', locate, ts); PutN(oldRef, 8); PutN(newRef, 8); PutN(shares, 4); PutN(price, 4); return End();
    }
    Encoder& TradingAction(std::uint16_t locate, char state)
    {
        Begin('H', locate, 1);
        for (char c : std::string("TEST    ")) Put8(c);
        Put8(state); Put8(' '); PutN(0x54312020, 4);
        return End();
    }
    Encoder& Trade(std::uint16_t locate) { Begin('P', locate, 1); for (int i = 0; i < 44 - 11; ++i) Put8(0); return End(); }
    Encoder& Raw(std::vector<std::uint8_t> body)
    {
        PutRawN(body.size(), 2);
        bytes_.insert(bytes_.end(), body.begin(), body.end());
        return *this;
    }

private:
    std::size_t start_{ 0 };

    void Put8(char c) { bytes_.push_back(static_cast<std::uint8_t>(c)); }
    void PutN(std::uint64_t v, int n) { PutRawN(v, n); }
    void PutRawN(std::uint64_t v, int n) { for (int i = n - 1; i >= 0; --i) bytes_.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
    void Begin(char type, std::uint16_t locate, std::uint64_t ts)
    {
        bytes_.push_back(0); bytes_.push_back(0);  // length placeholder
        start_ = bytes_.size();
        Put8(type); PutN(locate, 2); PutN(0, 2); PutN(ts, 6);
    }
    Encoder& End()
    {
        const std::size_t length = bytes_.size() - start_;
        bytes_[start_ - 2] = static_cast<std::uint8_t>(length >> 8);
        bytes_[start_ - 1] = static_cast<std::uint8_t>(length);
        return *this;
    }
};

struct Recorder
{
    std::vector<BookEvent> events_;
    void operator()(const BookEvent& e) { events_.push_back(e); }
};

TEST(ItchParser, EncoderProducesSpecLengths)
{
    Encoder e;
    e.Add(1, 0, 1, 'B', 1, 1);
    EXPECT_EQ(e.bytes_.size(), 2u + 36u);
    Encoder f;
    f.Replace(1, 0, 1, 2, 1, 1);
    EXPECT_EQ(f.bytes_.size(), 2u + 35u);
}

TEST(ItchParser, DecodesBookMessages)
{
    Encoder e;
    e.SystemEvent(5, 'Q')
        .Directory(7, "AAPL")
        .Add(7, 34'200'000'000'123ull, 0x0102030405060708ull, 'S', 300, 1'575'100)
        .Add(7, 2, 11, 'B', 100, 1'574'900, true)
        .Executed(7, 11, 40)
        .ExecutedWithPrice(7, 11, 10)
        .Cancel(7, 11, 5)
        .Replace(7, 3, 11, 12, 45, 1'574'800)
        .Delete(7, 12)
        .Trade(7);

    Recorder recorder;
    EventAdapter<Recorder> adapter{ recorder };
    Parser parser{ adapter };
    EXPECT_EQ(parser.Parse(e.bytes_), e.bytes_.size());
    EXPECT_EQ(parser.Stats().messages_, 10u);
    EXPECT_EQ(parser.Stats().bookMessages_, 7u);
    EXPECT_EQ(parser.Stats().malformed_, 0u);

    const auto& ev = recorder.events_;
    ASSERT_EQ(ev.size(), 9u);  // trade message 'P' does not touch the book
    EXPECT_EQ(ev[0].kind_, BookEvent::Kind::SystemEvent);
    EXPECT_EQ(ev[0].side_, 'Q');
    EXPECT_EQ(ev[1].kind_, BookEvent::Kind::Directory);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(&ev[1].reference_), 8), "AAPL    ");

    EXPECT_EQ(ev[2].kind_, BookEvent::Kind::Add);
    EXPECT_EQ(ev[2].locate_, 7);
    EXPECT_EQ(ev[2].timestamp_, 34'200'000'000'123ull);
    EXPECT_EQ(ev[2].reference_, 0x0102030405060708ull);
    EXPECT_EQ(ev[2].side_, 'S');
    EXPECT_EQ(ev[2].shares_, 300u);
    EXPECT_EQ(ev[2].price_, 1'575'100u);
    EXPECT_EQ(ev[3].kind_, BookEvent::Kind::Add);  // 'F' decodes like 'A'
    EXPECT_EQ(ev[3].price_, 1'574'900u);

    EXPECT_EQ(ev[4].kind_, BookEvent::Kind::Reduce);
    EXPECT_EQ(ev[4].shares_, 40u);
    EXPECT_EQ(ev[5].shares_, 10u);
    EXPECT_EQ(ev[6].shares_, 5u);
    EXPECT_EQ(ev[7].kind_, BookEvent::Kind::Replace);
    EXPECT_EQ(ev[7].reference_, 11u);
    EXPECT_EQ(ev[7].newReference_, 12u);
    EXPECT_EQ(ev[7].shares_, 45u);
    EXPECT_EQ(ev[7].price_, 1'574'800u);
    EXPECT_EQ(ev[8].kind_, BookEvent::Kind::Delete);
}

TEST(ItchParser, HandlesMessagesSplitAcrossChunksAtEveryOffset)
{
    Encoder e;
    for (std::uint64_t i = 1; i <= 20; ++i)
        e.Add(1, i, i, i % 2 ? 'B' : 'S', 100, 10'000).Delete(1, i);

    for (std::size_t split = 0; split <= e.bytes_.size(); ++split)
    {
        Recorder recorder;
        EventAdapter<Recorder> adapter{ recorder };
        Parser parser{ adapter };

        // First chunk, then carry the unconsumed tail into the second, like the file reader.
        std::vector<std::uint8_t> buffer(e.bytes_.begin(), e.bytes_.begin() + static_cast<std::ptrdiff_t>(split));
        const std::size_t consumed = parser.Parse(buffer);
        buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(consumed));
        buffer.insert(buffer.end(), e.bytes_.begin() + static_cast<std::ptrdiff_t>(split), e.bytes_.end());
        EXPECT_EQ(parser.Parse(buffer), buffer.size()) << "split " << split;
        ASSERT_EQ(recorder.events_.size(), 40u) << "split " << split;
    }
}

TEST(ItchParser, CountsMalformedMessagesAndContinues)
{
    Encoder e;
    e.Raw({ 'A', 0, 1 })   // add order with a truncated body
        .Raw({ 'Z', 1, 2, 3 })  // unknown type
        .Add(1, 1, 1, 'B', 1, 1);
    Recorder recorder;
    EventAdapter<Recorder> adapter{ recorder };
    Parser parser{ adapter };
    parser.Parse(e.bytes_);
    EXPECT_EQ(parser.Stats().malformed_, 2u);
    EXPECT_EQ(recorder.events_.size(), 1u);
}

template <typename Book>
class BookBuilderTest : public ::testing::Test { };
using Books = ::testing::Types<Orderbook, test::ReferenceOrderbook>;
TYPED_TEST_SUITE(BookBuilderTest, Books);

TYPED_TEST(BookBuilderTest, RebuildsBookFromFeed)
{
    constexpr std::uint64_t kOpen = 34'200'000'000'000ull;
    Encoder e;
    e.Directory(3, "MSFT")
        .Add(3, kOpen + 1, 1, 'B', 100, 1'000'000)
        .Add(3, kOpen + 2, 2, 'B', 200, 1'000'000)
        .Add(3, kOpen + 3, 3, 'S', 300, 1'001'000)
        .Executed(3, 1, 100)         // order 1 fully executed
        .Cancel(3, 2, 50)            // order 2 partially cancelled -> 150
        .Replace(3, kOpen + 4, 3, 4, 250, 1'000'500)  // ask improves to 100.05 for 250
        .Add(9, kOpen + 5, 5, 'S', 10, 5'000)          // another symbol
        .Delete(3, 99)               // unknown order
        .Executed(3, 1, 1);          // order 1 is gone already

    BookBuilder<TypeParam> builder{ "MSFT" };
    EventAdapter<BookBuilder<TypeParam>> adapter{ builder };
    Parser parser{ adapter };
    parser.Parse(e.bytes_);

    const auto& s = builder.Stats();
    EXPECT_EQ(s.adds_, 4u);
    EXPECT_EQ(s.reduces_, 3u);
    EXPECT_EQ(s.replaces_, 1u);
    EXPECT_EQ(s.deletes_, 1u);
    EXPECT_EQ(s.unknownOrders_, 2u);
    EXPECT_EQ(s.crossedAdds_, 0u);
    EXPECT_EQ(s.rejectedAdds_, 0u);
    EXPECT_EQ(builder.BookCount(), 2u);
    EXPECT_EQ(builder.RestingOrders(), 3u);  // 2, 4 and 5

    ASSERT_TRUE(builder.TrackedSymbolFound());
    const auto& samples = builder.Samples();
    ASSERT_FALSE(samples.empty());
    EXPECT_EQ(samples.back().top_, (TopOfBook{ 1'000'000, 150, 1'000'500, 250 }));
    EXPECT_EQ(samples.front().top_, (TopOfBook{ 1'000'000, 100, 0, 0 }));
}

TEST(BookBuilder, CountsCrossedAdds)
{
    Encoder e;
    e.Add(1, 1, 1, 'S', 100, 10'000).Add(1, 2, 2, 'B', 100, 10'100);
    BookBuilder<Orderbook> builder;
    EventAdapter<BookBuilder<Orderbook>> adapter{ builder };
    Parser parser{ adapter };
    parser.Parse(e.bytes_);
    EXPECT_EQ(builder.Stats().crossedAdds_, 1u);
}

TEST(BookBuilder, HaltedSymbolDoesNotMatch)
{
    Encoder e;
    e.Add(1, 1, 1, 'S', 100, 10'000)
        .TradingAction(1, 'Q')               // quotation only
        .Add(1, 2, 2, 'B', 100, 10'100)      // crosses, but must rest
        .TradingAction(1, 'T')
        .Executed(1, 1, 100).Executed(1, 2, 100);  // halt cross reported by the exchange
    BookBuilder<Orderbook> builder;
    EventAdapter<BookBuilder<Orderbook>> adapter{ builder };
    Parser parser{ adapter };
    parser.Parse(e.bytes_);
    EXPECT_EQ(builder.Stats().crossedAdds_, 0u);
    EXPECT_EQ(builder.Stats().unknownOrders_, 0u);
    EXPECT_EQ(builder.Stats().tradingActions_, 2u);
    EXPECT_EQ(builder.RestingOrders(), 0u);
}

TEST(BookBuilder, EngineMatchesReferenceChecksum)
{
    Encoder e;
    for (std::uint64_t i = 1; i <= 500; ++i)
    {
        const bool buy = i % 2;
        e.Add(static_cast<std::uint16_t>(i % 7), i, i, buy ? 'B' : 'S', static_cast<std::uint32_t>(100 * (i % 5 + 1)),
            static_cast<std::uint32_t>(buy ? 9'000 - i % 13 : 11'000 + i % 17));
        if (i % 3 == 0) e.Cancel(static_cast<std::uint16_t>(i % 7), i, 50);
        if (i % 4 == 0) e.Delete(static_cast<std::uint16_t>((i - 1) % 7), i - 1);
    }
    BookBuilder<Orderbook> engine;
    BookBuilder<test::ReferenceOrderbook> reference;
    EventAdapter<BookBuilder<Orderbook>> fa{ engine };
    EventAdapter<BookBuilder<test::ReferenceOrderbook>> ba{ reference };
    Parser fp{ fa };
    Parser bp{ ba };
    fp.Parse(e.bytes_);
    bp.Parse(e.bytes_);
    EXPECT_EQ(engine.DepthChecksum(), reference.DepthChecksum());
    EXPECT_EQ(engine.RestingOrders(), reference.RestingOrders());
}

} // namespace
} // namespace ob::itch
