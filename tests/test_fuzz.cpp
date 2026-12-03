// Differential fuzzing: run the same random session through the fast book
// and the reference book and demand identical behavior after every message.
// Any difference prints the seed and step so the failure can be replayed.

#include <cstdio>

#include "check.hpp"
#include "lobster/flow.hpp"
#include "lobster/order_book.hpp"
#include "recorder.hpp"
#include "reference_book.hpp"

using namespace lobster;
using testing::Recorder;
using testing::ReferenceBook;

namespace {

// Hostile random ops: tiny price band so levels fill and empty constantly,
// duplicate ids, unknown ids, zero quantities, bad prices, every TIF.
wire::Op random_op(flow::Rng& rng, OrderId& next_id) {
  wire::Op op{};
  const auto r = rng.below(100);
  const OrderId any_id = 1 + rng.below(next_id + 2);
  if (r < 55) {
    op.type = wire::MsgType::NewOrder;
    op.id = rng.chance(0.05) ? any_id : next_id++;
    op.side = rng.chance(0.5) ? Side::Buy : Side::Sell;
    op.ord_type = rng.chance(0.05) ? OrderType::Market : OrderType::Limit;
    op.tif = static_cast<TimeInForce>(rng.below(10) < 7 ? 0 : 1 + rng.below(2));
    op.price = 95 + static_cast<Price>(rng.below(11));
    if (rng.chance(0.01)) op.price = -static_cast<Price>(rng.below(3));
    op.qty = static_cast<Qty>(rng.below(12));  // includes zero
  } else if (r < 85) {
    op.type = wire::MsgType::Cancel;
    op.id = any_id;
  } else {
    op.type = wire::MsgType::Modify;
    op.id = any_id;
    op.price = 95 + static_cast<Price>(rng.below(11));
    op.qty = static_cast<Qty>(rng.below(12));
  }
  return op;
}

template <class A, class B>
bool same_state(const A& fast, const B& ref) {
  return fast.depth(Side::Buy) == ref.depth(Side::Buy) &&
         fast.depth(Side::Sell) == ref.depth(Side::Sell) && fast.order_count() == ref.order_count();
}

bool report(std::uint64_t seed, std::size_t step, const Recorder& a, const Recorder& b) {
  std::fprintf(stderr, "  mismatch: seed=%llu step=%zu\n", static_cast<unsigned long long>(seed), step);
  std::fprintf(stderr, "  fast:\n");
  for (const auto& e : a.events) testing::print(e);
  std::fprintf(stderr, "  reference:\n");
  for (const auto& e : b.events) testing::print(e);
  return false;
}

}  // namespace

TEST(fuzz_hostile_random_sessions) {
  constexpr int kSeeds = 400;
  constexpr int kSteps = 4000;
  for (std::uint64_t seed = 1; seed <= kSeeds; ++seed) {
    flow::Rng rng(seed);
    Recorder fr, rr;
    OrderBook<Recorder> fast(fr, 64);  // tiny initial capacity: forces rehash/grow paths
    ReferenceBook<Recorder> ref(rr);
    OrderId next_id = 1;
    for (std::size_t step = 0; step < kSteps; ++step) {
      const auto op = random_op(rng, next_id);
      wire::apply(fast, op);
      wire::apply(ref, op);
      if (fr.events != rr.events) {
        report(seed, step, fr, rr);
        REQUIRE(false);
      }
      if (!same_state(fast, ref)) {
        std::fprintf(stderr, "  depth mismatch: seed=%llu step=%zu\n",
                     static_cast<unsigned long long>(seed), step);
        REQUIRE(false);
      }
      fr.clear();
      rr.clear();
    }
  }
}

TEST(fuzz_realistic_flow_matches_reference) {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    flow::Config cfg;
    cfg.seed = seed;
    const auto ops = flow::generate(200'000, cfg);
    Recorder fr, rr;
    OrderBook<Recorder> fast(fr);
    ReferenceBook<Recorder> ref(rr);
    for (std::size_t i = 0; i < ops.size(); ++i) {
      wire::apply(fast, ops[i]);
      wire::apply(ref, ops[i]);
      if (fr.events != rr.events) {
        report(seed, i, fr, rr);
        REQUIRE(false);
      }
      fr.clear();
      rr.clear();
      if (i % 1000 == 0) REQUIRE(same_state(fast, ref));
    }
    REQUIRE(same_state(fast, ref));
  }
}
