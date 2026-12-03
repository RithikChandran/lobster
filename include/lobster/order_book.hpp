#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "lobster/id_map.hpp"
#include "lobster/pool.hpp"
#include "lobster/types.hpp"

namespace lobster {

// Default listener that ignores every event. The listener is a template
// parameter (not a virtual interface), so unused callbacks compile away.
struct NullListener {
  void on_accept(OrderId) noexcept {}
  void on_reject(OrderId, RejectReason) noexcept {}
  void on_trade(const Trade&) noexcept {}
  void on_cancel(OrderId, Qty /*remaining*/) noexcept {}
  void on_modify(OrderId) noexcept {}
};

// Limit order book with price-time priority matching for one instrument.
//
// Layout:
//   * Orders live in a Pool and form an intrusive doubly linked FIFO per
//     price level (prev/next are 32-bit pool indices).
//   * Price levels live in a second Pool.
//   * Each side keeps a sorted vector of {price, level index} with the BEST
//     price at the BACK. Almost all activity happens at the top of the book,
//     so inserting or removing a level is usually a push_back/pop_back.
//   * An open addressing IdMap maps order id -> pool index for O(1) cancels.
//
// Event order for a new order: on_accept, then on_trade for each fill (best
// price first, oldest order first within a price), then on_cancel if an
// IOC/FOK/market remainder is left over.
template <class Listener = NullListener>
class OrderBook {
 public:
  explicit OrderBook(Listener& listener, std::size_t expected_orders = 1 << 16)
      : listener_(listener), ids_(expected_orders) {
    orders_.reserve(expected_orders);
    levels_.reserve(4096);
    bids_.reserve(4096);
    asks_.reserve(4096);
  }

  OrderBook(const OrderBook&) = delete;
  OrderBook& operator=(const OrderBook&) = delete;

  // ---------------------------------------------------------------- commands

  void add(OrderId id, Side side, OrderType type, TimeInForce tif, Price price, Qty qty) {
    if (id == kInvalidOrderId) return listener_.on_reject(id, RejectReason::InvalidId);
    if (qty == 0) return listener_.on_reject(id, RejectReason::ZeroQuantity);
    if (ids_.contains(id)) return listener_.on_reject(id, RejectReason::DuplicateId);

    if (type == OrderType::Market) {
      price = side == Side::Buy ? kMaxPrice : kMinPrice;
    } else if (price <= 0) {
      return listener_.on_reject(id, RejectReason::InvalidPrice);
    }

    if (tif == TimeInForce::FOK && !can_fill(side, price, qty)) {
      return listener_.on_reject(id, RejectReason::FokUnfillable);
    }

    listener_.on_accept(id);
    const Qty left = match(id, side, price, qty);
    if (left == 0) return;
    if (type == OrderType::Limit && tif == TimeInForce::GTC) {
      rest(id, side, price, left);
    } else {
      listener_.on_cancel(id, left);
    }
  }

  // Convenience for the common case.
  void add_limit(OrderId id, Side side, Price price, Qty qty) {
    add(id, side, OrderType::Limit, TimeInForce::GTC, price, qty);
  }

  bool cancel(OrderId id) {
    const std::uint32_t* slot = ids_.find(id);
    if (slot == nullptr) {
      listener_.on_reject(id, RejectReason::UnknownOrder);
      return false;
    }
    const std::uint32_t idx = *slot;
    const Qty left = orders_[idx].qty;
    unlink(idx);
    listener_.on_cancel(id, left);
    return true;
  }

