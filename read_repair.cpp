// read_repair.cpp
#include "read_repair.h"
#include "resp.h"
#include<immintrin.h>

static void lww_scalar_compute(const std::vector<uint64_t>& ts_flat,
                               const std::vector<uint8_t>& replica_ok,
                               size_t R, size_t N,
                               std::vector<uint64_t>& max_ts,
                               std::vector<uint8_t>& stale_mask) {
  max_ts.assign(N, 0);
  stale_mask.assign(R * N, 0);

  // 1️⃣ 计算 max_ts（只看可达副本）
  for (size_t i = 0; i < N; ++i) {
    uint64_t m = 0;
    for (size_t r = 0; r < R; ++r) {
      if (!replica_ok[r]) continue;
      uint64_t t = ts_flat[r * N + i];
      if (t > m) m = t;
    }
    max_ts[i] = m;
  }

  // 2️⃣ 计算 stale_mask
  for (size_t r = 0; r < R; ++r) {
    if (!replica_ok[r]) continue;  // ❌ 不可达副本直接跳过

    for (size_t i = 0; i < N; ++i) {
      uint64_t t = ts_flat[r * N + i];
      uint64_t m = max_ts[i];

      // key 不存在(t==0) 且 m>0 → stale
      stale_mask[r * N + i] = (m != 0 && t < m) ? 1 : 0;
    }
  }
}


// ReadRepairPlan compute_lww_plan(const std::vector<uint64_t>& ts_flat,
//                                 const std::vector<uint8_t>& replica_ok,
//                                 size_t R,
//                                 size_t N) {

//   ReadRepairPlan plan;
//   #ifdef USE_SIMD
//         lww_simd_compute(ts_flat,
//                         replica_ok,
//                         R, N,
//                         plan.max_ts,
//                         plan.stale_mask);
//     #else
//         lww_scalar_compute(ts_flat,
//                             replica_ok,
//                             R, N,
//                             plan.max_ts,
//                             plan.stale_mask);
//     #endif
//         return plan;
// }

void repair_to_node(const std::string& node, const std::string& key,
                           const std::string& val, uint64_t ts) {
  FILE* fp = nullptr;
  if (!connect_to(node, &fp)) return;
  send_cmd(fp, {"SETTS", key, val, std::to_string(ts)});
  fflush(fp);
  // ignore reply
  std::string line;
  read_line_crlf(fp, line);
  fclose(fp);
}


static void lww_simd_compute(const std::vector<uint64_t>& ts_flat,
                             const std::vector<uint8_t>& replica_ok,
                             size_t R, size_t N,
                             std::vector<uint64_t>& max_ts,
                             std::vector<uint8_t>& stale_mask) {
  max_ts.assign(N, 0);
  stale_mask.assign(R * N, 0);

  // -------- Phase 1: 计算 max_ts --------
  for (size_t i = 0; i < N; ++i) {
    uint64_t m = 0;

    for (size_t r = 0; r < R; ++r) {
      if (!replica_ok[r]) continue;
      uint64_t t = ts_flat[r * N + i];
      m = std::max(m, t);
    }
    max_ts[i] = m;
  }

  // -------- Phase 2: stale_mask（这里开始 SIMD）--------
  for (size_t r = 0; r < R; ++r) {
    if (!replica_ok[r]) continue;

    size_t base = r * N;
    size_t i = 0;

    // 每次处理 4 个 key
    for (; i + 4 <= N; i += 4) {
      __m256i v_ts = _mm256_loadu_si256(
          (__m256i const*)&ts_flat[base + i]);
      __m256i v_max = _mm256_loadu_si256(
          (__m256i const*)&max_ts[i]);

      __m256i cmp = _mm256_cmpgt_epi64(v_max, v_ts);
      int mask = _mm256_movemask_pd(
          _mm256_castsi256_pd(cmp));

      // 写回 stale_mask
      for (int k = 0; k < 4; ++k) {
        stale_mask[base + i + k] = (mask >> k) & 1;
      }
    }

    // tail
    for (; i < N; ++i) {
      uint64_t t = ts_flat[base + i];
      uint64_t m = max_ts[i];
      stale_mask[base + i] = (m != 0 && t < m) ? 1 : 0;
    }
  }
}

 ReadRepairPlan compute_lww_plan_scalar(const std::vector<uint64_t>& ts_flat,
                                const std::vector<uint8_t>& replica_ok,
                                size_t R,
                                size_t N) {
  ReadRepairPlan plan;
  lww_scalar_compute(ts_flat,
                            replica_ok,
                            R, N,
                            plan.max_ts,
                            plan.stale_mask);
  return plan;
}

 ReadRepairPlan compute_lww_plan_simd(const std::vector<uint64_t>& ts_flat,
                                const std::vector<uint8_t>& replica_ok,
                                size_t R,
                                size_t N) {
  ReadRepairPlan plan;
  lww_simd_compute(ts_flat,
                            replica_ok,
                            R, N,
                            plan.max_ts,
                            plan.stale_mask);
  return plan;
}


