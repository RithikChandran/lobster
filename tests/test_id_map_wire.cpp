#include <unordered_map>
#include <vector>

#include "check.hpp"
#include "lobster/flow.hpp"
#include "lobster/id_map.hpp"
#include "lobster/wire.hpp"

using namespace lobster;

TEST(id_map_matches_unordered_map) {
  // Small key space means lots of collisions, long probe runs, and deletes
  // in the middle of runs, which is where backward-shift bugs would show.
  flow::Rng rng(99);
  IdMap m(8);
  std::unordered_map<std::uint64_t, std::uint32_t> ref;
  for (int i = 0; i < 2'000'000; ++i) {
    const std::uint64_t k = rng.below(5000);
    const auto op = rng.below(3);
    if (op == 0) {
      const auto v = static_cast<std::uint32_t>(rng.next());
      const bool a = m.insert(k, v);
      const bool b = ref.emplace(k, v).second;
      REQUIRE(a == b);
    } else if (op == 1) {
      REQUIRE(m.erase(k) == (ref.erase(k) == 1));
    } else {
      const auto* p = m.find(k);
      auto it = ref.find(k);
      REQUIRE((p == nullptr) == (it == ref.end()));
      if (p) REQUIRE(*p == it->second);
    }
    REQUIRE(m.size() == ref.size());
  }
}

TEST(wire_round_trip) {
  const auto ops = flow::generate(50'000);
  std::vector<std::uint8_t> buf;
  for (const auto& op : ops) wire::encode(buf, op);

  std::vector<wire::Op> back;
  std::size_t pos = 0;
  while (pos < buf.size()) {
    wire::Op op;
    std::size_t used = 0;
    REQUIRE(wire::decode(buf.data() + pos, buf.size() - pos, op, used) == wire::DecodeStatus::Ok);
    back.push_back(op);
    pos += used;
  }
  REQUIRE(back.size() == ops.size());
  for (std::size_t i = 0; i < ops.size(); ++i) {
    // Only fields that are on the wire for this message type must match.
    CHECK_EQ(back[i].type, ops[i].type);
    CHECK_EQ(back[i].id, ops[i].id);
    if (ops[i].type != wire::MsgType::Cancel) {
      CHECK_EQ(back[i].price, ops[i].price);
      CHECK_EQ(back[i].qty, ops[i].qty);
    }
    if (ops[i].type == wire::MsgType::NewOrder) CHECK(back[i] == ops[i]);
  }
}

TEST(wire_partial_and_bad_input) {
  std::vector<std::uint8_t> buf;
  wire::encode(buf, wire::Op{wire::MsgType::NewOrder, Side::Sell, OrderType::Limit,
                             TimeInForce::IOC, 7, 42, 1234});
  REQUIRE(buf.size() == wire::kNewOrderSize);
  wire::Op op;
  std::size_t used = 0;
  for (std::size_t n = 0; n < buf.size(); ++n) {
    CHECK(wire::decode(buf.data(), n, op, used) == wire::DecodeStatus::NeedMore);
  }
  CHECK(wire::decode(buf.data(), buf.size(), op, used) == wire::DecodeStatus::Ok);
  CHECK_EQ(op.price, 1234);

  buf[0] = 'Z';
  CHECK(wire::decode(buf.data(), buf.size(), op, used) == wire::DecodeStatus::BadType);
  buf[0] = 'N';
  buf[23] = 9;  // invalid time in force
  CHECK(wire::decode(buf.data(), buf.size(), op, used) == wire::DecodeStatus::BadField);
}

TEST(flow_is_deterministic) {
  flow::Config c;
  c.seed = 1234;
  CHECK(flow::generate(10'000, c) == flow::generate(10'000, c));
}
