// meta_client.cpp
#include <future>
#include <string>
#include <vector>
#include <cstdint>
#include <cstdio>

#include "meta_client.h"

#include "meta_client.h"
#include "resp.h"
#include <future>
#include <cstdio>



static bool parse_getts_reply(FILE* fp, RespGetTsReply& out) {
  // 期望：*2 \r\n  然后 bulk 或 $-1，再然后 :<ts>
  std::string line;
  if (!read_line_crlf(fp, line)) return false;
  if (line.size() < 1 || line[0] != '*') return false;
  int n = std::stoi(line.substr(1));
  if (n != 2) return false;

  // element 0: bulk or nil
  if (!read_line_crlf(fp, line)) return false;
  if (line.size() < 1 || line[0] != '$') return false;
  int len = std::stoi(line.substr(1));
  if (len < 0) {
    out.has_value = false;
  } else {
    out.has_value = true;
    out.value.resize((size_t)len);
    if (!read_exact(fp, out.value.data(), (size_t)len)) return false;
    // consume \r\n
    char crlf[2];
    if (!read_exact(fp, crlf, 2)) return false;
  }

  // element 1: integer
  if (!read_line_crlf(fp, line)) return false;
  if (line.size() < 1 || line[0] != ':') return false;
  out.ts = (uint64_t)std::stoull(line.substr(1));

  out.ok = true;
  return true;
}

bool rpc_getts(const std::string& node, const std::string& key, RespGetTsReply& out) {
  FILE* fp = nullptr;
  if (!connect_to(node, &fp)) return false;

  send_cmd(fp, {"GETTS", key});
  bool ok = parse_getts_reply(fp, out);

  fclose(fp);
  return ok && out.ok;
}

void rpc_setts_fire_and_forget(const std::string& node,
                                      const std::string& key,
                                      const std::string& value,
                                      uint64_t ts) {
  FILE* fp = nullptr;
  if (!connect_to(node, &fp)) return;

  // 复用你已有的 SETTS
  send_cmd(fp, {"SETTS", key, value, std::to_string(ts)});

  // 可忽略返回，但最好读一行避免对端阻塞（轻量）
  std::string line;
  read_line_crlf(fp, line);
  fclose(fp);
}


struct MetaReply {
  bool ok = false;
  std::vector<uint64_t> ts; // N
};

static MetaReply fetch_mgetmeta_one(const std::string& node,
                                   const std::vector<std::string>& keys) {
  MetaReply r;
  FILE* fp = nullptr;
  if (!connect_to(node, &fp)) return r;

  std::vector<std::string> cmd;
  cmd.reserve(1 + keys.size());
  cmd.push_back("MGETMETA");
  cmd.insert(cmd.end(), keys.begin(), keys.end());

  send_cmd(fp, cmd);

  std::vector<uint64_t> arr;
  bool ok = resp_read_u64_array(fp, arr);
  fclose(fp);

  if (!ok || arr.size() != keys.size()) return r;

  r.ok = true;
  r.ts = std::move(arr);
  return r;
}

FanoutMeta fanout_mgetmeta(const std::vector<std::string>& replicas,
                           const std::vector<std::string>& keys) {
  FanoutMeta out;
  out.R = replicas.size();
  out.N = keys.size();
  out.ts_flat.assign(out.R * out.N, 0);
  out.replica_ok.assign(out.R, 0);

  std::vector<std::future<MetaReply>> futs;
  futs.reserve(out.R);

  for (const auto& node : replicas) {
    futs.emplace_back(std::async(std::launch::async,
                                 fetch_mgetmeta_one,
                                 node,
                                 std::cref(keys)));
  }

  for (size_t r = 0; r < out.R; ++r) {
    MetaReply rep = futs[r].get();
    if (!rep.ok) continue;

    out.replica_ok[r] = 1;
    for (size_t i = 0; i < out.N; ++i) {
      out.ts_flat[r * out.N + i] = rep.ts[i];
    }
  }

  return out;
}
