#pragma once

#include <algorithm>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "lobster/order_book.hpp"

// The slow, obviously correct version of the order book: std::map of
// std::list. It exists only to check the fast one. The fuzz tests run the
// same random sessions through both and require identical events and depth.
namespace lobster::testing {

template <class Listener>
class ReferenceBook {
 public:
  explicit ReferenceBook(Listener& l) : listener_(l) {}

  void add(OrderId id, Side side, OrderType type, TimeInForce tif, Price price, Qty qty) {
    if (id == kInvalidOrderId) return listener_.on_reject(id, RejectReason::InvalidId);
    if (qty == 0) return listener_.on_reject(id, RejectReason::ZeroQuantity);
    if (where_.count(id)) return listener_.on_reject(id, RejectReason::DuplicateId);
    if (type == OrderType::Market) {
      price = side == Side::Buy ? kMaxPrice : kMinPrice;
    } else if (price <= 0) {
      return listener_.on_reject(id, RejectReason::InvalidPrice);
    }
    if (tif == TimeInForce::FOK && available(side, price) < qty) {
      return listener_.on_reject(id, RejectReason::FokUnfillable);
    }
    listener_.on_accept(id);
    qty = match(id, side, price, qty);
    if (qty == 0) return;
    if (type == OrderType::Limit && tif == TimeInForce::GTC) {
      insert(id, side, price, qty);
    } else {
      listener_.on_cancel(id, qty);
    }
  }

  bool cancel(OrderId id) {
    auto it = where_.find(id);
    if (it == where_.end()) {
      listener_.on_reject(id, RejectReason::UnknownOrder);
      return false;
    }
    const Qty left = erase(id);
    listener_.on_cancel(id, left);
    return true;
  }

  void modify(OrderId id, Price price, Qty qty) {
    auto it = where_.find(id);
    if (it == where_.end()) return listener_.on_reject(id, RejectReason::UnknownOrder);
    if (qty == 0) {
      cancel(id);
      return;
    }
    if (price <= 0) return listener_.on_reject(id, RejectReason::InvalidPrice);
    listener_.on_modify(id);
    const auto [side, old_price] = it->second;
    auto& q = side == Side::Buy ? bids_[old_price] : asks_[old_price];
    auto o = std::find_if(q.begin(), q.end(), [&](const Resting& r) { return r.id == id; });
    if (price == old_price && qty <= o->qty) {
      o->qty = qty;
      return;
    }
    erase(id);
    const Qty left = match(id, side, price, qty);
    if (left) insert(id, side, price, left);
  }

  std::vector<Level> depth(Side side) const {
    std::vector<Level> out;
    auto dump = [&](const auto& m) {
      for (const auto& [px, q] : m) {
        std::uint64_t total = 0;
        for (const auto& r : q) total += r.qty;
        out.push_back({px, total, static_cast<std::uint32_t>(q.size())});
      }
    };
    if (side == Side::Buy) dump(bids_); else dump(asks_);
    return out;
  }

  std::size_t order_count() const { return where_.size(); }

 private:
  struct Resting {
    OrderId id;
    Qty qty;
  };
  using Queue = std::list<Resting>;

  template <class Map>
  std::uint64_t available_in(const Map& m, Side taker, Price limit) const {
    std::uint64_t total = 0;
    for (const auto& [px, q] : m) {
      if (taker == Side::Buy ? px > limit : px < limit) break;
      for (const auto& r : q) total += r.qty;
    }
    return total;
  }

  std::uint64_t available(Side taker, Price limit) const {
    return taker == Side::Buy ? available_in(asks_, taker, limit) : available_in(bids_, taker, limit);
  }

  template <class Map>
  Qty match_in(Map& m, OrderId taker, Side side, Price limit, Qty qty) {
    while (qty > 0 && !m.empty()) {
      auto lvl = m.begin();
      if (side == Side::Buy ? lvl->first > limit : lvl->first < limit) break;
      auto& q = lvl->second;
      while (qty > 0 && !q.empty()) {
        Resting& r = q.front();
        const Qty fill = std::min(qty, r.qty);
        r.qty -= fill;
        qty -= fill;
        listener_.on_trade(Trade{r.id, taker, lvl->first, fill, side});
        if (r.qty == 0) {
          where_.erase(r.id);
          q.pop_front();
        }
      }
      if (q.empty()) m.erase(lvl);
    }
    return qty;
  }

  Qty match(OrderId taker, Side side, Price limit, Qty qty) {
    return side == Side::Buy ? match_in(asks_, taker, side, limit, qty)
                             : match_in(bids_, taker, side, limit, qty);
  }

  void insert(OrderId id, Side side, Price price, Qty qty) {
    (side == Side::Buy ? bids_[price] : asks_[price]).push_back({id, qty});
    where_[id] = {side, price};
  }

  Qty erase(OrderId id) {
    const auto [side, price] = where_.at(id);
    where_.erase(id);
    auto go = [&](auto& m) -> Qty {
      auto& q = m.at(price);
      auto it = std::find_if(q.begin(), q.end(), [&](const Resting& r) { return r.id == id; });
      const Qty left = it->qty;
      q.erase(it);
      if (q.empty()) m.erase(price);
      return left;
    };
    return side == Side::Buy ? go(bids_) : go(asks_);
  }

  Listener& listener_;
  std::map<Price, Queue, std::greater<>> bids_;  // best (highest) first
  std::map<Price, Queue, std::less<>> asks_;     // best (lowest) first
  std::unordered_map<OrderId, std::pair<Side, Price>> where_;
};

}  // namespace lobster::testing
