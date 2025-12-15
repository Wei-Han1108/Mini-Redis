// server.cpp
#include "kv.h"
#include "thread_pool.h"
#include "node_state.h"
#include "replication.h"
#include "resp.h"
#include "heartbeat.h"
#include "election.h"
#include "replication_catchup.h"
#include "replication_sender.h"
#include "meta_client.h"
#include "read_repair.h"


#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include <chrono>
#include <future>

// ------------------------------------------------------------

static int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(
           steady_clock::now().time_since_epoch())
      .count();
}

struct RemoteVer {
  std::string node;
  bool ok = false;
  bool has_value = false;
  std::string value;
  uint64_t ts = 0;
};


static RemoteVer fetch_getv(const std::string& node,
                            const std::string& key) {
  RemoteVer r;
  r.node = node;

  FILE* fp = nullptr;
  if (!connect_to(node, &fp)) return r;

  send_cmd(fp, {"GETV", key});

  std::vector<std::string> arr;
  if (read_resp_array(fp, arr) && arr.size() == 2) {
    r.ok = true;
    r.has_value = true;
    r.value = arr[0];
    r.ts = std::stoull(arr[1]);
  } else {
    r.ok = true;
    r.has_value = false;
  }

  fclose(fp);
  return r;
}

// ------------------------------------------------------------

