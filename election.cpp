// election.cpp
#include "election.h"
#include "node_state.h"
#include "resp.h"
#include "replication_sender.h"
#include "replication.h"
#include "heartbeat.h"   // 为了拿 g_membership / g_hb_mu（如果已在头文件暴露可不加）

#include <atomic>
#include <chrono>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>


static std::vector<std::string> g_all_nodes;
static std::mutex g_election_mu;

// 防止 election 风暴：同时只跑一个 election
static std::atomic<bool> g_election_running{false};

static int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

static void broadcast_coordinator() {
  std::cerr << "[ELECTION] broadcast coordinator from " << g_self_id << "\n";
  for (const auto& n : g_all_nodes) {
    if (n == g_self_id) continue;

    FILE* fp = nullptr;
    if (!connect_to(n, &fp)) {
      std::cerr << "[ELECTION] -> connect fail " << n << "\n";
      continue;
    }

    send_cmd(fp, {"COORDINATOR", g_self_id});
    std::string line;
    read_line_crlf(fp, line); // 忽略结果也行
    fclose(fp);
  }
}

static void on_become_leader_common() {
    std::cout << "[DBG0] leader init done self=" << g_self_id << "\n";  
  uint64_t applied = g_applied_index.load();
  replication_reset_next_index(applied + 1);

  std::lock_guard<std::mutex> lk(g_follower_mu);
  g_follower_next_index.clear();

  std::cout << "[DBG] leader init done self=" << g_self_id << "\n";
}

static void become_leader() {
  g_role = NodeRole::Leader;
  g_leader_id = g_self_id;

  std::cout << "[ELECTION] I am leader: " << g_self_id << "\n";

  on_become_leader_common();
  broadcast_coordinator();
}

void election_init_nodes(const std::vector<std::string>& nodes) {
    std::cout << "[ELECTION] init , self=" << g_self_id
            << " leader=" << g_leader_id << "\n";
  std::lock_guard<std::mutex> lk(g_election_mu);
  g_all_nodes = nodes;
}

void election_on_coordinator(const std::string& leader_id) {
    std::cout << "[ELECTION] cooo, self=" << g_self_id
            << " leader=" << g_leader_id << "\n";
  // 如果已知 leader 更大，忽略更小 coordinator（防抖）
  if (!g_leader_id.empty() && g_leader_id > leader_id) {
    std::cout << "[ELECTION] ignore COORDINATOR from " << leader_id
              << " because current leader=" << g_leader_id << "\n";
    return;
  }

  g_leader_id = leader_id;

  if (leader_id == g_self_id) {
    g_role = NodeRole::Leader;
    std::cout << "[ELECTION] confirmed leader: " << g_self_id << "\n";
    on_become_leader_common();
  } else {
    g_role = NodeRole::Follower;
    std::cout << "[ELECTION] new leader: " << leader_id
              << " self=" << g_self_id << " role=Follower\n";
  }

  g_election_running.store(false);
}

// 选举：只在“leader 死亡”后被 HB 调用
void trigger_election() {
    std::cout << "[ELECTION] elelelel, self=" << g_self_id
            << " leader=" << g_leader_id << "\n";
  static std::atomic<int64_t> last_start_ms{0};
  int64_t now = now_ms();

  int64_t prev = last_start_ms.load();
  if (now - prev < 300) return; // 冷却，抗抖动
  last_start_ms.store(now);

  std::cout << "[ELECTION] triggered by HB, self=" << g_self_id
            << " leader=" << g_leader_id << "\n";

  bool expected = false;
  if (!g_election_running.compare_exchange_strong(expected, true)) return;

  std::thread([] {
    // 1) 计算当前 Alive 节点中最大的 id（包含自己）
    std::string winner = g_self_id;

    {
      std::lock_guard<std::mutex> lk(g_hb_mu);
      for (const auto& [node, st] : g_membership) {
        if (st == NodeStatus::Alive && node > winner) {
          winner = node;
        }
      }
    }

    std::cout << "[ELECTION] computed winner=" << winner
              << " self=" << g_self_id << "\n";

    // 2) 如果我就是 winner，则成为 leader 并广播
    //    否则我只更新本地 leader_id，等待 winner 广播 COORDINATOR（或主动就认定它）
    if (winner == g_self_id) {
      become_leader();
    } else {
      g_role = NodeRole::Follower;
      g_leader_id = winner;
      std::cout << "[ELECTION] follow computed leader=" << g_leader_id
                << " self=" << g_self_id << "\n";
      // 可选：也可以不等 coordinator，直接认它
    }

    g_election_running.store(false);
  }).detach();
}
