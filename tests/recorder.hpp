#pragma once

#include <cstdio>
#include <vector>

#include "lobster/types.hpp"

namespace lobster::testing {

struct Event {
  char kind;  // A accept, R reject, T trade, C cancel, M modify
  OrderId id = 0;
  OrderId other = 0;
  Price price = 0;
  Qty qty = 0;
  int extra = 0;

  friend bool operator==(const Event&, const Event&) = default;
};

struct Recorder {
  std::vector<Event> events;

  void on_accept(OrderId id) { events.push_back({'A', id}); }
  void on_reject(OrderId id, RejectReason r) {
    events.push_back({'R', id, 0, 0, 0, static_cast<int>(r)});
  }
  void on_trade(const Trade& t) {
    events.push_back({'T', t.maker, t.taker, t.price, t.qty, static_cast<int>(t.taker_side)});
  }
  void on_cancel(OrderId id, Qty left) { events.push_back({'C', id, 0, 0, left}); }
  void on_modify(OrderId id) { events.push_back({'M', id}); }

  std::vector<Trade> trades() const {
    std::vector<Trade> out;
    for (const auto& e : events) {
      if (e.kind == 'T') out.push_back({e.id, e.other, e.price, e.qty, static_cast<Side>(e.extra)});
    }
    return out;
  }
  bool has(char kind, OrderId id) const {
    for (const auto& e : events) {
      if (e.kind == kind && e.id == id) return true;
    }
    return false;
  }
  void clear() { events.clear(); }
};

inline void print(const Event& e) {
  std::fprintf(stderr, "    {%c id=%llu other=%llu px=%lld qty=%u extra=%d}\n", e.kind,
               static_cast<unsigned long long>(e.id), static_cast<unsigned long long>(e.other),
               static_cast<long long>(e.price), e.qty, e.extra);
}

}  // namespace lobster::testing
