// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// NASDAQ TotalView-ITCH 5.0 decoder.
//
// Input is the binary file format NASDAQ publishes: a sequence of frames,
// each a 2-byte big-endian length followed by one ITCH message. Decoding is
// zero-copy: fields are read straight out of the caller's buffer (normally an
// mmap of the file), byte-swapped from network order, and handed to the
// handler as a small value struct.
//
// The handler is a template parameter, so dispatch is a switch plus inlined
// calls: no virtual functions, no allocation. A handler only implements the
// messages it cares about; decoding of every other type is compiled out.
//
// Every read is bounds-checked against the frame, so truncated or corrupt
// input is counted and skipped, never read past (see fuzz/fuzz_itch.cpp).

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace tickwire::itch {

// ---------------------------------------------------------------- byte order

inline std::uint16_t be16(const std::uint8_t* p) noexcept {
    std::uint16_t v;
    std::memcpy(&v, p, sizeof v);
    return __builtin_bswap16(v);
}

inline std::uint32_t be32(const std::uint8_t* p) noexcept {
    std::uint32_t v;
    std::memcpy(&v, p, sizeof v);
    return __builtin_bswap32(v);
}

inline std::uint64_t be64(const std::uint8_t* p) noexcept {
    std::uint64_t v;
    std::memcpy(&v, p, sizeof v);
    return __builtin_bswap64(v);
}

// 6-byte nanoseconds-since-midnight timestamp.
inline std::uint64_t be48(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint64_t>(be16(p)) << 32) | be32(p + 2);
}

// ------------------------------------------------------------- message types

// Total message length (type byte included) for each ITCH 5.0 type; 0 means
// the type is not defined by the specification.
inline constexpr std::array<std::uint8_t, 256> kMessageLength = [] {
    std::array<std::uint8_t, 256> t{};
    t['S'] = 12;  // System Event
    t['R'] = 39;  // Stock Directory
    t['H'] = 25;  // Stock Trading Action
    t['Y'] = 20;  // Reg SHO Short Sale Price Test Restricted Indicator
    t['L'] = 26;  // Market Participant Position
    t['V'] = 35;  // MWCB Decline Level
    t['W'] = 12;  // MWCB Status
    t['K'] = 28;  // IPO Quoting Period Update
    t['J'] = 35;  // LULD Auction Collar
    t['h'] = 21;  // Operational Halt
    t['A'] = 36;  // Add Order, no MPID attribution
    t['F'] = 40;  // Add Order with MPID attribution
    t['E'] = 31;  // Order Executed
    t['C'] = 36;  // Order Executed With Price
    t['X'] = 23;  // Order Cancel
    t['D'] = 19;  // Order Delete
    t['U'] = 35;  // Order Replace
    t['P'] = 44;  // Trade (non-cross)
    t['Q'] = 40;  // Cross Trade
    t['B'] = 19;  // Broken Trade
    t['I'] = 50;  // Net Order Imbalance Indicator
    t['N'] = 20;  // Retail Price Improvement Indicator
    t['O'] = 48;  // Direct Listing with Capital Raise Price Discovery
    return t;
}();

using Symbol = std::array<char, 8>;  // right-padded with spaces

inline std::string_view symbol_view(const Symbol& s) noexcept {
    std::size_t n = s.size();
    while (n > 0 && s[n - 1] == ' ') {
        --n;
    }
    return {s.data(), n};
}

struct Header {
    char type;
    std::uint16_t locate;
    std::uint16_t tracking;
    std::uint64_t timestamp;  // ns since midnight
};

struct SystemEvent { Header h; char event_code; };

struct StockDirectory {
    Header h;
    Symbol stock;
    char market_category;
    char financial_status;
    std::uint32_t round_lot_size;
    char round_lots_only;
    char issue_classification;
    std::array<char, 2> issue_subtype;
    char authenticity;
    char short_sale_threshold;
    char ipo_flag;
    char luld_tier;
    char etp_flag;
    std::uint32_t etp_leverage;
    char inverse;
};

