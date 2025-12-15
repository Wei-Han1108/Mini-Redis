#pragma once
#include <string>
#include <unordered_map>
#include <mutex>
#include "node_state.h"
#include <vector>




extern std::unordered_map<std::string, int64_t> g_last_seen_ms;
extern std::unordered_map<std::string, NodeStatus> g_membership;
extern std::mutex g_hb_mu;

// 启动 heartbeat 线程
void start_heartbeat_threads(const std::vector<std::string>& nodes);
