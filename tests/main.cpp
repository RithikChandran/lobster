#include <chrono>
#include <cstdio>
#include <cstring>

#include "check.hpp"

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int ran = 0;
  int failed_cases = 0;
  for (const auto& c : check::registry()) {
    if (filter && !std::strstr(c.name, filter)) continue;
    const int before = check::failures();
    const auto t0 = std::chrono::steady_clock::now();
    c.fn();
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const bool ok = check::failures() == before;
    std::printf("[%s] %-42s %8.1f ms\n", ok ? " OK " : "FAIL", c.name, ms);
    ++ran;
    failed_cases += !ok;
  }
  std::printf("\n%d tests, %d failed\n", ran, failed_cases);
  return failed_cases == 0 ? 0 : 1;
}
