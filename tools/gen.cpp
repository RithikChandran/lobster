// Writes a synthetic order entry session in the binary wire format.
//
//   ./lobster_gen session.bin [messages] [seed]

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "lobster/flow.hpp"
#include "lobster/wire.hpp"

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s out.bin [messages=1000000] [seed=42]\n", argv[0]);
    return 2;
  }
  const std::size_t n = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1'000'000;
  lobster::flow::Config cfg;
  if (argc > 3) cfg.seed = std::strtoull(argv[3], nullptr, 10);

  const auto ops = lobster::flow::generate(n, cfg);
  std::vector<std::uint8_t> buf;
  buf.reserve(n * lobster::wire::kNewOrderSize);
  for (const auto& op : ops) lobster::wire::encode(buf, op);

  std::FILE* f = std::fopen(argv[1], "wb");
  if (!f) {
    std::perror(argv[1]);
    return 1;
  }
  std::fwrite(buf.data(), 1, buf.size(), f);
  std::fclose(f);
  std::printf("wrote %zu messages (%.1f MB) to %s\n", n, static_cast<double>(buf.size()) / 1e6, argv[1]);
  return 0;
}