static void handle_client(int client_fd, KVStore* kv) {
  FILE* fp = fdopen(client_fd, "r+");
  if (!fp) {
    close(client_fd);
    return;
  }

  std::vector<std::string> argv;

  while (true) {
    argv.clear();
    if (!parse_resp_command(fp, argv)) break;
    if (argv.empty()) {
      resp_error(fp, "ERR empty command");
      fflush(fp);
      continue;
    }

    std::string cmd = argv[0];
    for (auto& c : cmd) c = char(std::toupper((unsigned char)c));

    bool replied = false;
    uint64_t ts = now_ms(); 
    // ==================== BASIC ====================
    if (cmd == "PING") {
      resp_simple(fp, "PONG");
      replied = true;

    } else if (cmd == "QUIT") {
      resp_simple(fp, "OK");
      fflush(fp);
      break;

    // ==================== KV ====================
    } 
 else if (cmd == "SET") {
  if (argv.size() < 3) {
    resp_error(fp, "ERR wrong number of arguments for 'SET'");
  } else if (g_role != NodeRole::Leader) {
    resp_error(fp, "MOVED " + g_leader_id);
  } else {
    uint64_t ts = (uint64_t)now_ms();     // ✅ LWW 时间戳
    kv->set(argv[1], argv[2], ts);
    append_log(argv[1], argv[2], ts, false); // ✅ 日志也带 ts
    resp_simple(fp, "OK");
  }
  replied = true;
}
else if (cmd == "GET") {
  if (argv.size() != 2) {
    resp_error(fp, "ERR wrong number of arguments for 'GET'");
  } else {
    auto v = kv->get(argv[1]);
    if (v) resp_bulk(fp, v->data);
    else resp_nil(fp);
  }
  replied = true;
}
else if (cmd == "GETTS") { // 本地读 不并行
  if (argv.size() < 2) {
    resp_error(fp, "ERR wrong number of arguments for 'GETTS'");
    replied = true;
  } else {
    auto v = kv->get(argv[1]); // optional<Value> where Value{data, ts}
    if (!v) {
      // 返回 array: [nil, 0]
      resp_array_header(fp, 2);
      resp_nil(fp);
      resp_integer(fp, 0);
    } else {
      resp_array_header(fp, 2);
      resp_bulk(fp, v->data);
      resp_integer(fp, (long long)v->ts);
    }
    replied = true;
  }
}
else if (cmd == "MGETTS") { // 本地批量读 不并行
  size_t n = argv.size() - 1;
  if (n == 0) {
    resp_error(fp, "ERR bad MGETTS");
    replied = true;
  } else {
    resp_array_header(fp, (int)(2 * n));
    for (size_t i = 0; i < n; ++i) {
      auto v = kv->get(argv[i + 1]);
      if (!v) {
        resp_nil(fp);
        resp_integer(fp, 0);
      } else {
        resp_bulk(fp, v->data);
        resp_integer(fp, (long long)v->ts);
      }
    }
    replied = true;
  }
}
else if (cmd == "RGET") {
  if (argv.size() < 2) {
    resp_error(fp, "ERR wrong number of arguments for 'RGET'");
    replied = true;
  } else {
    const std::string& key = argv[1];

    // nodes 列表你要能拿到（建议全局 g_all_nodes 或从 ring/nodes 配置里）
    // 假设有：extern std::vector<std::string> g_nodes;
    const int TMO = 80; // ms, 自己调

    std::vector<std::future<RemoteVer>> futs;
    futs.reserve(g_nodes.size());

    for (const auto& n : g_nodes) {
      futs.emplace_back(std::async(std::launch::async, [&, n] {
        return fetch_getv(n, key);
      }));
    }

    // reduce: pick max ts among ok responses
    RemoteVer best;
    best.ok = false;
    best.ts = 0;

    std::vector<std::pair<std::string, RemoteVer>> replies;
    replies.reserve(g_nodes.size());

    for (size_t i = 0; i < g_nodes.size(); ++i) {
      auto rv = futs[i].get();
      replies.emplace_back(g_nodes[i], rv);
      if (rv.ok && rv.ts >= best.ts) {
        best = rv;
      }
    }

    // reply to client
    if (!best.ok || !best.has_value) {
      resp_nil(fp);
    } else {
      resp_bulk(fp, best.value);
    }
    replied = true;

    // repair (async fire-and-forget)
    if (best.ok && best.has_value) {
      for (auto& [node, rv] : replies) {
        if (!rv.ok) continue;
        if (rv.ts < best.ts) {
          std::thread([node, key, v=best.value, ts=best.ts] {
            repair_to_node(node, key, v, ts);
          }).detach();
        }
      }
    }
  }
}

else if (cmd == "GETV") {
  if (argv.size() != 2) {
    resp_error(fp, "ERR wrong number of arguments for 'GETV'");
  } else {
    auto v = kv->get(argv[1]);
    if (!v) {
      resp_nil(fp);
    } else {
      resp_array(fp, {v->data, std::to_string(v->ts)});
    }
  }
  replied = true;
} else if (cmd == "RGET") {
  if (argv.size() < 2) {
    resp_error(fp, "ERR wrong number of arguments for RGET");
    replied = true;
    continue;
  }

  const std::string& key = argv[1];

  // 1) 并行向所有节点取 GETTS（包含自己也可以，省一次本地读分支）
  struct One {
    std::string node;
    bool ok = false;
    RespGetTsReply r;
  };

  std::vector<std::future<One>> futs;
  futs.reserve(g_nodes.size());

  for (const auto& n : g_nodes) {
    futs.push_back(std::async(std::launch::async, [n, &key] {
      One o; o.node = n;
      o.ok = rpc_getts(n, key, o.r);
      return o;
    }));
  }

  std::vector<One> replies;
  replies.reserve(g_nodes.size());
  for (auto& f : futs) replies.push_back(f.get());

  // 2) 选最大 ts
  uint64_t best_ts = 0;
  bool best_has = false;
  std::string best_val;

  for (auto& it : replies) {
    if (!it.ok) continue;
    if (it.r.ts > best_ts) {
      best_ts = it.r.ts;
      best_has = it.r.has_value;
      best_val = it.r.value;
    }
  }

  // 3) 返回给客户端（跟 GET 一样）
  if (!best_has || best_ts == 0) {
    resp_nil(fp);
    replied = true;
    continue;
  } else {
    resp_bulk(fp, best_val);
    replied = true;
  }

  // 4) read repair：把落后副本修到 best_ts（异步/不阻塞客户端）
  for (auto& it : replies) {
    if (!it.ok) continue;
    if (it.r.ts < best_ts) {
      // fire and forget
      std::thread([node=it.node, key, best_val, best_ts] {
        rpc_setts_fire_and_forget(node, key, best_val, best_ts);
      }).detach();
    }
  }
}
else if (cmd == "MGETMETA") {
  size_t n = argv.size() - 1;
  if (n == 0) {
    resp_error(fp, "ERR bad MGETMETA");
    replied = true;
    continue;
  }

  resp_array_header(fp, n);

  for (size_t i = 0; i < n; ++i) {
    auto v = kv->get(argv[i + 1]);
    if (v) {
      resp_integer(fp, static_cast<long long>(v->ts));
    } else {
      resp_integer(fp, 0);   // 缺失 key → 0
    }
  }

  replied = true;
}

 else if (cmd == "RMGET") {
  if (argv.size() < 2) {
    resp_error(fp, "ERR wrong number of arguments for RMGET");
    replied = true;
    continue;
  }

  size_t nkeys = argv.size() - 1;

  // ---------- 每个节点的返回 ----------
  struct One {
    std::string node;
    bool ok = false;
    std::vector<RespGetTsReply> rs;  // 每个 key 一个
  };

  // ---------- 并行 RPC ----------
  std::vector<std::future<One>> futs;
  futs.reserve(g_nodes.size());

  for (const auto& n : g_nodes) {
    futs.push_back(std::async(std::launch::async, [&, n] {
      One o;
      o.node = n;
      o.rs.resize(nkeys);

      bool all_ok = true;
      for (size_t i = 0; i < nkeys; ++i) {
        if (!rpc_getts(n, argv[i + 1], o.rs[i])) {
          all_ok = false;
        }
      }
      o.ok = all_ok;
      return o;
    }));
  }

  std::vector<One> replies;
  replies.reserve(g_nodes.size());
  for (auto& f : futs) replies.push_back(f.get());

  // ---------- 对每个 key 选 LWW ----------
  resp_array_header(fp, nkeys);

  for (size_t ki = 0; ki < nkeys; ++ki) {
    uint64_t best_ts = 0;
    bool best_has = false;
    std::string best_val;

    for (auto& it : replies) {
      if (!it.ok) continue;
      const auto& r = it.rs[ki];
      if (r.ts > best_ts) {
        best_ts = r.ts;
        best_has = r.has_value;
        best_val = r.value;
      }
    }

    // ---------- 返回给客户端 ----------
    if (!best_has || best_ts == 0) {
      resp_nil(fp);
    } else {
      resp_bulk(fp, best_val);
    }

    // ---------- read repair（异步） ----------
    for (auto& it : replies) {
      if (!it.ok) continue;
      const auto& r = it.rs[ki];
      if (r.ts < best_ts) {
        std::string key = argv[ki + 1];
        std::thread([node=it.node, key, best_val, best_ts] {
          rpc_setts_fire_and_forget(node, key, best_val, best_ts);
        }).detach();
      }
    }
  }

  replied = true;
}
   
else if (cmd == "DEL") {
    if (argv.size() < 2) {
    resp_error(fp, "ERR wrong number of arguments for 'DEL'");
    } else if (g_role != NodeRole::Leader) {
    resp_error(fp, "MOVED " + g_leader_id);
    } else {
    kv->del(argv[1], ts);
    append_log(argv[1], "", 0, true);
    resp_integer(fp, 1);
    }
    replied = true;

} 


else if (cmd == "MSETTS") {
  if ((argv.size() - 1) % 3 != 0) {
    resp_error(fp, "ERR wrong number of arguments for MSETTS");
    replied = true;
    continue;
  }

  size_t n = (argv.size() - 1) / 3;
  size_t idx = 1;

  for (size_t i = 0; i < n; ++i) {
    const std::string& key = argv[idx++];
    const std::string& val = argv[idx++];
    uint64_t ts = std::stoull(argv[idx++]);

    kv->set(key, val, ts);  // KVStore 内部已保证 LWW
  }

  resp_simple(fp, "OK");
  replied = true;
}

else if (cmd == "SETTS") {
  // SETTS key value ts
  if (argv.size() != 4) {
    resp_error(fp, "ERR wrong args");
  } else if (g_role != NodeRole::Leader) {
    resp_error(fp, "MOVED " + g_leader_id);
  } else {
    uint64_t ts = std::stoull(argv[3]);
    kv->set(argv[1], argv[2], ts);
    append_log(argv[1], argv[2], ts, false);
    resp_simple(fp, "OK");
  }
  replied = true;
}


else if (cmd == "REPAIR.SET") {
  if (argv.size() < 4) {
    resp_error(fp, "ERR bad REPAIR.SET");
  } else {
    uint64_t ts = std::stoull(argv[3]);
    // ✅ LWW：只有 ts 更新才覆盖（你需要在 KVStore::set 做 LWW 判断，见下）
    kv->set(argv[1], argv[2], ts);
    resp_simple(fp, "OK");
  }
  replied = true;
}


    
    
        // ==================== REPLICATION ====================

    else if (cmd == "REPL.APPEND") {
      if (g_role == NodeRole::Leader) {
        resp_error(fp, "ERR leader cannot accept REPL.APPEND");
        replied = true;
      } else if (argv.size() < 2) {
        resp_simple(fp, "ERR bad REPL.APPEND");
        replied = true;
      } else {
        int n = std::stoi(argv[1]);
        size_t need = 2 + (size_t)n * 5;
        if (n <= 0 || argv.size() < need) {
          resp_simple(fp, "ERR bad REPL.APPEND");
          replied = true;
        } else {
          size_t p = 2;
          for (int i = 0; i < n; ++i) {
            LogEntry e;
            e.index = std::stoull(argv[p++]);
            e.key = argv[p++];
            e.value = argv[p++];
            e.ts = std::stoull(argv[p++]);
            e.is_delete = (argv[p++] == "1");

            uint64_t applied = g_applied_index.load();
            if (e.index <= applied) continue;

            if (e.index == applied + 1) {
              if (e.is_delete) kv->del(e.key, ts);
              else kv->set(e.key, e.value, e.ts);
              g_applied_index.store(e.index);
              replica_store_entry(e);
            } else {
              break; // gap
            }
          }

          resp_simple(fp,
            "REPL.ACK " + g_self_id + " " +
            std::to_string(g_applied_index.load()));
          replied = true;
        }
      }

    } else if (cmd == "REPL.ACK") {
      if (g_role == NodeRole::Leader && argv.size() >= 3) {
        const std::string& from = argv[1];
        uint64_t applied = std::stoull(argv[2]);
        std::lock_guard<std::mutex> lk(g_follower_mu);
        uint64_t& next = g_follower_next_index[from];
        if (next == 0 || applied + 1 > next)
          next = applied + 1;
      }
      resp_simple(fp, "OK");
      replied = true;

    } else if (cmd == "REPL.HELLO") {
      uint64_t last = leader_last_index();
      resp_simple(fp, "REPL.STATE " + g_self_id + " " + std::to_string(last));
      replied = true;

    } else if (cmd == "REPL.CATCHUP") {
      if (g_role != NodeRole::Leader) {
        resp_error(fp, "ERR not leader");
        replied = true;
      } else if (argv.size() >= 3) {
        uint64_t from_index = std::stoull(argv[1]);
        uint64_t max_n = std::stoull(argv[2]);
        if (max_n == 0) max_n = 1;
        if (max_n > 1000) max_n = 1000;

        std::vector<LogEntry> batch;
        leader_get_entries(from_index, max_n, batch);

        std::vector<std::string> flat;
        for (auto& e : batch) {
          flat.push_back(std::to_string(e.index));
          flat.push_back(e.key);
          flat.push_back(e.value);
          flat.push_back(std::to_string(e.ts));
          flat.push_back(e.is_delete ? "1" : "0");
        }
        resp_array(fp, flat);
        replied = true;
      } else {
        resp_simple(fp, "ERR bad REPL.CATCHUP");
        replied = true;
      }

    // ==================== HEARTBEAT ====================
    } else if (cmd == "HB.PING") {
  if (argv.size() >= 4) {
    const std::string& from = argv[1];
    const std::string& leader = argv[3];

    {
      std::lock_guard<std::mutex> lk(g_hb_mu);
      g_last_seen_ms[from] = now_ms();
      g_membership[from] = NodeStatus::Alive;
    }

    // ⭐ 核心：学习 leader
    if (!leader.empty() && leader != "-" &&
        g_leader_id.empty()) {

      g_leader_id = leader;
      g_role = (leader == g_self_id)
                 ? NodeRole::Leader
                 : NodeRole::Follower;

      std::cout << "[HB] learned leader=" << leader
                << " self=" << g_self_id << "\n";
    }

    resp_simple(fp, "HB.PONG " + g_self_id + " " + argv[2] + " " + g_leader_id);
  } else {
    resp_simple(fp, "ERR bad HB.PING");
  }

  replied = true;
}
else if (cmd == "HB.PONG") {
  if (argv.size() >= 4) {
    const std::string& from = argv[1];
    const std::string& leader = argv[3];

    {
      std::lock_guard<std::mutex> lk(g_hb_mu);
      g_last_seen_ms[from] = now_ms();
      g_membership[from] = NodeStatus::Alive;
    }

    if (!leader.empty() && leader != "-" &&
        g_leader_id.empty()) {

      g_leader_id = leader;
      g_role = (leader == g_self_id)
                 ? NodeRole::Leader
                 : NodeRole::Follower;

      std::cout << "[HB] learned leader from PONG=" << leader
                << " self=" << g_self_id << "\n";
    }
  }

  replied = true;
}
 else if (cmd == "COORDINATOR") {
  std::cout << "[SERVER][" << g_self_id << "] cmd=COORDINATOR\n";

  if (argv.size() >= 2) {
    election_on_coordinator(argv[1]); // 只更新状态
    resp_simple(fp, "OK");
  } else {
    resp_simple(fp, "ERR bad COORDINATOR");
  }

  replied = true;
}
else {
      resp_error(fp, "ERR unknown command");
      replied = true;
    }

    if (replied) fflush(fp);
  }

  fclose(fp);
}

// ------------------------------------------------------------

void run_server(int nthreads, int port, KVStore* kv) {
  int server_fd = socket(AF_INET, SOCK_STREAM, 0);
  if (server_fd < 0) { perror("socket"); exit(1); }

  int opt = 1;
  setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(port);

  if (bind(server_fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
    perror("bind");
    exit(1);
  }
  if (listen(server_fd, 256) < 0) {
    perror("listen");
    exit(1);
  }

  ThreadPool pool((size_t)nthreads);
  std::cout << "RESP server listening on port "
            << port << " with " << nthreads << " threads\n";

  while (true) {
    int client_fd = accept(server_fd, nullptr, nullptr);
    if (client_fd >= 0) {
      pool.submit([client_fd, kv] {
        handle_client(client_fd, kv);
      });
    }
  }
}
