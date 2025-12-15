//replication.cpp
#include "replication.h"
#include <condition_variable>
#include <mutex>
#include <vector>

std::vector<LogEntry> g_log;
std::mutex g_log_mu;
std::condition_variable g_log_cv;
static uint64_t g_next_index = 1;

void replication_reset_next_index(uint64_t next) {
  if (g_next_index < next) {
    g_next_index = next;
  }
}


void append_log(const std::string& key,
                const std::string& value,
                uint64_t ts,
                bool is_delete) {
  std::lock_guard<std::mutex> lk(g_log_mu);
  g_log.push_back(LogEntry{g_next_index++, key, value, ts, is_delete});
  g_log_cv.notify_all();
}

uint64_t leader_last_index() {
  std::lock_guard<std::mutex> lk(g_log_mu);
  return g_log.empty() ? 0 : g_log.back().index;
}

bool leader_get_entry(uint64_t index, LogEntry& out) {
  std::lock_guard<std::mutex> lk(g_log_mu);
  if (index == 0) return false;
  if (g_log.empty()) return false;
  uint64_t first = g_log.front().index;               // 通常是 1
  uint64_t last  = g_log.back().index;
  if (index < first || index > last) return false;
  out = g_log[(size_t)(index - first)];
  return true;
}
