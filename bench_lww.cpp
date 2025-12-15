#include "read_repair.h"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

using Clock = std::chrono::high_resolution_clock;

// ------------------------
// config
// ------------------------
constexpr int WARMUP = 5;
constexpr int ITERS  = 50;

// ------------------------
// helpers
// ------------------------
static std::vector<uint64_t> gen_ts_flat(size_t R, size_t N) {
  std::vector<uint64_t> ts(R * N);
  std::mt19937_64 rng(123);

  for (size_t i = 0; i < R * N; ++i) {
    ts[i] = rng() % 1000000;
  }
  return ts;
}

static std::vector<uint8_t> gen_replica_ok(size_t R) {
  std::vector<uint8_t> ok(R, 1);
  return ok;
}

template <typename Fn>
static double bench_one(const char* name,
                        Fn&& fn,
                        const std::vector<uint64_t>& ts_flat,
                        const std::vector<uint8_t>& replica_ok,
                        size_t R,
                        size_t N) {
  // warmup
  for (int i = 0; i < WARMUP; ++i) {
    fn(ts_flat, replica_ok, R, N);
  }

  auto t0 = Clock::now();
  for (int i = 0; i < ITERS; ++i) {
    fn(ts_flat, replica_ok, R, N);
  }
  auto t1 = Clock::now();

  double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  double avg_ms = ms / ITERS;
  double throughput = (double)N / (avg_ms * 1e-3) / 1e6;

  std::cout << name
            << " | R=" << R
            << " N=" << N
            << " avg=" << avg_ms << " ms"
            << " throughput=" << throughput << " M keys/s\n";

  return avg_ms;
}

// ------------------------
// main
// ------------------------
int main() {
  std::vector<size_t> Ns = {1024, 4096, 16384};
  size_t R = 3;

  for (size_t N : Ns) {
    auto ts_flat = gen_ts_flat(R, N);
    auto replica_ok = gen_replica_ok(R);

    std::cout << "---------------------------------\n";

    bench_one(
        "scalar",
        compute_lww_plan_scalar,
        ts_flat,
        replica_ok,
        R,
        N);

    bench_one(
        "simd",
        compute_lww_plan_simd,
        ts_flat,
        replica_ok,
        R,
        N);

    bench_one(
        "simd_soa",
        compute_lww_plan_simd_soa,
        ts_flat,
        replica_ok,
        R,
        N);
  }

  return 0;
}
