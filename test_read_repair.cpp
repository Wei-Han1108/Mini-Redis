#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "read_repair.h"
#include <vector>
#include <cstdint>

TEST_CASE("LWW single key, 3 replicas") {
  size_t R = 3, N = 1;

  // A=100, B=200, C=150
  std::vector<uint64_t> ts_flat = {
    100,
    200,
    150
  };
  std::vector<uint8_t> replica_ok = {1, 1, 1};

  auto plan = compute_lww_plan(ts_flat, replica_ok, R, N);

  CHECK(plan.max_ts.size() == 1);
  CHECK(plan.max_ts[0] == 200);

  // stale_mask[r*N + i]
  CHECK(plan.stale_mask[0] == 1); // A stale
  CHECK(plan.stale_mask[1] == 0); // B winner
  CHECK(plan.stale_mask[2] == 1); // C stale
}

TEST_CASE("Key missing vs replica unreachable") {
  size_t R = 3, N = 2;

  // A: [100, 0]
  // B: [200, 300]
  // C: unreachable
  std::vector<uint64_t> ts_flat = {
    100, 0,
    200, 300,
    0,   0
  };
  std::vector<uint8_t> replica_ok = {1, 1, 0};

  auto plan = compute_lww_plan(ts_flat, replica_ok, R, N);

  CHECK(plan.max_ts[0] == 200);
  CHECK(plan.max_ts[1] == 300);

  // A stale on both
  CHECK(plan.stale_mask[0 * N + 0] == 1);
  CHECK(plan.stale_mask[0 * N + 1] == 1);

  // B winner
  CHECK(plan.stale_mask[1 * N + 0] == 0);
  CHECK(plan.stale_mask[1 * N + 1] == 0);

  // C unreachable => must NOT repair
  CHECK(plan.stale_mask[2 * N + 0] == 0);
  CHECK(plan.stale_mask[2 * N + 1] == 0);
}

TEST_CASE("All replicas equal timestamps") {
  size_t R = 3, N = 2;

  std::vector<uint64_t> ts_flat = {
    100, 200,
    100, 200,
    100, 200
  };
  std::vector<uint8_t> replica_ok = {1, 1, 1};

  auto plan = compute_lww_plan(ts_flat, replica_ok, R, N);

  CHECK(plan.max_ts[0] == 100);
  CHECK(plan.max_ts[1] == 200);

  for (auto x : plan.stale_mask) {
    CHECK(x == 0);
  }
}

TEST_CASE("Random mixed batch") {
  size_t R = 3, N = 4;

  std::vector<uint64_t> ts_flat = {
    10, 50,  0,  40,
    20, 30, 60,  0,
    15, 55, 10, 45
  };
  std::vector<uint8_t> replica_ok = {1, 1, 1};

  auto plan = compute_lww_plan(ts_flat, replica_ok, R, N);

  CHECK(plan.max_ts == std::vector<uint64_t>({20, 55, 60, 45}));

  // just spot-check a few
  CHECK(plan.stale_mask[0 * N + 0] == 1); // 10 < 20
  CHECK(plan.stale_mask[1 * N + 2] == 0); // 60 winner
  CHECK(plan.stale_mask[2 * N + 1] == 0); // 55 winner
}
