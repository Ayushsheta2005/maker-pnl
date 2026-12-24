// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// Market-by-order (L3) book for every instrument on a feed, built from
// exchange order events (add / execute / cancel / delete / replace).
//
// Layout:
//   - one pool of 32-byte order nodes shared by all instruments, recycled
//     LIFO through a free list so a freshly freed (cache-hot) slot is reused
//     first;
//   - an order-reference index (policy) mapping ref -> pool slot;
//   - per instrument, per side, a price-level container (policy). Each level
//     owns an intrusive doubly-linked FIFO of its orders, so time priority is
//     explicit and queue position can be queried.
//
// The book is feed-driven: it never matches. Executions arrive as explicit
// messages from the exchange, which has already matched.
//
// Hot-path operations perform no heap allocation once the pool, index and
// level vectors have grown to the day's working set.

#include "l3/HotArray.hpp"
#include "l3/OrderIndex.hpp"
#include "l3/PriceLevels.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace tickwire::l3 {

enum class ReduceOutcome : std::uint8_t { NotFound, Reduced, Removed, Overfill };

struct OrderNode {
    std::uint64_t ref;
    std::uint32_t price;
    std::uint32_t shares;
    std::uint32_t prev;
    std::uint32_t next;
    std::uint32_t seq;     // global arrival sequence: lower = earlier priority
    std::uint16_t locate;
    std::uint8_t side;     // 0 = buy, 1 = sell
    std::uint8_t pad;
};
static_assert(sizeof(OrderNode) == 32);

template <class Index, template <class> class Levels>
class L3Book {
public:
    using BidLevels = Levels<BidOrder>;
    using AskLevels = Levels<AskOrder>;

    struct SymbolBook {
        BidLevels bids;
        AskLevels asks;
    };

    static constexpr std::size_t kMaxLocate = 1u << 16;

    explicit L3Book(std::size_t expected_live_orders = 1u << 22)
        : index_(expected_live_orders), books_(kMaxLocate) {
        pool_.reserve(expected_live_orders);
        free_.reserve(expected_live_orders);
    }

    static std::string name() { return std::string(Levels<BidOrder>::name()) + " + " + Index::name(); }

    bool add(std::uint64_t ref, std::uint16_t locate, bool buy, std::uint32_t shares, std::uint32_t price) {
        const std::uint32_t slot = allocate();
        if (!index_.insert(ref, slot)) [[unlikely]] {
            free_.push_back(slot);
            return false;
        }
        OrderNode& o = pool_[slot];
        o = {ref, price, shares, kNoSlot, kNoSlot, next_seq_++, locate, static_cast<std::uint8_t>(buy ? 0 : 1), 0};
        SymbolBook& b = books_[locate];
        if (buy) {
            append(b.bids.find_or_insert(price), slot);
        } else {
            append(b.asks.find_or_insert(price), slot);
        }
        return true;
    }

    // Execution or partial cancel: removes `shares` from the order, deleting
    // it when nothing is left.
    ReduceOutcome reduce(std::uint64_t ref, std::uint32_t shares) {
        const std::uint32_t slot = index_.find(ref);
        if (slot == kNoSlot) [[unlikely]] {
            return ReduceOutcome::NotFound;
        }
        OrderNode& o = pool_[slot];
        if (shares >= o.shares) {
            const bool over = shares > o.shares;
            erase(slot, o);
            return over ? ReduceOutcome::Overfill : ReduceOutcome::Removed;
        }
        o.shares -= shares;
        SymbolBook& b = books_[o.locate];
        Level* lv = o.side == 0 ? b.bids.find(o.price) : b.asks.find(o.price);
        lv->shares -= shares;
        return ReduceOutcome::Reduced;
    }

    bool remove(std::uint64_t ref) {
        const std::uint32_t slot = index_.find(ref);
        if (slot == kNoSlot) [[unlikely]] {
            return false;
        }
        erase(slot, pool_[slot]);
        return true;
    }

    // Cancel-replace: the new order keeps the side and instrument of the
    // original, takes a new reference, and loses time priority.
    bool replace(std::uint64_t orig, std::uint64_t ref, std::uint32_t shares, std::uint32_t price) {
        const std::uint32_t slot = index_.find(orig);
        if (slot == kNoSlot) [[unlikely]] {
            return false;
        }
        OrderNode& o = pool_[slot];
        const std::uint16_t locate = o.locate;
        const bool buy = o.side == 0;
        erase(slot, o);
        return add(ref, locate, buy, shares, price);
    }

