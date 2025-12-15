// heartbeat
#include "heartbeat.h"
#include "node_state.h"
#include "resp.h"
#include "election.h"

#include <chrono>
#include <cstdio>
#include <iostream>
#include <thread>
#include <vector>

std::unordered_map<std::string, int64_t> g_last_seen_ms;
std::unordered_map<std::string, NodeStatus> g_membership;
std::mutex g_hb_mu;
// -------------------- helpers --------------------

static int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(
           steady_clock::now().time_since_epoch())
      .count();
}

// -------------------- sender --------------------
static void heartbeat_sender_loop(const std::vector<std::string>& nodes) {
  std::cout << "[HB] heartbeat sender loop started\n";

  while (true) {
    int64_t now = now_ms();

    for (const auto& n : nodes) {
      if (n == g_self_id) continue;

      FILE* fp = nullptr;
      if (!connect_to(n, &fp)) {
        // std::cout << "[HB] connect failed to " << n << "\n";
        continue;
      }

        std::string leader =
            (g_role == NodeRole::Leader ? g_self_id : "-");

        send_cmd(fp, {
        "HB.PING",
        g_self_id,
        std::to_string(now),
        leader
        });

      fclose(fp);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}


// -------------------- checker --------------------

static void heartbeat_checker_loop() {
  std::cout << "[HB] heartbeat checker loop started\n";

  const int64_t STARTUP_GRACE_MS = 1000;
  int64_t start_ms = now_ms();

  static std::atomic<bool> initial_election_done{false};

  while (true) {
    int64_t now = now_ms();

    std::vector<std::string> newly_dead;
    std::vector<std::string> newly_alive;

    {
      std::lock_guard<std::mutex> lk(g_hb_mu);

      for (auto& [node, last_seen] : g_last_seen_ms) {
        if (node == g_self_id) continue;

        int64_t delta = now - last_seen;

        // 启动宽限期：不判 DEAD
        if (now - start_ms < STARTUP_GRACE_MS) {
          continue;
        }

        if (delta > 300) {
          if (g_membership[node] != NodeStatus::Dead) {
            g_membership[node] = NodeStatus::Dead;
            newly_dead.push_back(node);
          }
        } else {
          if (g_membership[node] != NodeStatus::Alive) {
            g_membership[node] = NodeStatus::Alive;
            newly_alive.push_back(node);
          }
        }
      }
    } // unlock

    // --------------------------------------------------
    // ① 冷启动 election（只做一次）
    // --------------------------------------------------
    bool seen_alive_leader = false;

    {
        std::lock_guard<std::mutex> lk(g_hb_mu);
        if (!g_leader_id.empty() &&
            g_membership[g_leader_id] == NodeStatus::Alive) {
            seen_alive_leader = true;
            // std::cout << "[HB---] seen alive leader " << g_leader_id
            //           << " self=" << g_self_id << "\n";
        }
    }

    if (!initial_election_done.load() &&
        now - start_ms >= STARTUP_GRACE_MS &&
        !seen_alive_leader) {
      std::cout << "[HB] now -start_m"
                << now -start_ms << "[HB] initial election triggered self=" << g_self_id << "\n";
      initial_election_done.store(true);
      trigger_election();
    }

    // --------------------------------------------------
    // ② leader 死亡 election（唯一允许的重选）
    // --------------------------------------------------
    for (const auto& node : newly_dead) {
      std::cout << "[HB] node DEAD: " << node
                << ", self=" << g_self_id << "\n";

      if (node == g_leader_id) {
        g_leader_id.clear();
        std::cout << "[HB] leader dead, trigger election self="
                  << g_self_id << "\n";
        trigger_election();
      }
    }

    for (const auto& node : newly_alive) {
      std::cout << "[HB] node ALIVE again: " << node << "\n";
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}




// -------------------- entry --------------------
void start_heartbeat_threads(const std::vector<std::string>& nodes) {
  election_init_nodes(nodes); 
  int64_t now = now_ms();

  std::cout << "[HB] initializing heartbeat state\n";

  for (const auto& n : nodes) {
    g_last_seen_ms[n] = now;
    g_membership[n] = NodeStatus::Alive;
    std::cout << "  [HB] init node " << n << "\n";
  }

  std::thread(heartbeat_sender_loop, nodes).detach();
  std::thread(heartbeat_checker_loop).detach();

  std::cout << "[HB] heartbeat sender + checker threads started\n";
}

