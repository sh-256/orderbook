#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "ItchMessages.h"

namespace ob::itch
{

struct ParseStats
{
    std::uint64_t messages_{ 0 };
    std::uint64_t bookMessages_{ 0 };  // A/F/E/C/X/D/U
    std::uint64_t malformed_{ 0 };
};

// Zero-copy parser for the binary ITCH 5.0 file format, where each message is preceded by
// a 2-byte big-endian length. Parse() consumes as many complete messages as the buffer holds
// and returns the number of bytes used; the caller keeps the unconsumed tail and appends the
// next chunk after it. Each decoded message is passed to the handler by value; types that do
// not affect the book (trades, auctions, admin messages) are counted and skipped.
//
// Handler must provide: OnSystemEvent, OnStockDirectory, OnStockTradingAction, OnAddOrder, OnOrderExecuted,
// OnOrderExecutedWithPrice, OnOrderCancel, OnOrderDelete, OnOrderReplace.
template <typename Handler>
class Parser
{
public:
    explicit Parser(Handler& handler) : handler_{ handler } { }

    std::size_t Parse(std::span<const std::uint8_t> buffer)
    {
        using detail::LoadBigEndian;
        using detail::Load48;

        std::size_t offset = 0;
        while (buffer.size() - offset >= 2)
        {
            const std::uint16_t length = LoadBigEndian<std::uint16_t>(buffer.data() + offset);
            if (buffer.size() - offset - 2 < length)
                break;  // incomplete message: wait for more data
            const std::uint8_t* m = buffer.data() + offset + 2;
            offset += 2u + length;
            ++stats_.messages_;

            if (length == 0 || ExpectedLength(static_cast<char>(m[0])) != length)
            {
                ++stats_.malformed_;
                continue;
            }

            const Header header{ static_cast<char>(m[0]), LoadBigEndian<std::uint16_t>(m + 1), Load48(m + 5) };
            switch (header.type_)
            {
            case 'S':
                handler_.OnSystemEvent(SystemEvent{ header, static_cast<char>(m[11]) });
                break;
            case 'R':
            {
                StockDirectory directory{ header, {} };
                std::memcpy(directory.stock_.data(), m + 11, 8);
                handler_.OnStockDirectory(directory);
                break;
            }
            case 'H':
                handler_.OnStockTradingAction(StockTradingAction{ header, static_cast<char>(m[19]) });
                break;
            case 'A':
            case 'F':
                ++stats_.bookMessages_;
                handler_.OnAddOrder(AddOrder{ header, LoadBigEndian<std::uint64_t>(m + 11), static_cast<char>(m[19]),
                    LoadBigEndian<std::uint32_t>(m + 20), LoadBigEndian<std::uint32_t>(m + 32) });
                break;
            case 'E':
                ++stats_.bookMessages_;
                handler_.OnOrderExecuted(OrderExecuted{ header, LoadBigEndian<std::uint64_t>(m + 11),
                    LoadBigEndian<std::uint32_t>(m + 19) });
                break;
            case 'C':
                ++stats_.bookMessages_;
                handler_.OnOrderExecutedWithPrice(OrderExecutedWithPrice{ header, LoadBigEndian<std::uint64_t>(m + 11),
                    LoadBigEndian<std::uint32_t>(m + 19) });
                break;
            case 'X':
                ++stats_.bookMessages_;
                handler_.OnOrderCancel(OrderCancel{ header, LoadBigEndian<std::uint64_t>(m + 11),
                    LoadBigEndian<std::uint32_t>(m + 19) });
                break;
            case 'D':
                ++stats_.bookMessages_;
                handler_.OnOrderDelete(OrderDelete{ header, LoadBigEndian<std::uint64_t>(m + 11) });
                break;
            case 'U':
                ++stats_.bookMessages_;
                handler_.OnOrderReplace(OrderReplace{ header, LoadBigEndian<std::uint64_t>(m + 11),
                    LoadBigEndian<std::uint64_t>(m + 19), LoadBigEndian<std::uint32_t>(m + 27),
                    LoadBigEndian<std::uint32_t>(m + 31) });
                break;
            default:
                break;
            }
        }
        return offset;
    }

    const ParseStats& Stats() const { return stats_; }

private:
    Handler& handler_;
    ParseStats stats_;
};

} // namespace ob::itch
