#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lobster {

// Index-based object pool. Objects live in one contiguous vector and are
// referred to by 32-bit index instead of pointer, which halves the size of
// every link and keeps working when the vector grows. Freed slots are reused
// LIFO, so the hot slots stay warm in cache. No malloc on the hot path once
// the pool has warmed up.
template <class T>
class Pool {
 public:
  static constexpr std::uint32_t kNull = ~std::uint32_t{0};

  void reserve(std::size_t n) {
    items_.reserve(n);
    free_.reserve(n);
  }

  // Note: may grow the vector, which invalidates references (not indices).
  std::uint32_t acquire() {
    if (!free_.empty()) {
      const std::uint32_t i = free_.back();
      free_.pop_back();
      return i;
    }
    items_.emplace_back();
    return static_cast<std::uint32_t>(items_.size() - 1);
  }

  void release(std::uint32_t i) { free_.push_back(i); }

  T& operator[](std::uint32_t i) noexcept { return items_[i]; }
  const T& operator[](std::uint32_t i) const noexcept { return items_[i]; }

  std::size_t live() const noexcept { return items_.size() - free_.size(); }

 private:
  std::vector<T> items_;
  std::vector<std::uint32_t> free_;
};

}  // namespace lobster
