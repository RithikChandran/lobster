// Latency + throughput benchmark.
//
// Replays a synthetic session (default 10M messages) through the engine and
// times every single message with the CPU timestamp counter, then reports
// percentiles. Also replays the same session through the std::map reference
// book so the speedup is measured, not claimed.
//
//   ./lobster_bench [messages] [seed]

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "lobster/flow.hpp"
#include "lobster/order_book.hpp"
#include "reference_book.hpp"

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
static inline std::uint64_t ticks() { return __rdtsc(); }
#else
static inline std::uint64_t ticks() {
  return static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
}
#endif

using namespace lobster;
using Clock = std::chrono::steady_clock;

namespace {

// Counts events so the compiler cannot delete the work.
struct CountingListener {
  std::uint64_t trades = 0, volume = 0, accepts = 0, cancels = 0, rejects = 0;
  void on_accept(OrderId) noexcept { ++accepts; }
  void on_reject(OrderId, RejectReason) noexcept { ++rejects; }
  void on_trade(const Trade& t) noexcept {
    ++trades;
    volume += t.qty;
  }
  void on_cancel(OrderId, Qty) noexcept { ++cancels; }
  void on_modify(OrderId) noexcept {}
};

double ticks_per_ns() {
  const auto t0 = Clock::now();
  const auto c0 = ticks();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const auto c1 = ticks();
  const auto t1 = Clock::now();
  return static_cast<double>(c1 - c0) /
         static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
}

template <class Book>
double throughput(const std::vector<wire::Op>& ops) {
  CountingListener l;
  Book book(l);
  const auto t0 = Clock::now();
  for (const auto& op : ops) wire::apply(book, op);
  const double s = std::chrono::duration<double>(Clock::now() - t0).count();
  if (l.accepts == 0) std::abort();
  return static_cast<double>(ops.size()) / s;
}

}  // namespace

int main(int argc, char** argv) {
  const std::size_t n = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 10'000'000;
  flow::Config cfg;
  if (argc > 2) cfg.seed = std::strtoull(argv[2], nullptr, 10);

  std::printf("generating %zu messages (seed %llu)...\n", n, static_cast<unsigned long long>(cfg.seed));
  const auto ops = flow::generate(n, cfg);

  std::size_t adds = 0, cancels = 0, modifies = 0;
  for (const auto& op : ops) {
    adds += op.type == wire::MsgType::NewOrder;
    cancels += op.type == wire::MsgType::Cancel;
    modifies += op.type == wire::MsgType::Modify;
  }
  const auto share = [n](std::size_t k) { return 100.0 * static_cast<double>(k) / static_cast<double>(n); };
  std::printf("mix: %.1f%% add, %.1f%% cancel, %.1f%% modify\n\n", share(adds), share(cancels),
              share(modifies));

  // ---- per message latency
  const double tpn = ticks_per_ns();
  std::vector<std::uint32_t> lat(n);
  CountingListener l;
  {
    OrderBook<CountingListener> book(l, n / 2);
    for (std::size_t i = 0; i < n; ++i) {
      const auto c0 = ticks();
      wire::apply(book, ops[i]);
      const auto c1 = ticks();
      lat[i] = static_cast<std::uint32_t>(std::min<std::uint64_t>(c1 - c0, ~std::uint32_t{0}));
    }
    std::printf("session: %llu trades, %llu shares, %llu rejects, %zu orders resting at end\n\n",
                static_cast<unsigned long long>(l.trades), static_cast<unsigned long long>(l.volume),
                static_cast<unsigned long long>(l.rejects), book.order_count());
  }
  std::sort(lat.begin(), lat.end());
  auto pct = [&](double p) {
    const auto idx = std::min(n - 1, static_cast<std::size_t>(p / 100.0 * static_cast<double>(n)));
    return static_cast<double>(lat[idx]) / tpn;
  };
  std::printf("latency per message (includes ~%.0f ns timer overhead)\n", pct(0) );
  std::printf("  p50    %7.0f ns\n", pct(50));
  std::printf("  p90    %7.0f ns\n", pct(90));
  std::printf("  p99    %7.0f ns\n", pct(99));
  std::printf("  p99.9  %7.0f ns\n", pct(99.9));
  std::printf("  p99.99 %7.0f ns\n\n", pct(99.99));

  // ---- throughput, no per message timer
  const double fast = throughput<OrderBook<CountingListener>>(ops);
  const double ref = throughput<testing::ReferenceBook<CountingListener>>(ops);
  std::printf("throughput\n");
  std::printf("  lobster          %6.1f M msgs/s\n", fast / 1e6);
  std::printf("  std::map + list  %6.1f M msgs/s\n", ref / 1e6);
  std::printf("  speedup          %6.1fx\n", fast / ref);
  return 0;
}