struct StockTradingAction { Header h; Symbol stock; char state; std::array<char, 4> reason; };
struct RegSho { Header h; Symbol stock; char action; };
struct MarketParticipantPosition {
    Header h; std::array<char, 4> mpid; Symbol stock; char primary; char mode; char state;
};
struct MwcbDecline { Header h; std::uint64_t level1, level2, level3; };
struct MwcbStatus { Header h; char breached_level; };
struct IpoQuotingPeriod {
    Header h; Symbol stock; std::uint32_t release_time; char qualifier; std::uint32_t price;
};
struct LuldCollar {
    Header h; Symbol stock; std::uint32_t reference, upper, lower, extension;
};
struct OperationalHalt { Header h; Symbol stock; char market_code; char action; };

struct AddOrder {
    Header h;
    std::uint64_t ref;
    char side;  // 'B' or 'S'
    std::uint32_t shares;
    Symbol stock;
    std::uint32_t price;  // 4 implied decimals
    std::array<char, 4> attribution;  // 'F' only; spaces for 'A'
};

struct OrderExecuted { Header h; std::uint64_t ref; std::uint32_t shares; std::uint64_t match; };
struct OrderExecutedWithPrice {
    Header h; std::uint64_t ref; std::uint32_t shares; std::uint64_t match;
    char printable; std::uint32_t price;
};
struct OrderCancel { Header h; std::uint64_t ref; std::uint32_t shares; };
struct OrderDelete { Header h; std::uint64_t ref; };
struct OrderReplace {
    Header h; std::uint64_t orig_ref; std::uint64_t new_ref; std::uint32_t shares; std::uint32_t price;
};
struct Trade {
    Header h; std::uint64_t ref; char side; std::uint32_t shares; Symbol stock;
    std::uint32_t price; std::uint64_t match;
};
struct CrossTrade {
    Header h; std::uint64_t shares; Symbol stock; std::uint32_t price; std::uint64_t match; char cross_type;
};
struct BrokenTrade { Header h; std::uint64_t match; };
struct Noii {
    Header h; std::uint64_t paired; std::uint64_t imbalance; char direction; Symbol stock;
    std::uint32_t far_price, near_price, reference_price; char cross_type; char variation;
};
struct Rpii { Header h; Symbol stock; char interest; };
struct DirectListing {
    Header h; Symbol stock; char eligible; std::uint32_t min_price, max_price, near_price;
    std::uint64_t near_time; std::uint32_t lower_collar, upper_collar;
};

// ------------------------------------------------------------------ decoding

namespace detail {

inline Header header(const std::uint8_t* p) noexcept {
    return {static_cast<char>(p[0]), be16(p + 1), be16(p + 3), be48(p + 5)};
}

inline Symbol symbol(const std::uint8_t* p) noexcept {
    Symbol s;
    std::memcpy(s.data(), p, s.size());
    return s;
}

template <std::size_t N>
std::array<char, N> chars(const std::uint8_t* p) noexcept {
    std::array<char, N> a;
    std::memcpy(a.data(), p, N);
    return a;
}

inline char ch(const std::uint8_t* p) noexcept { return static_cast<char>(*p); }

}  // namespace detail

// Body offsets below follow the ITCH 5.0 specification tables; every message
// starts with the 11-byte header (type, locate, tracking, 6-byte timestamp).

inline AddOrder decode_add(const std::uint8_t* p) noexcept {
    using namespace detail;
    AddOrder m{header(p), be64(p + 11), ch(p + 19), be32(p + 20), symbol(p + 24), be32(p + 32), {' ', ' ', ' ', ' '}};
    if (m.h.type == 'F') {
        m.attribution = chars<4>(p + 36);
    }
    return m;
}

inline OrderExecuted decode_executed(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11), be32(p + 19), be64(p + 23)};
}

inline OrderExecutedWithPrice decode_executed_with_price(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11), be32(p + 19), be64(p + 23), detail::ch(p + 31), be32(p + 32)};
}

inline OrderCancel decode_cancel(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11), be32(p + 19)};
}

inline OrderDelete decode_delete(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11)};
}

inline OrderReplace decode_replace(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11), be64(p + 19), be32(p + 27), be32(p + 31)};
}

inline Trade decode_trade(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), be64(p + 11), ch(p + 19), be32(p + 20), symbol(p + 24), be32(p + 32), be64(p + 36)};
}

inline CrossTrade decode_cross_trade(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), be64(p + 11), symbol(p + 19), be32(p + 27), be64(p + 31), ch(p + 39)};
}

inline BrokenTrade decode_broken_trade(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11)};
}

