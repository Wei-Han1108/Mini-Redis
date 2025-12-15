// replication_sender.cpp
#include "replication_sender.h"
#include "replication.h"
#include "node_state.h"
#include "resp.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <thread>
#include <sstream>


std::unordered_map<std::string, uint64_t> g_follower_next_index;
std::mutex g_follower_mu;


static uint64_t get_next_index(const std::string& follower) {
  std::lock_guard<std::mutex> lk(g_follower_mu);
  auto it = g_follower_next_index.find(follower);
  if (it == g_follower_next_index.end()) {
    // 初始值：从 1 开始（或 applied+1，更高级）
    return 1;
  }
  return it->second;
}


static void repl_thread_func(std::string follower_id) {
  while (true) {

    // 1️⃣ 不是 leader，啥也不干
    if (g_role.load() != NodeRole::Leader) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      continue;
    }

    // 2️⃣ 从全局 map 里拿 next_index
    uint64_t next_idx = get_next_index(follower_id);

    // 3️⃣ 没新日志就等
    if (next_idx > leader_last_index()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }

    // 4️⃣ 取日志
    LogEntry e;
    if (!leader_get_entry(next_idx, e)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      continue;
    }

    // 5️⃣ 连接 follower
    FILE* fp = nullptr;
    if (!connect_to(follower_id, &fp)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }

    // 6️⃣ 发送 REPL.APPEND（单条）
    std::cout << "[REPL][" << g_self_id << "] send to "
          << follower_id << " next_idx=" << next_idx << "\n";

    send_cmd(fp, {
      "REPL.APPEND", "1",
      std::to_string(e.index),
      e.key,
      e.value,
      std::to_string(e.ts),
      e.is_delete ? "1" : "0"
    });

    std::string line;
    if (!read_line_crlf(fp, line)) {
      fclose(fp);
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }

    // 7️⃣ 处理 ACK（关键）
    // 期望：+REPL.ACK <from> <applied>
    if (line.find("REPL.ACK") != std::string::npos) {
      // 简单解析 applied
      // line: "+REPL.ACK 127.0.0.1:6379 3"
    #include <sstream>

                std::istringstream iss(line.substr(1)); // 去掉 '+'
                std::string tag, from;
                uint64_t applied;
                iss >> tag >> from >> applied;

                {
                    std::lock_guard<std::mutex> lk(g_follower_mu);
                    g_follower_next_index[follower_id] = applied + 1;
                }

                std::cout << "[REPL][" << g_self_id
                                    << "] ack from " << follower_id
                                    << " applied=" << applied << "\n";
    }

    fclose(fp);
  }
}


void start_replication_threads(const std::vector<std::string>& nodes) {
  for (const auto& n : nodes) {
    if (n == g_self_id) continue;
    std::thread(repl_thread_func, n).detach();
  }
}
