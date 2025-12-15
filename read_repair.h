// read_repair.h
#pragma once
#include <vector>
#include <string>
#include <cstdint>

struct ReadRepairPlan {
  std::vector<uint64_t> max_ts;     // N
  std::vector<uint8_t> stale_mask;  // R*N
};


// ReadRepairPlan compute_lww_plan(const std::vector<uint64_t>& ts_flat,
//                                 const std::vector<uint8_t>& replica_ok,
//                                 size_t R,
//                                 size_t N);

ReadRepairPlan compute_lww_plan_simd(const std::vector<uint64_t>& ts_flat,
                                const std::vector<uint8_t>& replica_ok,
                                size_t R,
                                size_t N);

ReadRepairPlan compute_lww_plan_simd_soa(const std::vector<uint64_t>& ts_flat,
    const std::vector<uint8_t>& replica_ok,
    size_t R,
    size_t N);

ReadRepairPlan compute_lww_plan_scalar(const std::vector<uint64_t>& ts_flat,
                                const std::vector<uint8_t>& replica_ok,
                                size_t R,
                                size_t N);

void repair_to_node(const std::string& node, const std::string& key,
                           const std::string& val, uint64_t ts);

ReadRepairPlan compute_lww_plan(
    const std::vector<uint64_t>& ts_flat,
    const std::vector<uint8_t>& replica_ok,
    size_t R,
    size_t N);