inline Noii decode_noii(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), be64(p + 11), be64(p + 19), ch(p + 27), symbol(p + 28),
            be32(p + 36), be32(p + 40), be32(p + 44), ch(p + 48), ch(p + 49)};
}

inline SystemEvent decode_system_event(const std::uint8_t* p) noexcept {
    return {detail::header(p), detail::ch(p + 11)};
}

inline StockDirectory decode_stock_directory(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), symbol(p + 11), ch(p + 19), ch(p + 20), be32(p + 21), ch(p + 25), ch(p + 26),
            chars<2>(p + 27), ch(p + 29), ch(p + 30), ch(p + 31), ch(p + 32), ch(p + 33),
            be32(p + 34), ch(p + 38)};
}

inline StockTradingAction decode_trading_action(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), symbol(p + 11), ch(p + 19), chars<4>(p + 21)};
}

inline RegSho decode_reg_sho(const std::uint8_t* p) noexcept {
    return {detail::header(p), detail::symbol(p + 11), detail::ch(p + 19)};
}

inline MarketParticipantPosition decode_mpp(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), chars<4>(p + 11), symbol(p + 15), ch(p + 23), ch(p + 24), ch(p + 25)};
}

inline MwcbDecline decode_mwcb_decline(const std::uint8_t* p) noexcept {
    return {detail::header(p), be64(p + 11), be64(p + 19), be64(p + 27)};
}

inline MwcbStatus decode_mwcb_status(const std::uint8_t* p) noexcept {
    return {detail::header(p), detail::ch(p + 11)};
}

inline IpoQuotingPeriod decode_ipo(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), symbol(p + 11), be32(p + 19), ch(p + 23), be32(p + 24)};
}

inline LuldCollar decode_luld(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), symbol(p + 11), be32(p + 19), be32(p + 23), be32(p + 27), be32(p + 31)};
}

inline OperationalHalt decode_operational_halt(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), symbol(p + 11), ch(p + 19), ch(p + 20)};
}

inline Rpii decode_rpii(const std::uint8_t* p) noexcept {
    return {detail::header(p), detail::symbol(p + 11), detail::ch(p + 19)};
}

inline DirectListing decode_direct_listing(const std::uint8_t* p) noexcept {
    using namespace detail;
    return {header(p), symbol(p + 11), ch(p + 19), be32(p + 20), be32(p + 24), be32(p + 28),
            be64(p + 32), be32(p + 40), be32(p + 44)};
}

// ------------------------------------------------------------------- parsing

struct ParseStats {
    std::uint64_t frames = 0;
    std::uint64_t messages = 0;      // well-formed messages dispatched
    std::uint64_t unknown_type = 0;  // frame whose type byte is not in the spec
    std::uint64_t bad_length = 0;    // frame length disagrees with the spec
    std::uint64_t truncated = 0;     // input ended inside a frame (0 or 1)
    std::uint64_t bytes = 0;         // bytes consumed
    std::array<std::uint64_t, 256> by_type{};
};

