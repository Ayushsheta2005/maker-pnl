// Copyright 2026 Ayush Sheta (https://github.com/Ayushsheta2005)
// SPDX-License-Identifier: MIT

#pragma once

// Growable array of trivially-copyable elements backed by perf::allocate_hot
// (huge pages on Linux, pre-faulted pages everywhere). Capacity is reserved up
// front so the hot path never page-faults; growth is a rare slow path.

#include "perf/Platform.hpp"

#include <cstddef>
#include <cstring>
#include <type_traits>
#include <utility>

namespace tickwire::l3 {

template <class T>
class HotArray {
    static_assert(std::is_trivially_copyable_v<T>);

public:
    HotArray() = default;
    explicit HotArray(std::size_t capacity) { reserve(capacity); }
    HotArray(const HotArray&) = delete;
    HotArray& operator=(const HotArray&) = delete;
    HotArray(HotArray&& o) noexcept { swap(o); }
    HotArray& operator=(HotArray&& o) noexcept {
        if (this != &o) {
            release();
            swap(o);
        }
        return *this;
    }
    ~HotArray() { release(); }

    void reserve(std::size_t capacity) {
        if (capacity <= capacity_) {
            return;
        }
        auto mem = perf::allocate_hot(capacity * sizeof(T));
        if (size_) {
            std::memcpy(mem.data, data_, size_ * sizeof(T));
        }
        release_memory();
        mem_ = mem;
        data_ = static_cast<T*>(mem.data);
        capacity_ = capacity;
    }

    void resize_zeroed(std::size_t n) {
        reserve(n);
        size_ = n;
    }

    T& push_back(const T& v) {
        if (size_ == capacity_) [[unlikely]] {
            reserve(capacity_ ? capacity_ * 2 : 1024);
        }
        data_[size_] = v;
        return data_[size_++];
    }

    void clear() noexcept { size_ = 0; }  // keeps the memory
    void pop_back() noexcept { --size_; }
    T& back() noexcept { return data_[size_ - 1]; }
    bool empty() const noexcept { return size_ == 0; }

    T& operator[](std::size_t i) noexcept { return data_[i]; }
    const T& operator[](std::size_t i) const noexcept { return data_[i]; }
    T* data() noexcept { return data_; }
    const T* data() const noexcept { return data_; }
    std::size_t size() const noexcept { return size_; }
    std::size_t capacity() const noexcept { return capacity_; }
    bool huge_pages() const noexcept { return mem_.huge_pages; }

private:
    void swap(HotArray& o) noexcept {
        std::swap(mem_, o.mem_);
        std::swap(data_, o.data_);
        std::swap(size_, o.size_);
        std::swap(capacity_, o.capacity_);
    }
    void release_memory() noexcept { perf::free_hot(mem_); }
    void release() noexcept {
        release_memory();
        data_ = nullptr;
        size_ = capacity_ = 0;
    }

    perf::HotMemory mem_{};
    T* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t capacity_ = 0;
};

}  // namespace tickwire::l3
