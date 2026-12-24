// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// Glue between the ITCH decoder and a book implementation.
//
// Book adapters expose one uniform interface so the same feed, benchmark and
// differential checks run against every implementation:
//
//   bool          add(ref, locate, buy, shares, price)
//   ReduceOutcome reduce(ref, locate, shares)
//   bool          remove(ref, locate)
//   bool          replace(orig, ref, locate, shares, price)
//   void          levels(locate, buy, depth, out)     // best first
//   size_t        order_count()

#include "itch/Itch.hpp"
#include "l3/L3Book.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tickwire::l3 {

struct LevelView {
    std::uint32_t price;
    std::uint64_t shares;
    bool operator==(const LevelView&) const = default;
};

template <class Book>
class L3Adapter {
public:
    explicit L3Adapter(std::size_t expected_live_orders = 1u << 22) : book(expected_live_orders) {}

    static std::string name() { return Book::name(); }

    bool add(std::uint64_t ref, std::uint16_t locate, bool buy, std::uint32_t shares, std::uint32_t price) {
        return book.add(ref, locate, buy, shares, price);
    }
    ReduceOutcome reduce(std::uint64_t ref, std::uint16_t, std::uint32_t shares) { return book.reduce(ref, shares); }
    bool remove(std::uint64_t ref, std::uint16_t) { return book.remove(ref); }
    bool replace(std::uint64_t orig, std::uint64_t ref, std::uint16_t, std::uint32_t shares, std::uint32_t price) {
        return book.replace(orig, ref, shares, price);
    }

    void levels(std::uint16_t locate, bool buy, std::size_t depth, std::vector<LevelView>& out) const {
        out.clear();
        auto take = [&](const Level& lv) {
            if (out.size() >= depth) {
                return false;
            }
            out.push_back({lv.price, lv.shares});
            return true;
        };
        const auto& b = book.book(locate);
        if (buy) {
            b.bids.for_each_best_first(take);
        } else {
            b.asks.for_each_best_first(take);
        }
    }

    std::size_t order_count() const { return book.order_count(); }

    Book book;
};

struct FeedStats {
    std::uint64_t adds = 0;
    std::uint64_t executions = 0;
    std::uint64_t executions_with_price = 0;
    std::uint64_t cancels = 0;
    std::uint64_t deletes = 0;
    std::uint64_t replaces = 0;
    std::uint64_t duplicate_adds = 0;
    std::uint64_t missing_refs = 0;  // E/C/X/D/U referencing no live order
    std::uint64_t overfills = 0;     // reduce larger than the order's shares

    std::uint64_t book_events() const {
        return adds + executions + executions_with_price + cancels + deletes + replaces;
    }
};

// ITCH handler that applies order events to a book adapter. `Probe` brackets
// each book operation (used by the latency benchmark; NullProbe compiles away).
struct NullProbe {
    void begin() noexcept {}
    void end(char) noexcept {}
};

template <class Adapter, class Probe = NullProbe>
class BookFeed {
public:
    BookFeed(Adapter& book, Probe probe = {}) : book_(book), probe_(probe) {}

    void on_add(const itch::AddOrder& m) {
        probe_.begin();
        const bool ok = book_.add(m.ref, m.h.locate, m.side == 'B', m.shares, m.price);
        probe_.end('A');
        ++stats_.adds;
        stats_.duplicate_adds += !ok;
    }

    void on_executed(const itch::OrderExecuted& m) {
        probe_.begin();
        const auto r = book_.reduce(m.ref, m.h.locate, m.shares);
        probe_.end('E');
        ++stats_.executions;
        account(r);
    }

    void on_executed_with_price(const itch::OrderExecutedWithPrice& m) {
        probe_.begin();
        const auto r = book_.reduce(m.ref, m.h.locate, m.shares);
        probe_.end('C');
        ++stats_.executions_with_price;
        account(r);
    }

    void on_cancel(const itch::OrderCancel& m) {
        probe_.begin();
        const auto r = book_.reduce(m.ref, m.h.locate, m.shares);
        probe_.end('X');
        ++stats_.cancels;
        account(r);
    }

    void on_delete(const itch::OrderDelete& m) {
        probe_.begin();
        const bool ok = book_.remove(m.ref, m.h.locate);
        probe_.end('D');
        ++stats_.deletes;
        stats_.missing_refs += !ok;
    }

    void on_replace(const itch::OrderReplace& m) {
        probe_.begin();
        const bool ok = book_.replace(m.orig_ref, m.new_ref, m.h.locate, m.shares, m.price);
        probe_.end('U');
        ++stats_.replaces;
        stats_.missing_refs += !ok;
    }

    const FeedStats& stats() const noexcept { return stats_; }
    Probe& probe() noexcept { return probe_; }

private:
    void account(ReduceOutcome r) noexcept {
        stats_.missing_refs += r == ReduceOutcome::NotFound;
        stats_.overfills += r == ReduceOutcome::Overfill;
    }

    Adapter& book_;
    Probe probe_;
    FeedStats stats_;
};

}  // namespace tickwire::l3
