#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "lobster/types.hpp"

// Compact binary order entry protocol, in the spirit of exchange protocols
// like NASDAQ OUCH. Fixed size messages, little endian, one type byte first.
//
//   'N' NewOrder  24 bytes: type u8 | id u64 | price i64 | qty u32 | side u8 | ord_type u8 | tif u8
//   'X' Cancel     9 bytes: type u8 | id u64
//   'M' Modify    21 bytes: type u8 | id u64 | price i64 | qty u32
//
// Fields are read with memcpy, never by casting the buffer to a struct, so
// unaligned input is fine and there is no undefined behavior.
namespace lobster::wire {

static_assert(std::endian::native == std::endian::little,
              "wire format is little endian; add byte swaps for big endian hosts");

enum class MsgType : std::uint8_t { NewOrder = 'N', Cancel = 'X', Modify = 'M' };

inline constexpr std::size_t kNewOrderSize = 24;
inline constexpr std::size_t kCancelSize = 9;
inline constexpr std::size_t kModifySize = 21;

// One command for the book. Plain struct so a whole session fits in a vector.
struct Op {
  MsgType type;
  Side side = Side::Buy;
  OrderType ord_type = OrderType::Limit;
  TimeInForce tif = TimeInForce::GTC;
  Qty qty = 0;
  OrderId id = 0;
  Price price = 0;

  friend bool operator==(const Op&, const Op&) = default;
};

namespace detail {
template <class T>
inline void put(std::vector<std::uint8_t>& out, T v) {
  const auto at = out.size();
  out.resize(at + sizeof(T));
  std::memcpy(out.data() + at, &v, sizeof(T));
}
template <class T>
inline T get(const std::uint8_t* p) {
  T v;
  std::memcpy(&v, p, sizeof(T));
  return v;
}
}  // namespace detail

inline void encode(std::vector<std::uint8_t>& out, const Op& op) {
  using detail::put;
  put(out, static_cast<std::uint8_t>(op.type));
  put(out, op.id);
  switch (op.type) {
    case MsgType::NewOrder:
      put(out, op.price);
      put(out, op.qty);
      put(out, static_cast<std::uint8_t>(op.side));
      put(out, static_cast<std::uint8_t>(op.ord_type));
      put(out, static_cast<std::uint8_t>(op.tif));
      break;
    case MsgType::Cancel:
      break;
    case MsgType::Modify:
      put(out, op.price);
      put(out, op.qty);
      break;
  }
}

enum class DecodeStatus { Ok, NeedMore, BadType, BadField };

// Decode one message from [p, p+len). On Ok, `consumed` is set to its size.
inline DecodeStatus decode(const std::uint8_t* p, std::size_t len, Op& op, std::size_t& consumed) {
  using detail::get;
  if (len < 1) return DecodeStatus::NeedMore;
  const auto type = static_cast<MsgType>(p[0]);
  std::size_t need;
  switch (type) {
    case MsgType::NewOrder: need = kNewOrderSize; break;
    case MsgType::Cancel: need = kCancelSize; break;
    case MsgType::Modify: need = kModifySize; break;
    default: return DecodeStatus::BadType;
  }
  if (len < need) return DecodeStatus::NeedMore;

  op = Op{};
  op.type = type;
  op.id = get<OrderId>(p + 1);
  if (type == MsgType::NewOrder || type == MsgType::Modify) {
    op.price = get<Price>(p + 9);
    op.qty = get<Qty>(p + 17);
  }
  if (type == MsgType::NewOrder) {
    if (p[21] > 1 || p[22] > 1 || p[23] > 2) return DecodeStatus::BadField;
    op.side = static_cast<Side>(p[21]);
    op.ord_type = static_cast<OrderType>(p[22]);
    op.tif = static_cast<TimeInForce>(p[23]);
  }
  consumed = need;
  return DecodeStatus::Ok;
}

// Feed one decoded op into any book with add/cancel/modify.
template <class Book>
inline void apply(Book& book, const Op& op) {
  switch (op.type) {
    case MsgType::NewOrder: book.add(op.id, op.side, op.ord_type, op.tif, op.price, op.qty); break;
    case MsgType::Cancel: book.cancel(op.id); break;
    case MsgType::Modify: book.modify(op.id, op.price, op.qty); break;
  }
}

}  // namespace lobster::wire
