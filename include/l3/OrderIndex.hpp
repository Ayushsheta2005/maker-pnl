// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// Order-reference -> pool-slot index. Two interchangeable policies so the
// cost of std::unordered_map can be measured in isolation:
//
//   StdOrderIndex   std::unordered_map (node-based, one heap node per order)
//   FlatOrderIndex  open addressing, linear probing, backward-shift deletion
//                   (no tombstones), 16-byte entries in one hot array.
//
// FlatOrderIndex takes a hash policy. ITCH order references are handed out in
// increasing order through the day, so IdentityHash places consecutive orders
// in adjacent slots (good locality, near-zero probing for dense live ranges),
// while FibonacciHash scatters them (robust to adversarial keys).

#include "l3/HotArray.hpp"

#include <bit>
#include <cstdint>
#include <unordered_map>

namespace tickwire::l3 {

inline constexpr std::uint32_t kNoSlot = 0xFFFFFFFFu;

class StdOrderIndex {
public:
    static constexpr const char* name() { return "std::unordered_map"; }

    explicit StdOrderIndex(std::size_t expected = 0) { map_.reserve(expected); }

    std::uint32_t find(std::uint64_t key) const noexcept {
        auto it = map_.find(key);
        return it == map_.end() ? kNoSlot : it->second;
    }
    bool insert(std::uint64_t key, std::uint32_t slot) { return map_.emplace(key, slot).second; }
    void erase(std::uint64_t key) noexcept { map_.erase(key); }
    void clear() noexcept { map_.clear(); }
    std::size_t size() const noexcept { return map_.size(); }
    std::size_t capacity() const noexcept { return map_.bucket_count(); }
    std::uint64_t max_probe() const noexcept { return 0; }

private:
    std::unordered_map<std::uint64_t, std::uint32_t> map_;
};

struct IdentityHash {
    static constexpr const char* index_name = "flat/identity";
    static std::uint64_t mix(std::uint64_t k) noexcept { return k; }
};

struct FibonacciHash {
    static constexpr const char* index_name = "flat/fibonacci";
    static std::uint64_t mix(std::uint64_t k) noexcept {
        // Multiply-shift; the top bits are the best mixed, so rotate them down.
        return std::rotl(k * 0x9E3779B97F4A7C15ull, 32);
    }
};

template <class Hash = IdentityHash>
class FlatOrderIndex {
public:
    static constexpr const char* name() { return Hash::index_name; }

    explicit FlatOrderIndex(std::size_t expected = 1u << 20) {
        rebuild(std::bit_ceil(std::max<std::size_t>(expected * 2, 1024)));
    }

    std::uint32_t find(std::uint64_t key) const noexcept {
        std::size_t i = home(key);
        while (true) {
            const Entry& e = table_[i];
            if (e.key == key) {
                return e.slot;
            }
            if (e.key == kEmpty) {
                return kNoSlot;
            }
            i = (i + 1) & mask_;
        }
    }

    bool insert(std::uint64_t key, std::uint32_t slot) {
        if ((size_ + 1) * 4 > table_.size() * 3) [[unlikely]] {  // load factor 0.75
            rebuild(table_.size() * 2);
        }
        std::size_t i = home(key);
        std::uint64_t probes = 0;
        while (true) {
            Entry& e = table_[i];
            if (e.key == kEmpty) {
                e.key = key;
                e.slot = slot;
                ++size_;
                max_probe_ = std::max(max_probe_, probes);
                return true;
            }
            if (e.key == key) {
                return false;
            }
            i = (i + 1) & mask_;
            ++probes;
        }
    }

    // Backward-shift deletion keeps every probe chain contiguous, so lookups
    // never have to step over tombstones.
    void erase(std::uint64_t key) noexcept {
        std::size_t i = home(key);
        while (true) {
            if (table_[i].key == key) {
                break;
            }
            if (table_[i].key == kEmpty) {
                return;
            }
            i = (i + 1) & mask_;
        }
        std::size_t hole = i;
        std::size_t j = i;
        while (true) {
            j = (j + 1) & mask_;
            const Entry& e = table_[j];
            if (e.key == kEmpty) {
                break;
            }
            const std::size_t want = home(e.key);
            // Move e into the hole if its home slot is not in (hole, j].
            if (((j - want) & mask_) >= ((j - hole) & mask_)) {
                table_[hole] = e;
                hole = j;
            }
        }
        table_[hole].key = kEmpty;
        --size_;
    }

    // Keeps the capacity, so refilling after a snapshot does not allocate.
    void clear() noexcept {
        for (std::size_t i = 0; i < table_.size(); ++i) {
            table_[i].key = kEmpty;
        }
        size_ = 0;
    }

    std::size_t size() const noexcept { return size_; }
    std::size_t capacity() const noexcept { return table_.size(); }
    std::uint64_t max_probe() const noexcept { return max_probe_; }

private:
    static constexpr std::uint64_t kEmpty = ~std::uint64_t{0};

    struct Entry {
        std::uint64_t key;
        std::uint32_t slot;
        std::uint32_t pad;
    };

    std::size_t home(std::uint64_t key) const noexcept { return Hash::mix(key) & mask_; }

    void rebuild(std::size_t capacity) {
        HotArray<Entry> old = std::move(table_);
        table_ = HotArray<Entry>(capacity);
        table_.resize_zeroed(capacity);
        for (std::size_t i = 0; i < capacity; ++i) {
            table_[i].key = kEmpty;
        }
        mask_ = capacity - 1;
        size_ = 0;
        for (std::size_t i = 0; i < old.size(); ++i) {
            if (old[i].key != kEmpty) {
                insert(old[i].key, old[i].slot);
            }
        }
    }

    HotArray<Entry> table_;
    std::size_t mask_ = 0;
    std::size_t size_ = 0;
    std::uint64_t max_probe_ = 0;
};

}  // namespace tickwire::l3
