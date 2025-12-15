#pragma once
#include <string>
#include <vector>
#include <sstream>
#include <cstdint> // Added for uint64_t
#include "replication.h"

class KVStore;

// follower 启动时调用：会在后台循环 HELLO/STATE/CATCHUP/ACK
void start_follower_catchup(KVStore* kv);
// leader 批量取 log：[from_index, from_index+max_n-1]
bool leader_get_entries(uint64_t from_index, uint64_t max_n, std::vector<LogEntry>& out);

// follower/leader 都可以用：把指定 index 的 entry 写入本地 log（用于接管成为 leader）
void replica_store_entry(const LogEntry& e);

