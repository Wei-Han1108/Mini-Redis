// node_state.h
#pragma once
#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>

enum class NodeRole {
  Leader,
  Follower
};

enum class NodeStatus {
  Alive,
  Dead
};

extern std::string g_self_id;
extern std::string g_leader_id;
extern std::atomic<NodeRole> g_role;
extern std::vector<std::string> g_nodes;

// Part 2
extern std::atomic<uint64_t> g_applied_index;