  // Cancel/replace. Shrinking an order at the same price keeps its place in
  // the queue (that is how real exchanges do it). Any other change sends it to
  // the back of the queue at the new price, and it may trade right away.
  void modify(OrderId id, Price new_price, Qty new_qty) {
    const std::uint32_t* slot = ids_.find(id);
    if (slot == nullptr) return listener_.on_reject(id, RejectReason::UnknownOrder);
    if (new_qty == 0) {
      cancel(id);
      return;
    }
    if (new_price <= 0) return listener_.on_reject(id, RejectReason::InvalidPrice);

    const std::uint32_t idx = *slot;
    OrderNode& o = orders_[idx];
    listener_.on_modify(id);

    if (new_price == o.price && new_qty <= o.qty) {
      levels_[o.level].qty -= (o.qty - new_qty);
      o.qty = new_qty;
      return;
    }

    const Side side = o.side;
    unlink(idx);
    const Qty left = match(id, side, new_price, new_qty);
    if (left != 0) rest(id, side, new_price, left);
  }

  // ----------------------------------------------------------------- queries

  std::optional<Price> best_bid() const noexcept {
    if (bids_.empty()) return std::nullopt;
    return bids_.back().price;
  }

  std::optional<Price> best_ask() const noexcept {
    if (asks_.empty()) return std::nullopt;
    return asks_.back().price;
  }

  std::uint64_t volume_at(Side side, Price price) const noexcept {
    const auto& v = book(side);
    const std::size_t i = locate(side, price);
    if (i > 0 && v[i - 1].price == price) return levels_[v[i - 1].idx].qty;
    return 0;
  }

  // Top `n` levels of one side, best first.
  std::vector<Level> depth(Side side, std::size_t n = ~std::size_t{0}) const {
    const auto& v = book(side);
    std::vector<Level> out;
    for (std::size_t k = 0; k < v.size() && k < n; ++k) {
      const PriceLevel& lv = levels_[v[v.size() - 1 - k].idx];
      out.push_back({lv.price, lv.qty, lv.count});
    }
    return out;
  }

  // Resting orders at one price, oldest first, as {id, qty}.
  std::vector<std::pair<OrderId, Qty>> queue_at(Side side, Price price) const {
    std::vector<std::pair<OrderId, Qty>> out;
    const auto& v = book(side);
    const std::size_t i = locate(side, price);
    if (i == 0 || v[i - 1].price != price) return out;
    for (std::uint32_t o = levels_[v[i - 1].idx].head; o != kNull; o = orders_[o].next) {
      out.emplace_back(orders_[o].id, orders_[o].qty);
    }
    return out;
  }

  bool contains(OrderId id) const noexcept { return ids_.contains(id); }
  std::size_t order_count() const noexcept { return ids_.size(); }
  std::size_t level_count(Side side) const noexcept { return book(side).size(); }

 private:
  static constexpr std::uint32_t kNull = Pool<int>::kNull;
  static constexpr std::size_t kLinearScan = 8;

  struct OrderNode {
    OrderId id;
    Price price;
    Qty qty;
    std::uint32_t prev;
    std::uint32_t next;
    std::uint32_t level;
    Side side;
  };

  struct PriceLevel {
    Price price;
    std::uint64_t qty;
    std::uint32_t head;
    std::uint32_t tail;
    std::uint32_t count;
  };

  struct LevelRef {
    Price price;
    std::uint32_t idx;
  };

  std::vector<LevelRef>& book(Side s) noexcept { return s == Side::Buy ? bids_ : asks_; }
  const std::vector<LevelRef>& book(Side s) const noexcept {
    return s == Side::Buy ? bids_ : asks_;
  }

  // True if price `a` is strictly more aggressive than `b` for this side.
  static bool better(Side s, Price a, Price b) noexcept { return s == Side::Buy ? a > b : a < b; }

  // Index just past the last level that is NOT better than `p`. If a level at
  // exactly `p` exists, it is at index-1. Scans a few levels from the top
  // first (the common case), then falls back to binary search.
  std::size_t locate(Side side, Price p) const noexcept {
    const auto& v = book(side);
    std::size_t i = v.size();
    const std::size_t stop = i > kLinearScan ? i - kLinearScan : 0;
    while (i > stop && better(side, v[i - 1].price, p)) --i;
    if (i == stop && i > 0 && better(side, v[i - 1].price, p)) {
      auto it = std::partition_point(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(i),
                                     [&](const LevelRef& r) { return !better(side, r.price, p); });
      i = static_cast<std::size_t>(it - v.begin());
    }
    return i;
  }

