#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "lobster/order_book.hpp"
#include "lobster/wire.hpp"

// Synthetic but realistic order flow, used by the benchmark, the replay tool
// and the fuzz tests. Shape is loosely modeled on real equity order flow:
// most messages are passive adds and cancels near the top of the book, a few
// percent are aggressive orders that trade, and prices cluster near the mid.
namespace lobster::flow {

// xoshiro256** : fast, high quality, and identical on every platform, so a
// seed always reproduces the same session.
class Rng {
 public:
  explicit Rng(std::uint64_t seed) {
    for (auto& w : s_) {
      seed += 0x9e3779b97f4a7c15ULL;
      std::uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
      z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
      w = z ^ (z >> 31);
    }
  }
  std::uint64_t next() noexcept {
    const std::uint64_t result = rotl(s_[1] * 5, 7) * 9;
    const std::uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return result;
  }
  std::uint64_t below(std::uint64_t n) noexcept { return next() % n; }
  double uniform() noexcept { return static_cast<double>(next() >> 11) * 0x1.0p-53; }
  bool chance(double p) noexcept { return uniform() < p; }

 private:
  static std::uint64_t rotl(std::uint64_t x, int k) noexcept { return (x << k) | (x >> (64 - k)); }
  std::uint64_t s_[4];
};

struct Config {
  std::uint64_t seed = 42;
  Price start_mid = 10'000;
  double add_prob = 0.50;         // otherwise cancel or modify
  double cancel_share = 0.85;     // of the non-add messages
  double aggressive_prob = 0.06;  // adds that cross the spread
  double market_prob = 0.01;
  double ioc_prob = 0.03;
  double fok_prob = 0.01;
  double bad_cancel_prob = 0.02;  // cancels for orders that no longer exist
  Price max_depth_ticks = 64;
  Qty max_qty = 200;
  std::size_t target_resting = 5'000;  // steady state book size
};

// Generates `n` ops. Runs a real book on the side so cancels and modifies
// mostly target orders that are actually live, like a real session.
inline std::vector<wire::Op> generate(std::size_t n, const Config& cfg = {}) {
  using wire::MsgType;
  using wire::Op;

  Rng rng(cfg.seed);
  NullListener sink;
  OrderBook<NullListener> book(sink, n / 2 + 16);
  std::vector<OrderId> live;
  std::vector<Price> price_of;  // current limit price by order id
  std::vector<Op> ops;
  ops.reserve(n);
  OrderId next_id = 1;
  Price mid = cfg.start_mid;

  auto pick_live = [&]() -> OrderId {
    // Lazy deletion: orders that filled since we added them get dropped here.
    while (!live.empty()) {
      const std::size_t k = rng.below(live.size());
      const OrderId id = live[k];
      if (book.contains(id)) return id;
      live[k] = live.back();
      live.pop_back();
    }
    return kInvalidOrderId;
  };

  auto passive_offset = [&]() -> Price {
    // Geometric-ish: most liquidity sits 1-5 ticks from the mid.
    Price off = 1;
    while (off < cfg.max_depth_ticks && rng.chance(0.7)) ++off;
    return off;
  };

  while (ops.size() < n) {
    if (const auto bb = book.best_bid(), ba = book.best_ask(); bb && ba) {
      mid = (*bb + *ba) / 2;
    }
    if (rng.chance(0.01)) mid += rng.chance(0.5) ? 1 : -1;
    if (mid < cfg.max_depth_ticks + 10) mid = cfg.max_depth_ticks + 10;

    Op op{};
    const OrderId target = live.empty() ? kInvalidOrderId : pick_live();

    // Real books hover around a steady size: adds and cancels balance out.
    // Lean toward adds when the book is thin and cancels when it is thick.
    const double p_add = book.order_count() < cfg.target_resting ? cfg.add_prob + 0.15
                                                                  : cfg.add_prob - 0.15;
    if (target == kInvalidOrderId || rng.chance(p_add)) {
      op.type = MsgType::NewOrder;
      op.id = next_id++;
      op.side = rng.chance(0.5) ? Side::Buy : Side::Sell;
      op.qty = static_cast<Qty>(1 + rng.below(cfg.max_qty));
      const double r = rng.uniform();
      if (r < cfg.market_prob) {
        op.ord_type = OrderType::Market;
        op.tif = TimeInForce::IOC;
      } else {
        const bool aggressive = rng.chance(cfg.aggressive_prob);
        const Price off = aggressive ? -static_cast<Price>(rng.below(4)) : passive_offset();
        op.price = op.side == Side::Buy ? mid - off : mid + off;
        if (r < cfg.market_prob + cfg.ioc_prob) {
          op.tif = TimeInForce::IOC;
        } else if (r < cfg.market_prob + cfg.ioc_prob + cfg.fok_prob) {
          op.tif = TimeInForce::FOK;
        }
      }
      if (op.tif == TimeInForce::GTC && op.ord_type == OrderType::Limit) live.push_back(op.id);
    } else if (rng.chance(cfg.cancel_share)) {
      op.type = MsgType::Cancel;
      op.id = rng.chance(cfg.bad_cancel_prob) ? 1 + rng.below(next_id) : target;
    } else {
      op.type = MsgType::Modify;
      op.id = target;
      // 60%: shrink at the same price (keeps queue priority). 40%: reprice.
      const Price cur = price_of[target];
      if (rng.chance(0.6)) {
        op.price = cur;
        op.qty = static_cast<Qty>(1 + rng.below(cfg.max_qty / 2));
      } else {
        op.price = std::max<Price>(1, cur + (rng.chance(0.5) ? 1 : -1));
        op.qty = static_cast<Qty>(1 + rng.below(cfg.max_qty));
      }
    }

    if (op.type != MsgType::Cancel) {
      if (op.id >= price_of.size()) price_of.resize(op.id + 1, 0);
      price_of[op.id] = op.price;
    }
    wire::apply(book, op);
    ops.push_back(op);
  }
  return ops;
}

}  // namespace lobster::flow
