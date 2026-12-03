#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lobster {

// Open addressing hash map from 64-bit order id to 32-bit slot index.
//
// Why not std::unordered_map: every lookup there chases a pointer to a heap
// node. Here keys and values sit next to each other in one flat array, so a
// lookup is usually a single cache line. Deletes use backward-shift instead of
// tombstones, so the table never slowly fills with dead entries.
class IdMap {
 public:
  static constexpr std::uint64_t kEmpty = ~std::uint64_t{0};

  explicit IdMap(std::size_t expected = 1024) { rehash(capacity_for(expected)); }

  // Returns a pointer to the value, or nullptr. Valid until the next insert.
  const std::uint32_t* find(std::uint64_t key) const noexcept {
    std::size_t i = mix(key) & mask_;
    while (true) {
      const Slot& s = slots_[i];
      if (s.key == key) return &s.value;
      if (s.key == kEmpty) return nullptr;
      i = (i + 1) & mask_;
    }
  }

  bool contains(std::uint64_t key) const noexcept { return find(key) != nullptr; }

  // Returns false if the key is already present.
  bool insert(std::uint64_t key, std::uint32_t value) {
    if ((size_ + 1) * 2 > slots_.size()) rehash(slots_.size() * 2);
    std::size_t i = mix(key) & mask_;
    while (slots_[i].key != kEmpty) {
      if (slots_[i].key == key) return false;
      i = (i + 1) & mask_;
    }
    slots_[i] = {key, value};
    ++size_;
    return true;
  }

  bool erase(std::uint64_t key) noexcept {
    std::size_t i = mix(key) & mask_;
    while (slots_[i].key != key) {
      if (slots_[i].key == kEmpty) return false;
      i = (i + 1) & mask_;
    }
    // Backward-shift deletion: pull later entries of the same probe run back
    // into the hole so lookups never stop early.
    std::size_t j = i;
    while (true) {
      j = (j + 1) & mask_;
      if (slots_[j].key == kEmpty) break;
      const std::size_t home = mix(slots_[j].key) & mask_;
      const bool home_between = (i <= j) ? (i < home && home <= j) : (i < home || home <= j);
      if (home_between) continue;  // entry at j is fine where it is
      slots_[i] = slots_[j];
      i = j;
    }
    slots_[i].key = kEmpty;
    --size_;
    return true;
  }

  std::size_t size() const noexcept { return size_; }

 private:
  struct Slot {
    std::uint64_t key = kEmpty;
    std::uint32_t value = 0;
  };

  static std::size_t capacity_for(std::size_t expected) {
    std::size_t cap = 16;
    while (cap < expected * 2) cap <<= 1;
    return cap;
  }

  // splitmix64 finalizer: order ids are often sequential, so they need mixing.
  static std::uint64_t mix(std::uint64_t x) noexcept {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
  }

  void rehash(std::size_t new_cap) {
    std::vector<Slot> old = std::move(slots_);
    slots_.assign(new_cap, Slot{});
    mask_ = new_cap - 1;
    size_ = 0;
    for (const Slot& s : old) {
      if (s.key != kEmpty) insert(s.key, s.value);
    }
  }

  std::vector<Slot> slots_;
  std::size_t mask_ = 0;
  std::size_t size_ = 0;
};

}  // namespace lobster