  // Would an incoming order fully fill right now? Used for FOK.
  bool can_fill(Side side, Price limit, Qty qty) const noexcept {
    const auto& opp = book(opposite(side));
    std::uint64_t avail = 0;
    for (std::size_t k = opp.size(); k-- > 0;) {
      if (better(opposite(side), limit, opp[k].price)) break;  // too expensive
      avail += levels_[opp[k].idx].qty;
      if (avail >= qty) return true;
    }
    return false;
  }

  // Match an incoming order against the other side. Returns the quantity left.
  Qty match(OrderId taker, Side side, Price limit, Qty qty) {
    auto& opp = book(opposite(side));
    while (qty > 0 && !opp.empty()) {
      const LevelRef top = opp.back();
      if (side == Side::Buy ? top.price > limit : top.price < limit) break;

      PriceLevel& lv = levels_[top.idx];
      while (qty > 0 && lv.head != kNull) {
        const std::uint32_t mi = lv.head;
        OrderNode& maker = orders_[mi];
        const Qty fill = std::min(qty, maker.qty);
        maker.qty -= fill;
        lv.qty -= fill;
        qty -= fill;
        listener_.on_trade(Trade{maker.id, taker, lv.price, fill, side});
        if (maker.qty == 0) {
          lv.head = maker.next;
          if (lv.head != kNull) {
            orders_[lv.head].prev = kNull;
          } else {
            lv.tail = kNull;
          }
          --lv.count;
          ids_.erase(maker.id);
          orders_.release(mi);
        }
      }
      if (lv.head == kNull) {
        levels_.release(top.idx);
        opp.pop_back();
      }
    }
    return qty;
  }

  void rest(OrderId id, Side side, Price price, Qty qty) {
    auto& v = book(side);
    const std::size_t i = locate(side, price);
    std::uint32_t li;
    if (i > 0 && v[i - 1].price == price) {
      li = v[i - 1].idx;
    } else {
      li = levels_.acquire();
      levels_[li] = PriceLevel{price, 0, kNull, kNull, 0};
      v.insert(v.begin() + static_cast<std::ptrdiff_t>(i), LevelRef{price, li});
    }

    const std::uint32_t oi = orders_.acquire();
    PriceLevel& lv = levels_[li];
    orders_[oi] = OrderNode{id, price, qty, lv.tail, kNull, li, side};
    if (lv.tail != kNull) {
      orders_[lv.tail].next = oi;
    } else {
      lv.head = oi;
    }
    lv.tail = oi;
    lv.qty += qty;
    ++lv.count;
    ids_.insert(id, oi);
  }

  // Remove a resting order from its level and the id map. No events.
  void unlink(std::uint32_t oi) {
    OrderNode& o = orders_[oi];
    PriceLevel& lv = levels_[o.level];
    if (o.prev != kNull) {
      orders_[o.prev].next = o.next;
    } else {
      lv.head = o.next;
    }
    if (o.next != kNull) {
      orders_[o.next].prev = o.prev;
    } else {
      lv.tail = o.prev;
    }
    lv.qty -= o.qty;
    --lv.count;
    ids_.erase(o.id);

    if (lv.count == 0) {
      auto& v = book(o.side);
      const std::size_t i = locate(o.side, o.price);
      v.erase(v.begin() + static_cast<std::ptrdiff_t>(i - 1));
      levels_.release(o.level);
    }
    orders_.release(oi);
  }

  Listener& listener_;
  Pool<OrderNode> orders_;
  Pool<PriceLevel> levels_;
  std::vector<LevelRef> bids_;  // ascending price, best bid at back
  std::vector<LevelRef> asks_;  // descending price, best ask at back
  IdMap ids_;
};

}  // namespace lobster