struct TsSoA {
  size_t R;                  // replica count
  size_t N;                  // key count
  std::vector<std::vector<uint64_t>> ts;  // ts[r][i]
};



static TsSoA to_soa(const std::vector<uint64_t>& ts_flat,
                    size_t R, size_t N) {
  TsSoA soa;
  soa.R = R;
  soa.N = N;
  soa.ts.resize(R);

  for (size_t r = 0; r < R; ++r) {
    soa.ts[r].resize(N);
    for (size_t i = 0; i < N; ++i) {
      soa.ts[r][i] = ts_flat[r * N + i];
    }
  }
  return soa;
}

#if defined(__AVX2__)

__attribute__((target("avx2")))
static inline __m256i max_epu64_avx2(__m256i a, __m256i b) {
  __m256i gt = _mm256_cmpgt_epi64(a, b);
  return _mm256_blendv_epi8(b, a, gt);
}

#endif

static void lww_simd_soa(const TsSoA& soa,
                         const std::vector<uint8_t>& replica_ok,
                         std::vector<uint64_t>& max_ts) {
  const size_t R = soa.R;
  const size_t N = soa.N;

  max_ts.assign(N, 0);

  size_t i = 0;
  constexpr size_t W = 4; // AVX2: 4 × uint64

  for (; i + W <= N; i += W) {
    __m256i vmax = _mm256_setzero_si256();

    for (size_t r = 0; r < R; ++r) {
      if (!replica_ok[r]) continue;

      const uint64_t* base = &soa.ts[r][i];
      __m256i v = _mm256_loadu_si256((const __m256i*)base);
      vmax = max_epu64_avx2(vmax, v);
    }

    _mm256_storeu_si256((__m256i*)&max_ts[i], vmax);
  }

  // tail
  for (; i < N; ++i) {
    uint64_t m = 0;
    for (size_t r = 0; r < R; ++r) {
      if (!replica_ok[r]) continue;
      m = std::max(m, soa.ts[r][i]);
    }
    max_ts[i] = m;
  }
}


static void compute_stale_mask_simd_soa(
    const TsSoA& soa,
    const std::vector<uint64_t>& max_ts,
    const std::vector<uint8_t>& replica_ok,
    std::vector<uint8_t>& stale_mask) {

  const size_t R = soa.R;
  const size_t N = soa.N;

  stale_mask.assign(R * N, 0);

  constexpr size_t W = 4;

  for (size_t r = 0; r < R; ++r) {
    if (!replica_ok[r]) continue;

    size_t i = 0;
    for (; i + W <= N; i += W) {
      __m256i vt = _mm256_loadu_si256((const __m256i*)&soa.ts[r][i]);
      __m256i vm = _mm256_loadu_si256((const __m256i*)&max_ts[i]);

      __m256i cmp = _mm256_cmpgt_epi64(vm, vt); // m > t

      uint64_t mask[W];
      _mm256_storeu_si256((__m256i*)mask, cmp);

      for (size_t k = 0; k < W; ++k) {
        stale_mask[r * N + i + k] = (mask[k] != 0);
      }
    }

    for (; i < N; ++i) {
      stale_mask[r * N + i] =
          (soa.ts[r][i] < max_ts[i]) ? 1 : 0;
    }
  }
}
    ReadRepairPlan compute_lww_plan_simd_soa(const std::vector<uint64_t>& ts_flat,
                                    const std::vector<uint8_t>& replica_ok,
                                    size_t R,
                                    size_t N) {
    ReadRepairPlan plan;
    TsSoA soa = to_soa(ts_flat, R, N);
    
    lww_simd_soa(soa, replica_ok, plan.max_ts);
    compute_stale_mask_simd_soa(soa, plan.max_ts, replica_ok, plan.stale_mask);
    
    return plan;
}

ReadRepairPlan compute_lww_plan(
    const std::vector<uint64_t>& ts_flat,
    const std::vector<uint8_t>& replica_ok,
    size_t R,
    size_t N)
{
#if defined(SCALAR_ONLY)

    return compute_lww_plan_scalar(ts_flat, replica_ok, R, N);

#elif defined(USE_SIMD) && defined(USE_SOA)

    return compute_lww_plan_simd_soa(ts_flat, replica_ok, R, N);

#elif defined(USE_SIMD)

    return compute_lww_plan_simd(ts_flat, replica_ok, R, N);

#else
# error "No LWW implementation selected: define SCALAR_ONLY or USE_SIMD"
#endif
}
