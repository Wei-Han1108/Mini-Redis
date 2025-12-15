// replication.h
#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

struct LogEntry {
  uint64_t index;
  std::string key;
  std::string value;
  uint64_t ts;
  bool is_delete;
};


// Part 2 用到：leader 读取 log
uint64_t leader_last_index();
bool leader_get_entry(uint64_t index, LogEntry& out); // index 从 1 开始

// // leader-only
extern std::vector<LogEntry> g_log;
extern std::mutex g_log_mu;
// extern std::condition_variable g_log_cv;

// API
void append_log(const std::string& key,
                const std::string& value,
                uint64_t ts,
                bool is_delete);

void replication_reset_next_index(uint64_t next) ;