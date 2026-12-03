# lobster

A low-latency **limit order book and matching engine** in C++20, the core piece of every stock exchange and every trading firm's simulator.

- **~30M messages/sec** on a single core, **21x faster** than the textbook `std::map` + `std::list` design (measured, see below)
- **Zero allocations on the hot path** once warmed up: orders and price levels live in index-based pools
- **Price-time priority** with limit, market, IOC and FOK orders, cancels, and cancel/replace that keeps queue priority on size-down (like real exchanges)
- **Binary wire protocol** (OUCH style, fixed size, little endian) with a decoder that never casts buffers to structs
- **Differential fuzzing**: 1.6M+ randomized messages per test run are checked event by event against a slow reference book. Clean under ASan and UBSan.

```
$ ./lobster_replay session.bin
messages   1000000 (decoded + matched in 0.105 s, 9.5 M msgs/s)
trades     67278
volume     3319113
vwap       9969.98

        BID (qty @ px) | ASK (px x qty)
           4260 @ 9944 | 9945 x 43761
          72030 @ 9943 | 9946 x 48160
          54618 @ 9942 | 9947 x 39231
```

## Design

```mermaid
flowchart LR
    W[wire bytes] -->|decode| OP[Op]
    OP --> B{OrderBook}
    B -->|id lookup O 1| H[IdMap<br/>open addressing]
    B --> BIDS[bids: sorted vector<br/>best price at back]
    B --> ASKS[asks: sorted vector<br/>best price at back]
    BIDS --> L1[PriceLevel pool]
    ASKS --> L1
    L1 --> O1[Order pool<br/>intrusive FIFO per level]
    B -->|on_trade / on_cancel ...| LS[Listener<br/>template param, no virtuals]
```

The choices that matter, and why:

| Decision | Why |
|---|---|
| **Prices are integer ticks** (`int64`) | Floating point prices make "is 100.1 == 100.1" a bug. Every real venue uses integer ticks. |
| **Price levels in a sorted vector, best price at the back** | Almost all activity is at the top of the book, so adding or removing the best level is `push_back` / `pop_back`. Lookup scans the top 8 levels, then falls back to binary search, so deep books are still `O(log n)`. A `std::map` pays a pointer chase per level and an allocation per new level. |
| **Orders in a pool, linked by 32-bit indices** | Half the size of pointers, so more of the book fits in cache. Indices stay valid when the pool grows. Freed slots are reused LIFO so they are still warm in cache. |
| **Intrusive doubly linked FIFO per level** | `O(1)` cancel from the middle of a queue without searching it. |
| **Custom open addressing hash map** for id → order | `std::unordered_map` chases a heap node per lookup. Here keys and values are inline in one array. Deletes use backward-shift, so no tombstones slowly poison the table. |
| **Listener is a template parameter** | Event callbacks are inlined. An unused callback compiles to nothing. No virtual calls on the hot path. |
| **Wire decode uses `memcpy`** | Reading a packed struct straight out of a network buffer is undefined behavior (alignment, strict aliasing). `memcpy` of a fixed size compiles to a single load anyway. |

### Matching rules

- An incoming order trades against the best opposite price first, and within a price against the **oldest** order first. Trades print at the **resting** order's price.
- `GTC` limit orders rest whatever is left. `IOC` and market orders cancel the remainder. `FOK` checks available liquidity first and is rejected untouched if it cannot fully fill.
- `modify` to a smaller size at the same price keeps queue position. Any other change (new price, or more size) loses priority and may trade immediately, same as Nasdaq and CME.
- Duplicate live ids, zero size, non-positive limit prices and unknown ids are rejected with a reason code.

## Testing

Correctness for a matching engine is not "the unit tests pass", it is "every event is right in every order, forever". So the main test is **differential fuzzing**:

1. `tests/reference_book.hpp` is the slow, obviously correct version (`std::map` of `std::list`, about 150 lines).
2. The fuzzer runs random sessions through both books and requires the **exact same event stream** (accepts, trades, cancels, rejects, in order) and the **exact same depth on both sides after every message**.
3. The hostile session generator uses an 11-tick price band so levels constantly fill and empty, reuses ids, sends zero sizes, bad prices and unknown cancels, and starts the fast book at a tiny capacity so every pool and hash table growth path runs.

400 hostile sessions x 4,000 messages plus 5 realistic sessions x 200,000 messages run on every `ctest`.

**Does the fuzzer actually catch bugs?** Changing a single `<=` to `<` in the queue priority rule for `modify` is caught within 3,000 messages:

```
mismatch: seed=20 step=2754
```

The hash map gets its own fuzz test: 2M random insert/erase/find operations against `std::unordered_map` over a small key space, to force long probe chains and deletes in the middle of them.

CI builds with GCC and Clang, and runs everything again under AddressSanitizer + UndefinedBehaviorSanitizer.

## Benchmarks

`lobster_bench` generates a realistic session (50% adds, 42% cancels, 8% modifies, ~6% of adds aggressive, prices clustered near the mid, book held around 5,000 resting orders), then:

- times **every message** with `rdtsc` and reports percentiles
- replays the same session through the `std::map` reference book for an honest speedup number

10M messages, single thread, on a **2 vCPU cloud VM** (Intel Xeon @ 2.1 GHz), GCC 13, `-O3 -march=native`:

| | |
|---|---|
| Throughput | **29.6 M msgs/s** (≈ 34 ns/msg average) |
| Reference (`std::map` + `std::list`) | 1.4 M msgs/s |
| Speedup | **21.1x** |
| p50 / p99 / p99.9 per message | 150 / 463 / 672 ns |

Per-message percentiles include `rdtsc` overhead and virtualization noise from the VM, so they are an upper bound. Bare metal with a pinned core will be lower.

## Build

Needs CMake 3.20+ and a C++20 compiler. No other dependencies.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure    # or ./build/lobster_tests

./build/lobster_bench 10000000                # benchmark
./build/lobster_gen session.bin 1000000       # write a binary session file
./build/lobster_replay session.bin --trades   # replay it and print every trade
```

Sanitizer build:

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DLOBSTER_SANITIZE=ON
cmake --build build-asan -j && ./build-asan/lobster_tests
```

## Layout

```
include/lobster/
  order_book.hpp   matching engine
  id_map.hpp       open addressing hash map
  pool.hpp         index-based object pool
  wire.hpp         binary protocol encode/decode
  flow.hpp         seeded synthetic order flow generator
  types.hpp
tests/             unit tests, differential fuzzer, reference book
bench/             latency + throughput benchmark
tools/             lobster_gen, lobster_replay
```

## What I'd build next

- Multi-instrument gateway: one book per symbol, sharded across cores with an SPSC ring buffer per shard
- NASDAQ ITCH 5.0 parser to replay real historical market data
- Self-trade prevention and price bands
- Market data publisher (top of book + incremental depth updates)

## License

MIT
