#include <algorithm>
#include <numeric>
#include <random>

#include "check.hpp"
#include "lobster/order_book.hpp"
#include "recorder.hpp"

using namespace lobster;
using testing::Recorder;

namespace {
struct Fixture {
  Recorder rec;
  OrderBook<Recorder> book{rec};
};
constexpr auto B = Side::Buy;
constexpr auto S = Side::Sell;
}  // namespace

TEST(resting_orders_set_best_prices) {
  Fixture f;
  f.book.add_limit(1, B, 99, 10);
  f.book.add_limit(2, B, 100, 5);
  f.book.add_limit(3, S, 102, 7);
  f.book.add_limit(4, S, 101, 3);
  CHECK_EQ(*f.book.best_bid(), 100);
  CHECK_EQ(*f.book.best_ask(), 101);
  CHECK_EQ(f.book.order_count(), 4u);
  CHECK(f.rec.trades().empty());
}

TEST(crossing_order_trades_at_maker_price) {
  Fixture f;
  f.book.add_limit(1, S, 100, 10);
  f.book.add_limit(2, B, 105, 10);
  const auto t = f.rec.trades();
  REQUIRE(t.size() == 1);
  CHECK_EQ(t[0], (Trade{1, 2, 100, 10, B}));
  CHECK_EQ(f.book.order_count(), 0u);
  CHECK(!f.book.best_ask());
}

TEST(price_then_time_priority) {
  Fixture f;
  f.book.add_limit(1, S, 100, 10);
  f.book.add_limit(2, S, 100, 10);
  f.book.add_limit(3, S, 100, 10);
  f.book.add_limit(4, S, 99, 10);  // better price, arrived last
  f.book.add_limit(5, B, 100, 25);
  const auto t = f.rec.trades();
  REQUIRE(t.size() == 3);
  CHECK_EQ(t[0].maker, 4u);  // best price first
  CHECK_EQ(t[1].maker, 1u);  // then oldest at 100
  CHECK_EQ(t[2].maker, 2u);
  CHECK_EQ(t[2].qty, 5u);
  CHECK_EQ(f.book.volume_at(S, 100), 15u);
  const auto q = f.book.queue_at(S, 100);
  REQUIRE(q.size() == 2);
  CHECK_EQ(q[0], (std::pair<OrderId, Qty>{2, 5}));
  CHECK_EQ(q[1], (std::pair<OrderId, Qty>{3, 10}));
}

TEST(partial_fill_rests_remainder) {
  Fixture f;
  f.book.add_limit(1, S, 100, 4);
  f.book.add_limit(2, B, 100, 10);
  CHECK_EQ(*f.book.best_bid(), 100);
  CHECK_EQ(f.book.volume_at(B, 100), 6u);
  CHECK(!f.book.best_ask());
}

TEST(ioc_cancels_remainder) {
  Fixture f;
  f.book.add_limit(1, S, 100, 4);
  f.book.add(2, B, OrderType::Limit, TimeInForce::IOC, 100, 10);
  CHECK_EQ(f.rec.trades().size(), 1u);
  CHECK(f.rec.has('C', 2));
  CHECK(!f.book.best_bid());
  CHECK_EQ(f.book.order_count(), 0u);
}

TEST(fok_is_all_or_nothing) {
  Fixture f;
  f.book.add_limit(1, S, 100, 5);
  f.book.add_limit(2, S, 101, 5);
  f.book.add(3, B, OrderType::Limit, TimeInForce::FOK, 100, 6);  // only 5 at <= 100
  CHECK(f.rec.has('R', 3));
  CHECK(f.rec.trades().empty());
  CHECK_EQ(f.book.order_count(), 2u);  // book untouched

  f.book.add(4, B, OrderType::Limit, TimeInForce::FOK, 101, 10);  // exactly enough
  CHECK_EQ(f.rec.trades().size(), 2u);
  CHECK_EQ(f.book.order_count(), 0u);
}

TEST(market_order_sweeps_and_cancels_rest) {
  Fixture f;
  f.book.add_limit(1, B, 100, 5);
  f.book.add_limit(2, B, 98, 5);
  f.book.add_limit(3, B, 90, 5);
  f.book.add(4, S, OrderType::Market, TimeInForce::IOC, 0, 20);
  const auto t = f.rec.trades();
  REQUIRE(t.size() == 3);
  CHECK_EQ(t[0].price, 100);
  CHECK_EQ(t[1].price, 98);
  CHECK_EQ(t[2].price, 90);
  CHECK(f.rec.has('C', 4));
  CHECK_EQ(f.rec.events.back(), (testing::Event{'C', 4, 0, 0, 5}));
}

TEST(market_order_into_empty_book) {
  Fixture f;
  f.book.add(1, B, OrderType::Market, TimeInForce::GTC, 0, 10);
  CHECK(f.rec.has('A', 1));
  CHECK(f.rec.has('C', 1));
  CHECK_EQ(f.book.order_count(), 0u);  // market orders never rest
}

