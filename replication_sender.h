// replication_sender.h
#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <cstdint>

// leader-only
void start_replication_threads(const std::vector<std::string>& nodes);

extern std::unordered_map<std::string, uint64_t> g_follower_next_index;
extern std::mutex g_follower_mu;
