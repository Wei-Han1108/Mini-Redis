// node_state.cpp
#include "node_state.h"

std::string g_self_id;
std::string g_leader_id;
std::atomic<NodeRole> g_role{NodeRole::Follower};
std::vector<std::string> g_nodes;


std::atomic<uint64_t> g_applied_index{0};
