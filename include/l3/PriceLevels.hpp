// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// One side of one instrument's book: the set of non-empty price levels.
// Two interchangeable policies:
//
//   MapLevels     std::map keyed by price, best level first. O(log n) per
//                 lookup, one heap node per level, pointer-chasing traversal.
//   VectorLevels  contiguous std::vector sorted worst -> best, so the best
//                 level is at the back. Real order flow concentrates near the
//                 inside, so a lookup is a short backward scan over adjacent
//                 memory and an insert/erase near the top shifts a handful of
//                 24-byte entries. Far-from-inside lookups fall back to binary
//                 search so a stray deep order cannot blow up the tail.
//
// `Better(a, b)` is true when price a is more aggressive than b: greater for
// bids, smaller for asks.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

namespace tickwire::l3 {

struct Level {
    std::uint32_t price;
    std::uint32_t count;   // resting orders
    std::uint64_t shares;  // displayed shares
    std::uint32_t head;    // oldest order (first to fill)
    std::uint32_t tail;    // newest order
};

struct BidOrder {
    static bool better(std::uint32_t a, std::uint32_t b) noexcept { return a > b; }
};
struct AskOrder {
    static bool better(std::uint32_t a, std::uint32_t b) noexcept { return a < b; }
};

template <class Dir>
class MapLevels {
public:
    static constexpr const char* name() { return "std::map"; }

    Level* find(std::uint32_t price) noexcept {
        auto it = map_.find(price);
        return it == map_.end() ? nullptr : &it->second;
    }

    Level& find_or_insert(std::uint32_t price) {
        auto [it, inserted] = map_.try_emplace(price);
        if (inserted) {
            it->second.price = price;
        }
        return it->second;
    }

    void erase(Level& level) { map_.erase(level.price); }
    void clear() noexcept { map_.clear(); }

    const Level* best() const noexcept { return map_.empty() ? nullptr : &map_.begin()->second; }
    std::size_t size() const noexcept { return map_.size(); }

    template <class F>
    void for_each_best_first(F&& f) const {
        for (const auto& [price, level] : map_) {
            if (!f(level)) {
                return;
            }
        }
    }

private:
    struct Cmp {
        bool operator()(std::uint32_t a, std::uint32_t b) const noexcept { return Dir::better(a, b); }
    };
    std::map<std::uint32_t, Level, Cmp> map_;
};

template <class Dir>
class VectorLevels {
public:
    static constexpr const char* name() { return "sorted-vector"; }
    static constexpr std::size_t kLinearScan = 16;

    Level* find(std::uint32_t price) noexcept {
        const std::size_t i = lower(price);
        return (i < levels_.size() && levels_[i].price == price) ? &levels_[i] : nullptr;
    }

    Level& find_or_insert(std::uint32_t price) {
        const std::size_t i = lower(price);
        if (i < levels_.size() && levels_[i].price == price) {
            return levels_[i];
        }
        return *levels_.insert(levels_.begin() + static_cast<std::ptrdiff_t>(i), Level{price, 0, 0, 0, 0});
    }

    // `level` must be a reference returned by this container and still valid.
    void erase(Level& level) noexcept {
        levels_.erase(levels_.begin() + (&level - levels_.data()));
    }

    void clear() noexcept { levels_.clear(); }

    const Level* best() const noexcept { return levels_.empty() ? nullptr : &levels_.back(); }
    std::size_t size() const noexcept { return levels_.size(); }

    template <class F>
    void for_each_best_first(F&& f) const {
        for (auto it = levels_.rbegin(); it != levels_.rend(); ++it) {
            if (!f(*it)) {
                return;
            }
        }
    }

private:
    // Index of the first level (from the front) whose price is not worse than
    // `price`, i.e. where `price` is or would be. Scans from the back first.
    std::size_t lower(std::uint32_t price) const noexcept {
        const std::size_t n = levels_.size();
        std::size_t i = n;
        const std::size_t stop = n > kLinearScan ? n - kLinearScan : 0;
        while (i > stop) {
            if (!Dir::better(levels_[i - 1].price, price)) {
                // levels_[i-1] is at or worse than price.
                return levels_[i - 1].price == price ? i - 1 : i;
            }
            --i;
        }
        if (i == 0) {
            return 0;
        }
        // Binary search over [0, i): the levels worse than `price` form a prefix.
        auto it = std::partition_point(levels_.begin(), levels_.begin() + static_cast<std::ptrdiff_t>(i),
                                       [&](const Level& l) { return Dir::better(price, l.price); });
        return static_cast<std::size_t>(it - levels_.begin());
    }

    std::vector<Level> levels_;
};

}  // namespace tickwire::l3