// Dispatches one message whose length has already been validated. Each
// on_* hook is optional.
template <class Handler>
inline void dispatch(const std::uint8_t* p, Handler& h) {
    switch (static_cast<char>(p[0])) {
    case 'A':
    case 'F':
        if constexpr (requires { h.on_add(decode_add(p)); }) h.on_add(decode_add(p));
        break;
    case 'E':
        if constexpr (requires { h.on_executed(decode_executed(p)); }) h.on_executed(decode_executed(p));
        break;
    case 'C':
        if constexpr (requires { h.on_executed_with_price(decode_executed_with_price(p)); })
            h.on_executed_with_price(decode_executed_with_price(p));
        break;
    case 'X':
        if constexpr (requires { h.on_cancel(decode_cancel(p)); }) h.on_cancel(decode_cancel(p));
        break;
    case 'D':
        if constexpr (requires { h.on_delete(decode_delete(p)); }) h.on_delete(decode_delete(p));
        break;
    case 'U':
        if constexpr (requires { h.on_replace(decode_replace(p)); }) h.on_replace(decode_replace(p));
        break;
    case 'P':
        if constexpr (requires { h.on_trade(decode_trade(p)); }) h.on_trade(decode_trade(p));
        break;
    case 'Q':
        if constexpr (requires { h.on_cross_trade(decode_cross_trade(p)); }) h.on_cross_trade(decode_cross_trade(p));
        break;
    case 'B':
        if constexpr (requires { h.on_broken_trade(decode_broken_trade(p)); }) h.on_broken_trade(decode_broken_trade(p));
        break;
    case 'I':
        if constexpr (requires { h.on_noii(decode_noii(p)); }) h.on_noii(decode_noii(p));
        break;
    case 'S':
        if constexpr (requires { h.on_system_event(decode_system_event(p)); }) h.on_system_event(decode_system_event(p));
        break;
    case 'R':
        if constexpr (requires { h.on_stock_directory(decode_stock_directory(p)); })
            h.on_stock_directory(decode_stock_directory(p));
        break;
    case 'H':
        if constexpr (requires { h.on_trading_action(decode_trading_action(p)); }) h.on_trading_action(decode_trading_action(p));
        break;
    case 'Y':
        if constexpr (requires { h.on_reg_sho(decode_reg_sho(p)); }) h.on_reg_sho(decode_reg_sho(p));
        break;
    case 'L':
        if constexpr (requires { h.on_mpp(decode_mpp(p)); }) h.on_mpp(decode_mpp(p));
        break;
    case 'V':
        if constexpr (requires { h.on_mwcb_decline(decode_mwcb_decline(p)); }) h.on_mwcb_decline(decode_mwcb_decline(p));
        break;
    case 'W':
        if constexpr (requires { h.on_mwcb_status(decode_mwcb_status(p)); }) h.on_mwcb_status(decode_mwcb_status(p));
        break;
    case 'K':
        if constexpr (requires { h.on_ipo(decode_ipo(p)); }) h.on_ipo(decode_ipo(p));
        break;
    case 'J':
        if constexpr (requires { h.on_luld(decode_luld(p)); }) h.on_luld(decode_luld(p));
        break;
    case 'h':
        if constexpr (requires { h.on_operational_halt(decode_operational_halt(p)); })
            h.on_operational_halt(decode_operational_halt(p));
        break;
    case 'N':
        if constexpr (requires { h.on_rpii(decode_rpii(p)); }) h.on_rpii(decode_rpii(p));
        break;
    case 'O':
        if constexpr (requires { h.on_direct_listing(decode_direct_listing(p)); }) h.on_direct_listing(decode_direct_listing(p));
        break;
    default:
        break;
    }
}

// Splits a length-prefixed byte stream into frames, validates each frame
// against the specification, and dispatches it. Returns the number of bytes
// consumed; a trailing partial frame is left unconsumed and counted.
template <class Handler>
std::size_t parse(const std::uint8_t* data, std::size_t size, Handler& h, ParseStats& stats) {
    std::size_t pos = 0;
    while (pos + 2 <= size) {
        const std::size_t len = be16(data + pos);
        if (pos + 2 + len > size) {
            ++stats.truncated;
            break;
        }
        const std::uint8_t* msg = data + pos + 2;
        pos += 2 + len;
        ++stats.frames;
        if (len == 0) {
            ++stats.bad_length;
            continue;
        }
        const std::uint8_t type = msg[0];
        const std::size_t expected = kMessageLength[type];
        if (expected == 0) {
            ++stats.unknown_type;
            continue;
        }
        if (len != expected) {
            ++stats.bad_length;
            continue;
        }
        ++stats.messages;
        ++stats.by_type[type];
        dispatch(msg, h);
    }
    if (pos < size && pos + 2 > size) {
        ++stats.truncated;
    }
    stats.bytes += pos;
    return pos;
}

// Iterator-style access for code that wants one frame at a time (the feed
// handler thread). next() returns nullptr at end of input or on a frame that
// cannot be bounds-checked.
class FrameReader {
public:
    FrameReader(const std::uint8_t* data, std::size_t size) noexcept : data_(data), size_(size) {}

    // Returns a pointer to a validated message (type byte first) and skips
    // malformed frames.
    const std::uint8_t* next() noexcept {
        while (pos_ + 2 <= size_) {
            const std::size_t len = be16(data_ + pos_);
            if (pos_ + 2 + len > size_) {
                pos_ = size_;
                return nullptr;
            }
            const std::uint8_t* msg = data_ + pos_ + 2;
            pos_ += 2 + len;
            if (len != 0 && kMessageLength[msg[0]] == len) {
                return msg;
            }
        }
        return nullptr;
    }

    std::size_t position() const noexcept { return pos_; }

private:
    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t pos_ = 0;
};

}  // namespace tickwire::itch
