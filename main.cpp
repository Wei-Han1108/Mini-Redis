#include "consistent_hash.h"
#include "node_state.h"
#include "replication_sender.h"
#include "replication_catchup.h"
#include "heartbeat.h"
#include "kv.h"
#include "election.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <chrono>

// 全局 ring
ConsistentHashRing g_ring(256);

// server entry
void run_server(int nthreads, int port, KVStore* kv);

int main(int argc, char** argv) {
  KVStore kv;

  if (argc < 3) {
    std::cerr << "Usage: " << argv[0]
              << " <self_port> <node1> <node2> ...\n";
    return 1;
  }

  // 1️⃣ self_id
  int self_port = std::atoi(argv[1]);
  g_self_id = "127.0.0.1:" + std::to_string(self_port);

  // 2️⃣ collect all nodes
  std::vector<std::string> nodes;
  for (int i = 2; i < argc; ++i) {
    nodes.emplace_back(argv[i]);
  }

  // 3️⃣ build ring
  for (const auto& n : nodes) {
    g_ring.add_node(n);
  }

  // 4️⃣ election init（只注册节点列表）
  election_init_nodes(nodes);

  // 5️⃣ 启动时一律 follower
  g_role = NodeRole::Follower;
  g_leader_id.clear();

  g_nodes = nodes;

  std::cout << "[INIT] Role=Follower leader=<empty> self="
            << g_self_id << "\n";
  
  // 6️⃣ 启动后台线程r
  start_replication_threads(nodes);
  start_follower_catchup(&kv);
  start_heartbeat_threads(nodes);

  // ⚠️ 不在 main 里 probe / trigger election
  // election 只由 heartbeat checker 在 leader DEAD 时触发

  // 7️⃣ 启动 RESP server（阻塞）
  run_server(32, self_port, &kv);

  return 0;
}
