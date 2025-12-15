// meta_client.h 
#pragma once
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#include "resp.h"

struct RespGetTsReply {
  bool ok = false;
  bool has_value = false;
  std::string value;
  uint64_t ts = 0;
};

struct FanoutMeta {
  size_t R = 0;
  size_t N = 0;
  std::vector<uint64_t> ts_flat;   // R * N
  std::vector<uint8_t> replica_ok; // R (0/1)
};

bool rpc_getts(const std::string& node, const std::string& key, RespGetTsReply& out);

void rpc_setts_fire_and_forget(const std::string& node,
                                      const std::string& key,
                                      const std::string& value,
                                      uint64_t ts);

FanoutMeta fanout_mgetmeta(const std::vector<std::string>& replicas,
                           const std::vector<std::string>& keys);

// 读一个 RESP integer（形如 ":123\r\n"）
inline bool resp_read_int64(FILE* fp, int64_t& out) {
  std::string line;
  if (!read_line_crlf(fp, line)) return false;
  if (line.empty() || line[0] != ':') return false;
  out = std::stoll(line.substr(1));
  return true;
}

// 读一个 RESP array header（形如 "*3\r\n"）
inline bool resp_read_array_len(FILE* fp, size_t& n) {
  std::string line;
  if (!read_line_crlf(fp, line)) return false;
  if (line.empty() || line[0] != '*') return false;
  n = (size_t)std::stoull(line.substr(1));
  return true;
}

// 专用：读 MGETMETA 返回的 uint64 list（key 不存在 => 0）
inline bool resp_read_u64_array(FILE* fp, std::vector<uint64_t>& out) {
  out.clear();
  size_t n = 0;
  if (!resp_read_array_len(fp, n)) return false;
  out.resize(n);

  for (size_t i = 0; i < n; ++i) {
    int64_t x = 0;
    if (!resp_read_int64(fp, x)) return false;
    out[i] = (x <= 0) ? 0ull : (uint64_t)x;
  }
  return true;
}
