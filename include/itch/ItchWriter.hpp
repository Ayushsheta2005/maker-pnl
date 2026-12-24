// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// ITCH 5.0 encoder producing the same length-prefixed binary layout NASDAQ
// publishes. Used by unit tests, the fuzzer seed corpus, and the synthetic
// feed generator, so the decoder is always exercised against exact wire bytes.

#include "itch/Itch.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace tickwire::itch {

class Writer {
public:
    std::vector<std::uint8_t>& bytes() noexcept { return buf_; }
    const std::vector<std::uint8_t>& bytes() const noexcept { return buf_; }
    void clear() noexcept { buf_.clear(); }

    void system_event(std::uint64_t ts, char code) {
        begin('S', 0, ts);
        u8(static_cast<std::uint8_t>(code));
        end();
    }

    void stock_directory(std::uint16_t locate, std::uint64_t ts, std::string_view stock,
                         std::uint32_t round_lot = 100) {
        begin('R', locate, ts);
        sym(stock);
        u8('Q');  // market category: NASDAQ Global Select
        u8('N');  // financial status: normal
        u32(round_lot);
        u8('N');
        u8('C');
        u8('Z');
        u8(' ');
        u8('P');
        u8('N');
        u8(' ');
        u8('1');
        u8('N');
        u32(0);
        u8('N');
        end();
    }

    void trading_action(std::uint16_t locate, std::uint64_t ts, std::string_view stock, char state) {
        begin('H', locate, ts);
        sym(stock);
        u8(static_cast<std::uint8_t>(state));
        u8(' ');
        raw("    ");
        end();
    }

    void add(std::uint16_t locate, std::uint64_t ts, std::uint64_t ref, char side,
             std::uint32_t shares, std::string_view stock, std::uint32_t price,
             std::string_view mpid = {}) {
        begin(mpid.empty() ? 'A' : 'F', locate, ts);
        u64(ref);
        u8(static_cast<std::uint8_t>(side));
        u32(shares);
        sym(stock);
        u32(price);
        if (!mpid.empty()) {
            fixed(mpid, 4);
        }
        end();
    }

    void executed(std::uint16_t locate, std::uint64_t ts, std::uint64_t ref,
                  std::uint32_t shares, std::uint64_t match) {
        begin('E', locate, ts);
        u64(ref);
        u32(shares);
        u64(match);
        end();
    }

    void executed_with_price(std::uint16_t locate, std::uint64_t ts, std::uint64_t ref,
                             std::uint32_t shares, std::uint64_t match, char printable,
                             std::uint32_t price) {
        begin('C', locate, ts);
        u64(ref);
        u32(shares);
        u64(match);
        u8(static_cast<std::uint8_t>(printable));
        u32(price);
        end();
    }

    void cancel(std::uint16_t locate, std::uint64_t ts, std::uint64_t ref, std::uint32_t shares) {
        begin('X', locate, ts);
        u64(ref);
        u32(shares);
        end();
    }

    void del(std::uint16_t locate, std::uint64_t ts, std::uint64_t ref) {
        begin('D', locate, ts);
        u64(ref);
        end();
    }

    void replace(std::uint16_t locate, std::uint64_t ts, std::uint64_t orig, std::uint64_t ref,
                 std::uint32_t shares, std::uint32_t price) {
        begin('U', locate, ts);
        u64(orig);
        u64(ref);
        u32(shares);
        u32(price);
        end();
    }

    void trade(std::uint16_t locate, std::uint64_t ts, char side, std::uint32_t shares,
               std::string_view stock, std::uint32_t price, std::uint64_t match) {
        begin('P', locate, ts);
        u64(0);
        u8(static_cast<std::uint8_t>(side));
        u32(shares);
        sym(stock);
        u32(price);
        u64(match);
        end();
    }

    void cross_trade(std::uint16_t locate, std::uint64_t ts, std::uint64_t shares,
                     std::string_view stock, std::uint32_t price, std::uint64_t match, char type) {
        begin('Q', locate, ts);
        u64(shares);
        sym(stock);
        u32(price);
        u64(match);
        u8(static_cast<std::uint8_t>(type));
        end();
    }

    // Raw frame with an arbitrary body, for malformed-input tests.
    void raw_frame(const std::vector<std::uint8_t>& body) {
        u16(static_cast<std::uint16_t>(body.size()));
        buf_.insert(buf_.end(), body.begin(), body.end());
    }

private:
    void begin(char type, std::uint16_t locate, std::uint64_t ts) {
        len_at_ = buf_.size();
        u16(0);
        u8(static_cast<std::uint8_t>(type));
        u16(locate);
        u16(0);  // tracking number
        u16(static_cast<std::uint16_t>(ts >> 32));
        u32(static_cast<std::uint32_t>(ts));
    }

    void end() {
        const auto len = static_cast<std::uint16_t>(buf_.size() - len_at_ - 2);
        buf_[len_at_] = static_cast<std::uint8_t>(len >> 8);
        buf_[len_at_ + 1] = static_cast<std::uint8_t>(len);
    }

    void u8(std::uint8_t v) { buf_.push_back(v); }
    void u16(std::uint16_t v) { u8(static_cast<std::uint8_t>(v >> 8)); u8(static_cast<std::uint8_t>(v)); }
    void u32(std::uint32_t v) { u16(static_cast<std::uint16_t>(v >> 16)); u16(static_cast<std::uint16_t>(v)); }
    void u64(std::uint64_t v) { u32(static_cast<std::uint32_t>(v >> 32)); u32(static_cast<std::uint32_t>(v)); }
    void raw(std::string_view s) { buf_.insert(buf_.end(), s.begin(), s.end()); }
    void fixed(std::string_view s, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            u8(static_cast<std::uint8_t>(i < s.size() ? s[i] : ' '));
        }
    }
    void sym(std::string_view s) { fixed(s, 8); }

    std::vector<std::uint8_t> buf_;
    std::size_t len_at_ = 0;
};

}  // namespace tickwire::itch