    // Empties every instrument but keeps all memory. Used before a snapshot
    // rebuilds the book.
    void clear() noexcept {
        for (auto& b : books_) {
            b.bids.clear();
            b.asks.clear();
        }
        index_.clear();
        pool_.clear();
        free_.clear();
    }

    const OrderNode* find(std::uint64_t ref) const noexcept {
        const std::uint32_t slot = index_.find(ref);
        return slot == kNoSlot ? nullptr : &pool_[slot];
    }

    const OrderNode& node(std::uint32_t slot) const noexcept { return pool_[slot]; }
    const SymbolBook& book(std::uint16_t locate) const noexcept { return books_[locate]; }
    std::size_t order_count() const noexcept { return index_.size(); }
    // Sequence number the next added order will receive. Every resting order
    // has a smaller one, so it marks a queue position "behind everything now".
    std::uint32_t next_seq() const noexcept { return next_seq_; }
    std::size_t peak_pool() const noexcept { return pool_.size(); }
    const Index& index() const noexcept { return index_; }
    bool huge_pages() const noexcept { return pool_.huge_pages(); }

    // Walks the orders of a level oldest-first.
    template <class F>
    void for_each_order(const Level& lv, F&& f) const {
        for (std::uint32_t s = lv.head; s != kNoSlot; s = pool_[s].next) {
            f(pool_[s]);
        }
    }

private:
    std::uint32_t allocate() {
        if (!free_.empty()) {
            const std::uint32_t slot = free_.back();
            free_.pop_back();
            return slot;
        }
        pool_.push_back(OrderNode{});
        return static_cast<std::uint32_t>(pool_.size() - 1);
    }

    void append(Level& lv, std::uint32_t slot) noexcept {
        OrderNode& o = pool_[slot];
        o.prev = lv.count ? lv.tail : kNoSlot;
        if (lv.count) {
            pool_[lv.tail].next = slot;
        } else {
            lv.head = slot;
        }
        lv.tail = slot;
        ++lv.count;
        lv.shares += o.shares;
    }

    template <class Side>
    void unlink(Side& side, OrderNode& o, std::uint32_t slot) {
        Level& lv = *side.find(o.price);
        if (o.prev != kNoSlot) {
            pool_[o.prev].next = o.next;
        } else {
            lv.head = o.next;
        }
        if (o.next != kNoSlot) {
            pool_[o.next].prev = o.prev;
        } else {
            lv.tail = o.prev;
        }
        lv.shares -= o.shares;
        if (--lv.count == 0) {
            side.erase(lv);
        }
        (void)slot;
    }

    void erase(std::uint32_t slot, OrderNode& o) {
        SymbolBook& b = books_[o.locate];
        if (o.side == 0) {
            unlink(b.bids, o, slot);
        } else {
            unlink(b.asks, o, slot);
        }
        index_.erase(o.ref);
        free_.push_back(slot);
    }

    Index index_;
    HotArray<OrderNode> pool_;
    HotArray<std::uint32_t> free_;
    std::vector<SymbolBook> books_;
    std::uint32_t next_seq_ = 0;
};

// The production configuration and the ablation steps between it and a
// textbook design.
//
// FastBook hashes order references with Fibonacci (multiply-shift) hashing.
// Identity hashing is ~10% faster on the mean over a full ITCH day, because
// sequential references land in adjacent slots, but the same property builds
// huge primary clusters under linear probing: the longest probe run reached
// 9,142 slots (vs 15 with Fibonacci) and p99.9 latency doubled. Tail wins.
using MapStdBook = L3Book<StdOrderIndex, MapLevels>;
using MapFlatIdBook = L3Book<FlatOrderIndex<IdentityHash>, MapLevels>;
using VecStdBook = L3Book<StdOrderIndex, VectorLevels>;
using VecFlatIdBook = L3Book<FlatOrderIndex<IdentityHash>, VectorLevels>;
using FastBook = L3Book<FlatOrderIndex<FibonacciHash>, VectorLevels>;

}  // namespace tickwire::l3
