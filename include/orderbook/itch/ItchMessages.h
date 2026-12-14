#pragma once

#include <array>
#include <cstdint>
#include <cstring>

namespace ob::itch
{

// NASDAQ TotalView-ITCH 5.0 messages that change the order book.
// Spec: https://www.nasdaqtrader.com/content/technicalsupport/specifications/dataproducts/NQTVITCHspecification.pdf
// All integers on the wire are big-endian; prices are 4-implied-decimal (1/10000 dollar).

// Common header: type(1) stock_locate(2) tracking_number(2) timestamp(6: ns since midnight).
struct Header
{
    char type_;
    std::uint16_t stockLocate_;
    std::uint64_t timestamp_;
};

struct SystemEvent { Header header_; char eventCode_; };                       // 'S'
struct StockDirectory { Header header_; std::array<char, 8> stock_; };          // 'R'
// 'H': trading state 'H' halted, 'P' paused, 'Q' quotation only, 'T' trading.
struct StockTradingAction { Header header_; char tradingState_; };
struct AddOrder                                                                 // 'A' and 'F'
{
    Header header_;
    std::uint64_t orderReference_;
    char side_;  // 'B' or 'S'
    std::uint32_t shares_;
    std::uint32_t price_;
};
struct OrderExecuted { Header header_; std::uint64_t orderReference_; std::uint32_t shares_; };            // 'E'
struct OrderExecutedWithPrice { Header header_; std::uint64_t orderReference_; std::uint32_t shares_; };   // 'C'
struct OrderCancel { Header header_; std::uint64_t orderReference_; std::uint32_t shares_; };              // 'X'
struct OrderDelete { Header header_; std::uint64_t orderReference_; };                                     // 'D'
struct OrderReplace                                                                                        // 'U'
{
    Header header_;
    std::uint64_t originalOrderReference_;
    std::uint64_t newOrderReference_;
    std::uint32_t shares_;
    std::uint32_t price_;
};

namespace detail
{

template <typename T>
inline T LoadBigEndian(const std::uint8_t* p)
{
    T value{};
    for (std::size_t i = 0; i < sizeof(T); ++i)
        value = static_cast<T>((value << 8) | p[i]);
    return value;
}

inline std::uint64_t Load48(const std::uint8_t* p)
{
    return (std::uint64_t{ LoadBigEndian<std::uint16_t>(p) } << 32) | LoadBigEndian<std::uint32_t>(p + 2);
}

} // namespace detail

// Body length (without the 2-byte length prefix) of each message type in ITCH 5.0,
// used to reject malformed input. 0 = unknown type.
constexpr std::uint16_t ExpectedLength(char type)
{
    switch (type)
    {
    case 'S': return 12; case 'R': return 39; case 'H': return 25; case 'Y': return 20;
    case 'L': return 26; case 'V': return 35; case 'W': return 12; case 'K': return 28;
    case 'J': return 35; case 'h': return 21; case 'A': return 36; case 'F': return 40;
    case 'E': return 31; case 'C': return 36; case 'X': return 23; case 'D': return 19;
    case 'U': return 35; case 'P': return 44; case 'Q': return 40; case 'B': return 19;
    case 'I': return 50; case 'N': return 20; case 'O': return 48;
    default: return 0;
    }
}

} // namespace ob::itch
