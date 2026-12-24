// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// Deliberately naive L3 book used as the oracle in differential tests.
// Orders live in one std::map; levels and queues are recomputed from scratch
// on every query. Slow, but small enough to be obviously correct.

#include "l3/BookFeed.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace tickwire::l3 {

class ReferenceBook {
public:
    explicit ReferenceBook(std::size_t = 0) {}

    static std::string name() { return "reference"; }

    bool add(std::uint64_t ref, std::uint16_t locate, bool buy, std::uint32_t shares, std::uint32_t price) {
        return orders_.emplace(ref, Order{locate, buy, price, shares, seq_++}).second;
    }

    ReduceOutcome reduce(std::uint64_t ref, std::uint16_t, std::uint32_t shares) {
        auto it = orders_.find(ref);
        if (it == orders_.end()) {
            return ReduceOutcome::NotFound;
        }
        if (shares > it->second.shares) {
            orders_.erase(it);
            return ReduceOutcome::Overfill;
        }
        if (shares == it->second.shares) {
            orders_.erase(it);
            return ReduceOutcome::Removed;
        }
        it->second.shares -= shares;
        return ReduceOutcome::Reduced;
    }

    bool remove(std::uint64_t ref, std::uint16_t) { return orders_.erase(ref) == 1; }

    bool replace(std::uint64_t orig, std::uint64_t ref, std::uint16_t, std::uint32_t shares, std::uint32_t price) {
        auto it = orders_.find(orig);
        if (it == orders_.end()) {
            return false;
        }
        const Order o = it->second;
        orders_.erase(it);
        return add(ref, o.locate, o.buy, shares, price);
    }

    void levels(std::uint16_t locate, bool buy, std::size_t depth, std::vector<LevelView>& out) const {
        std::map<std::uint32_t, std::uint64_t> agg;
        for (const auto& [ref, o] : orders_) {
            if (o.locate == locate && o.buy == buy) {
                agg[o.price] += o.shares;
            }
        }
        out.clear();
        if (buy) {
            for (auto it = agg.rbegin(); it != agg.rend() && out.size() < depth; ++it) {
                out.push_back({it->first, it->second});
            }
        } else {
            for (auto it = agg.begin(); it != agg.end() && out.size() < depth; ++it) {
                out.push_back({it->first, it->second});
            }
        }
    }

    // Order references resting at one price, oldest first.
    std::vector<std::uint64_t> queue(std::uint16_t locate, bool buy, std::uint32_t price) const {
        std::vector<std::pair<std::uint64_t, std::uint64_t>> v;
        for (const auto& [ref, o] : orders_) {
            if (o.locate == locate && o.buy == buy && o.price == price) {
                v.push_back({o.seq, ref});
            }
        }
        std::sort(v.begin(), v.end());
        std::vector<std::uint64_t> refs;
        for (const auto& [seq, ref] : v) {
            refs.push_back(ref);
        }
        return refs;
    }

    std::size_t order_count() const { return orders_.size(); }

    // Every resting order as f(locate, side, price, ref, shares), by
    // instrument, then buys before sells, best price first, oldest first.
    template <class F>
    void for_each_order(F&& f) const {
        std::vector<std::pair<std::uint64_t, Order>> v(orders_.begin(), orders_.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
            const Order& x = a.second;
            const Order& y = b.second;
            if (x.locate != y.locate) return x.locate < y.locate;
            if (x.buy != y.buy) return x.buy;
            if (x.price != y.price) return x.buy ? x.price > y.price : x.price < y.price;
            return x.seq < y.seq;
        });
        for (const auto& [ref, o] : v) {
            f(o.locate, static_cast<std::uint8_t>(o.buy ? 0 : 1), o.price, ref, o.shares);
        }
    }

private:
    struct Order {
        std::uint16_t locate;
        bool buy;
        std::uint32_t price;
        std::uint32_t shares;
        std::uint64_t seq;
    };
    std::map<std::uint64_t, Order> orders_;
    std::uint64_t seq_ = 0;
};

}  // namespace tickwire::l3
