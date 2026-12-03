// Replays a binary session file through the matching engine and prints a
// summary plus the final top of book.
//
//   ./lobster_replay session.bin [--trades]

#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

#include "lobster/order_book.hpp"
#include "lobster/wire.hpp"

using namespace lobster;

namespace {
struct Stats {
  bool print_trades = false;
  std::uint64_t trades = 0, volume = 0, notional = 0, accepts = 0, rejects = 0, cancels = 0;
  Price last = 0;

  void on_accept(OrderId) { ++accepts; }
  void on_reject(OrderId, RejectReason) { ++rejects; }
  void on_trade(const Trade& t) {
    ++trades;
    volume += t.qty;
    notional += static_cast<std::uint64_t>(t.price) * t.qty;
    last = t.price;
    if (print_trades) {
      std::printf("TRADE maker=%llu taker=%llu %s %u @ %lld\n", static_cast<unsigned long long>(t.maker),
                  static_cast<unsigned long long>(t.taker), t.taker_side == Side::Buy ? "BUY " : "SELL",
                  t.qty, static_cast<long long>(t.price));
    }
  }
  void on_cancel(OrderId, Qty) { ++cancels; }
  void on_modify(OrderId) {}
};
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s session.bin [--trades]\n", argv[0]);
    return 2;
  }
  std::FILE* f = std::fopen(argv[1], "rb");
  if (!f) {
    std::perror(argv[1]);
    return 1;
  }
  std::vector<std::uint8_t> buf;
  std::uint8_t chunk[1 << 16];
  std::size_t got;
  while ((got = std::fread(chunk, 1, sizeof chunk, f)) > 0) buf.insert(buf.end(), chunk, chunk + got);
  std::fclose(f);

  Stats stats;
  stats.print_trades = argc > 2 && std::strcmp(argv[2], "--trades") == 0;
  OrderBook<Stats> book(stats, 1 << 20);

  const auto t0 = std::chrono::steady_clock::now();
  std::size_t pos = 0, msgs = 0;
  while (pos < buf.size()) {
    wire::Op op;
    std::size_t used = 0;
    const auto st = wire::decode(buf.data() + pos, buf.size() - pos, op, used);
    if (st != wire::DecodeStatus::Ok) {
      std::fprintf(stderr, "decode error at byte %zu (status %d)\n", pos, static_cast<int>(st));
      return 1;
    }
    wire::apply(book, op);
    pos += used;
    ++msgs;
  }
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

  std::printf("messages   %zu (decoded + matched in %.3f s, %.1f M msgs/s)\n", msgs, secs,
              static_cast<double>(msgs) / secs / 1e6);
  std::printf("trades     %llu\n", static_cast<unsigned long long>(stats.trades));
  std::printf("volume     %llu\n", static_cast<unsigned long long>(stats.volume));
  if (stats.volume) {
    std::printf("vwap       %.2f\n", static_cast<double>(stats.notional) / static_cast<double>(stats.volume));
  }
  std::printf("rejects    %llu\n", static_cast<unsigned long long>(stats.rejects));
  std::printf("resting    %zu orders\n\n", book.order_count());

  const auto bids = book.depth(Side::Buy, 5);
  const auto asks = book.depth(Side::Sell, 5);
  std::printf("%22s | %-22s\n", "BID (qty @ px)", "ASK (px x qty)");
  for (std::size_t i = 0; i < 5; ++i) {
    char l[64] = "", r[64] = "";
    if (i < bids.size()) {
      std::snprintf(l, sizeof l, "%llu @ %lld", static_cast<unsigned long long>(bids[i].qty),
                    static_cast<long long>(bids[i].price));
    }
    if (i < asks.size()) {
      std::snprintf(r, sizeof r, "%lld x %llu", static_cast<long long>(asks[i].price),
                    static_cast<unsigned long long>(asks[i].qty));
    }
    std::printf("%22s | %-22s\n", l, r);
  }
  return 0;
}
