// replication_catchup.cpp
#include "replication_catchup.h"
#include "node_state.h"
#include "replication.h"
#include "kv.h"   
#include "resp.h"      


#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>


#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>


 

static void follower_catchup_loop(KVStore* kv) {
  while (true) {
    if (g_role.load() == NodeRole::Leader) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }

    if (g_leader_id.empty() || g_leader_id == g_self_id) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }

    FILE* fp = nullptr;
    if (!connect_to(g_leader_id, &fp)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }

    uint64_t applied = g_applied_index.load();
    send_cmd(fp, {"REPL.HELLO", g_self_id, std::to_string(applied)});

    std::string line;
    if (!read_line_crlf(fp, line)) {
      fclose(fp);
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      continue;
    }

    // +REPL.STATE <leader> <leader_last_index>
    if (!line.empty() && line[0] == '+') line.erase(0, 1);
    std::istringstream iss(line);
    std::string tag, leader_id;
    uint64_t leader_last = 0;
    iss >> tag >> leader_id >> leader_last;

    while (g_role.load() != NodeRole::Leader &&
           (applied = g_applied_index.load()) < leader_last) {

      uint64_t from = applied + 1;
      uint64_t max_n = 200;

      send_cmd(fp, {"REPL.CATCHUP", std::to_string(from), std::to_string(max_n)});

      std::vector<std::string> flat;
      if (!parse_resp_command(fp, flat)) break;
      if (flat.empty()) break;
      if (flat.size() % 5 != 0) break;

      uint64_t newest = applied;
      for (size_t i = 0; i < flat.size(); i += 5) {
        LogEntry e;
        e.index = std::stoull(flat[i + 0]);
        e.key = flat[i + 1];
        e.value = flat[i + 2];
        e.ts = std::stoull(flat[i + 3]);
        e.is_delete = (flat[i + 4] == "1");

        if (e.is_delete) kv->del(e.key, e.ts);
        else kv->set(e.key, e.value, e.ts);

        newest = e.index;
      }
      g_applied_index.store(newest);

      // ACK 带 from
      send_cmd(fp, {"REPL.ACK", g_self_id, std::to_string(newest)});
      if (!read_line_crlf(fp, line)) break;

      // 可选：再发一次 HELLO 刷新 leader_last（更准）
      // send_cmd(fp, {"REPL.HELLO", g_self_id, std::to_string(newest)}); read_line_crlf...
    }

    fclose(fp);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
}




void start_follower_catchup(KVStore* kv) {
  if (g_role == NodeRole::Leader) return;
  std::thread(follower_catchup_loop, kv).detach();
  std::cout << "[CATCHUP] follower catch-up thread started\n";
}

bool leader_get_entries(uint64_t from_index, uint64_t max_n, std::vector<LogEntry>& out) {
  out.clear();
  std::lock_guard<std::mutex> lk(g_log_mu);
  if (g_log.empty()) return true;

  uint64_t first = g_log.front().index; // 通常 1
  uint64_t last  = g_log.back().index;

  if (from_index < first) from_index = first;
  if (from_index > last) return true;

  uint64_t n = 0;
  for (uint64_t idx = from_index; idx <= last && n < max_n; ++idx, ++n) {
    out.push_back(g_log[(size_t)(idx - first)]);
  }
  return true;
}

void replica_store_entry(const LogEntry& e) {
  std::lock_guard<std::mutex> lk(g_log_mu);

  if (g_log.empty()) {
    g_log.push_back(e);
  } else {
    uint64_t last = g_log.back().index;

    if (e.index == last + 1) {
      g_log.push_back(e);
    } else if (e.index <= last) {
      // 重复 entry：忽略（你也可以检查内容一致性）
    } else {
      // gap：这里可以先不处理，交给 catchup（或直接拒绝）
      // MVP：不插入，避免产生洞
      return;
    }
  }
  // 关键：让本地 next_index 永远跟随最大 index
      replication_reset_next_index(e.index + 1);
}