TEST(cancel_removes_order_and_empty_level) {
  Fixture f;
  f.book.add_limit(1, B, 100, 5);
  f.book.add_limit(2, B, 99, 5);
  CHECK(f.book.cancel(1));
  CHECK_EQ(*f.book.best_bid(), 99);
  CHECK_EQ(f.book.level_count(B), 1u);
  CHECK(!f.book.cancel(1));
  CHECK(f.rec.has('R', 1));
}

TEST(cancel_from_middle_of_queue) {
  Fixture f;
  for (OrderId i = 1; i <= 5; ++i) f.book.add_limit(i, S, 100, 1);
  f.book.cancel(3);
  f.book.cancel(1);
  f.book.cancel(5);
  const auto q = f.book.queue_at(S, 100);
  REQUIRE(q.size() == 2);
  CHECK_EQ(q[0].first, 2u);
  CHECK_EQ(q[1].first, 4u);
  f.book.add_limit(6, S, 100, 1);  // appends after the survivors
  CHECK_EQ(f.book.queue_at(S, 100).back().first, 6u);
}

TEST(modify_shrink_keeps_priority) {
  Fixture f;
  f.book.add_limit(1, S, 100, 10);
  f.book.add_limit(2, S, 100, 10);
  f.book.modify(1, 100, 3);
  CHECK_EQ(f.book.queue_at(S, 100).front(), (std::pair<OrderId, Qty>{1, 3}));
  CHECK_EQ(f.book.volume_at(S, 100), 13u);
}

TEST(modify_grow_loses_priority) {
  Fixture f;
  f.book.add_limit(1, S, 100, 10);
  f.book.add_limit(2, S, 100, 10);
  f.book.modify(1, 100, 11);
  const auto q = f.book.queue_at(S, 100);
  CHECK_EQ(q.front().first, 2u);
  CHECK_EQ(q.back(), (std::pair<OrderId, Qty>{1, 11}));
}

TEST(modify_reprice_can_trade) {
  Fixture f;
  f.book.add_limit(1, S, 101, 5);
  f.book.add_limit(2, B, 99, 5);
  f.book.modify(2, 101, 8);  // now crosses
  const auto t = f.rec.trades();
  REQUIRE(t.size() == 1);
  CHECK_EQ(t[0], (Trade{1, 2, 101, 5, B}));
  CHECK_EQ(f.book.volume_at(B, 101), 3u);
}

TEST(modify_to_zero_cancels) {
  Fixture f;
  f.book.add_limit(1, B, 100, 5);
  f.book.modify(1, 100, 0);
  CHECK(f.rec.has('C', 1));
  CHECK_EQ(f.book.order_count(), 0u);
}

TEST(bad_input_is_rejected) {
  Fixture f;
  f.book.add_limit(1, B, 100, 0);
  f.book.add_limit(2, B, 0, 5);
  f.book.add_limit(3, B, -5, 5);
  f.book.add_limit(kInvalidOrderId, B, 100, 5);
  f.book.add_limit(4, B, 100, 5);
  f.book.add_limit(4, S, 200, 5);  // duplicate of a live order
  int rejects = 0;
  for (const auto& e : f.rec.events) rejects += e.kind == 'R';
  CHECK_EQ(rejects, 5);
  CHECK_EQ(f.book.order_count(), 1u);
}

TEST(id_can_be_reused_after_fill) {
  Fixture f;
  f.book.add_limit(1, S, 100, 5);
  f.book.add_limit(2, B, 100, 5);
  f.book.add_limit(1, S, 100, 5);  // id 1 is gone, so this is fine
  CHECK_EQ(f.book.order_count(), 1u);
}

TEST(deep_book_stays_sorted) {
  // Thousands of levels inserted in random order exercises the binary search
  // path in locate(), not just the short linear scan near the top.
  Fixture f;
  std::vector<Price> prices(5000);
  std::iota(prices.begin(), prices.end(), 1);
  std::shuffle(prices.begin(), prices.end(), std::mt19937_64(7));
  OrderId id = 1;
  for (Price p : prices) f.book.add_limit(id++, B, p, 1);
  for (Price p : prices) f.book.add_limit(id++, S, p + 10'000, 1);
  const auto bids = f.book.depth(B);
  const auto asks = f.book.depth(S);
  REQUIRE(bids.size() == 5000 && asks.size() == 5000);
  CHECK(std::is_sorted(bids.begin(), bids.end(), [](auto& a, auto& b) { return a.price > b.price; }));
  CHECK(std::is_sorted(asks.begin(), asks.end(), [](auto& a, auto& b) { return a.price < b.price; }));
  for (Price p = 1; p <= 5000; p += 499) CHECK_EQ(f.book.volume_at(B, p), 1u);

  // Cancel every other level from deep in the book.
  for (OrderId i = 1; i <= 5000; i += 2) f.book.cancel(i);
  CHECK_EQ(f.book.level_count(B), 2500u);
}
