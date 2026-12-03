#pragma once

#include <cstdint>
#include <limits>

namespace lobster {

using OrderId = std::uint64_t;
using Price = std::int64_t;  // integer ticks, never floating point
using Qty = std::uint32_t;

inline constexpr OrderId kInvalidOrderId = std::numeric_limits<OrderId>::max();
inline constexpr Price kMaxPrice = std::numeric_limits<Price>::max();
inline constexpr Price kMinPrice = std::numeric_limits<Price>::min();

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };
enum class OrderType : std::uint8_t { Limit = 0, Market = 1 };
enum class TimeInForce : std::uint8_t {
  GTC = 0,  // good till cancel: rest whatever is left
  IOC = 1,  // immediate or cancel: fill what you can, cancel the rest
  FOK = 2,  // fill or kill: fill all of it right now or reject
};

enum class RejectReason : std::uint8_t {
  InvalidId = 0,
  DuplicateId = 1,
  ZeroQuantity = 2,
  InvalidPrice = 3,
  UnknownOrder = 4,
  FokUnfillable = 5,
};

constexpr Side opposite(Side s) noexcept { return s == Side::Buy ? Side::Sell : Side::Buy; }

struct Trade {
  OrderId maker;  // resting order
  OrderId taker;  // incoming order
  Price price;    // always the maker's price
  Qty qty;
  Side taker_side;

  friend bool operator==(const Trade&, const Trade&) = default;
};

struct Level {
  Price price;
  std::uint64_t qty;
  std::uint32_t orders;

  friend bool operator==(const Level&, const Level&) = default;
};

}  // namespace lobster
