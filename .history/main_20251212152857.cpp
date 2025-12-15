#include <folly/container/F14Map.h>
#include <folly/SharedMutex.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

// -----------------------------
// Day 1: In-memory KV store (thread-safe)
//   - F14ValueMap
//   - SharedMutex (RW lock): shared for GET, unique for SET/DEL
// -----------------------------

struct Value {
  std::string data;
  uint64_t timestamp; // logical/physical timestamp for future LWW
};

static inline uint64_t now_ns() {
  using namespace std::chrono;
  return (uint64_t)duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

class KVStore {
public:
  // Set key -> value, returns true always for now
  bool set(const std::string& key, std::string value, uint64_t ts = 0) {
    if (ts == 0) ts = now_ns();
    folly::SharedMutex::WriteHolder g(mutex_);
    store_[key] = Value{std::move(value), ts};
    return true;
  }

  // Get key -> Value if exists
  std::optional<Value> get(const std::string& key) const {
    folly::SharedMutex::ReadHolder g(mutex_);
    auto it = store_.find(key);
    if (it == store_.end()) return std::nullopt;
    return it->second;
  }

  // Delete key, returns true if removed
  bool del(const std::string& key) {
    folly::SharedMutex::WriteHolder g(mutex_);
    return store_.erase(key) > 0;
  }

  size_t size() const {
    folly::SharedMutex::ReadHolder g(mutex_);
    return store_.size();
  }

private:
  // Folly's high-performance open-addressing hash map
  folly::F14ValueMap<std::string, Value> store_;
  mutable folly::SharedMutex mutex_;
};

// -----------------------------
// Simple multithread stress test
// -----------------------------

struct Stats {
  std::atomic<uint64_t> sets{0};
  std::atomic<uint64_t> gets{0};
  std::atomic<uint64_t> dels{0};
  std::atomic<uint64_t> hits{0};
  std::atomic<uint64_t> misses{0};
};

static std::string make_key(uint64_t x) {
  return "k" + std::to_string(x);
}

int main(int argc, char** argv) {
  // Tunables for quick testing
  int num_threads = 8;
  int ops_per_thread = 200000;
  uint64_t key_space = 50000; // more contention if smaller

  if (argc >= 2) num_threads = std::max(1, std::stoi(argv[1]));
  if (argc >= 3) ops_per_thread = std::max(1, std::stoi(argv[2]));
  if (argc >= 4) key_space = std::max<uint64_t>(1, std::stoull(argv[3]));

  std::cout << "Day1 KVStore (F14 + SharedMutex)\n"
            << "threads=" << num_threads
            << " ops/thread=" << ops_per_thread
            << " key_space=" << key_space << "\n";

  KVStore kv;
  Stats stats;

  auto worker = [&](int tid) {
    // Per-thread RNG
    std::mt19937_64 rng((uint64_t)tid * 0x9e3779b97f4a7c15ULL ^ now_ns());
    std::uniform_int_distribution<int> opdist(0, 99);
    std::uniform_int_distribution<uint64_t> keydist(0, key_space - 1);

    for (int i = 0; i < ops_per_thread; i++) {
      int op = opdist(rng);
      uint64_t k = keydist(rng);
      std::string key = make_key(k);

      // 50% GET, 40% SET, 10% DEL (feel free to change)
      if (op < 50) {
        auto v = kv.get(key);
        stats.gets.fetch_add(1, std::memory_order_relaxed);
        if (v.has_value()) stats.hits.fetch_add(1, std::memory_order_relaxed);
        else stats.misses.fetch_add(1, std::memory_order_relaxed);
      } else if (op < 90) {
        std::string value = "v" + std::to_string(tid) + "_" + std::to_string(i);
        kv.set(key, std::move(value));
        stats.sets.fetch_add(1, std::memory_order_relaxed);
      } else {
        kv.del(key);
        stats.dels.fetch_add(1, std::memory_order_relaxed);
      }
    }
  };

  auto t0 = std::chrono::steady_clock::now();
  std::vector<std::thread> threads;
  threads.reserve(num_threads);
  for (int t = 0; t < num_threads; t++) threads.emplace_back(worker, t);
  for (auto& th : threads) th.join();
  auto t1 = std::chrono::steady_clock::now();

  double sec = std::chrono::duration<double>(t1 - t0).count();
  uint64_t total_ops = stats.gets + stats.sets + stats.dels;
  double ops_per_sec = (sec > 0) ? (double)total_ops / sec : 0.0;

  std::cout << "\n--- Results ---\n";
  std::cout << "time_sec=" << sec << "\n";
  std::cout << "total_ops=" << total_ops << " ops/s=" << (uint64_t)ops_per_sec << "\n";
  std::cout << "SET=" << stats.sets.load() << " GET=" << stats.gets.load()
            << " DEL=" << stats.dels.load() << "\n";
  std::cout << "GET hits=" << stats.hits.load() << " misses=" << stats.misses.load() << "\n";
  std::cout << "final_size=" << kv.size() << "\n";

  // Quick correctness sanity checks (not exhaustive)
  kv.set("hello", "world", /*ts*/ 123);
  auto v = kv.get("hello");
  if (!v || v->data != "world" || v->timestamp != 123) {
    std::cerr << "Sanity check failed!\n";
    return 1;
  }
  kv.del("hello",t);
  if (kv.get("hello").has_value()) {
    std::cerr << "Sanity check failed: delete didn't work!\n";
    return 1;
  }

  std::cout << "Sanity checks OK.\n";
  return 0;
}
