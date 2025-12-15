#include "kv.h"

#include <cassert>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// =========================
// OAHashTable (internal)
// =========================
class KVStore::OAHashTable {
public:
  using Key = std::string;
    // 仅读 ts（不返回 value）
  std::optional<uint64_t> find_ts(const Key& key) const {
  uint64_t h = hash64(key);
  uint8_t h2 = h2_from_hash(h);
  size_t start = gindex_from_hash(h);

  for (size_t step = 0; step < groups_.size(); ++step) {
    const Group& g = groups_[probe(start, step)];
    uint16_t mm = match_mask(g.meta, h2);
    while (mm) {
      int i = ctz16(mm);
      if (g.keys[i] == key) {
        return g.values[i].ts;   // ✅ 只取 ts
      }
      mm &= mm - 1;
    }
    if (empty_mask(g.meta)) return std::nullopt;
  }
  return std::nullopt;
}


  OAHashTable(size_t initial_capacity_slots = 256) {
    size_t groups = (initial_capacity_slots + (kGroupSize - 1)) / kGroupSize;
    groups = next_pow2(std::max<size_t>(groups, 8));
    init(groups);
  }

  // LWW upsert:
  // - key 不存在：插入
  // - key 存在：只有 val.ts >= old.ts 才覆盖
  // 返回 true 表示“本次写生效（插入/覆盖）”，false 表示“被旧版本拒绝”
  bool lww_upsert(const Key& key, Value val) {
    maybe_grow_for_insert();

    uint64_t h = hash64(key);
    uint8_t h2 = h2_from_hash(h);
    size_t start = gindex_from_hash(h);

    size_t first_tomb_g = npos;
    int first_tomb_i = -1;

    for (size_t step = 0; step < groups_.size(); ++step) {
      size_t gi = probe(start, step);
      Group& g = groups_[gi];

      // 1) 命中同 key
      uint16_t mm = match_mask(g.meta, h2);
      while (mm) {
        int i = ctz16(mm);
        if (g.keys[i] == key) {
          // LWW compare
          if (val.ts >= g.values[i].ts) {
            g.values[i] = std::move(val);
            return true;
          }
          return false; // 拒绝旧写
        }
        mm &= mm - 1;
      }

      // 2) 记录第一个 tomb slot（meta=kDeleted 的位置）
      if (first_tomb_i < 0) {
        uint16_t tm = tomb_mask(g.meta);
        if (tm) {
          first_tomb_g = gi;
          first_tomb_i = ctz16(tm);
        }
      }

      // 3) 找到 empty slot 就插入
      uint16_t em = empty_mask(g.meta);
      if (em) {
        int i = ctz16(em);
        if (first_tomb_i >= 0) {
          place(groups_[first_tomb_g], first_tomb_i, key, std::move(val), h2);
          --tombstones_;
        } else {
          place(g, i, key, std::move(val), h2);
        }
        ++size_;
        return true;
      }
    }

    assert(false && "lww_upsert: table unexpectedly full");
    return false;
  }

  // 仅用于读：若是 tombstone，则视为不存在
  std::optional<Value> find_visible(const Key& key) const {
    auto v = find_raw(key);
    if (!v) return std::nullopt;
    if (is_tombstone(*v)) return std::nullopt;
    return v;
  }

  // 原始查找：可能返回 tombstone（供 del 做 LWW 判断）
  std::optional<Value> find_raw(const Key& key) const {
    uint64_t h = hash64(key);
    uint8_t h2 = h2_from_hash(h);
    size_t start = gindex_from_hash(h);

    for (size_t step = 0; step < groups_.size(); ++step) {
      const Group& g = groups_[probe(start, step)];
      uint16_t mm = match_mask(g.meta, h2);
      while (mm) {
        int i = ctz16(mm);
        if (g.keys[i] == key) return g.values[i];
        mm &= mm - 1;
      }
      if (empty_mask(g.meta)) return std::nullopt;
    }
    return std::nullopt;
  }

private:
  static constexpr int kGroupSize = 16;
  static constexpr uint8_t kEmpty = 0x80;
  static constexpr uint8_t kDeleted = 0xFE;
  static constexpr size_t npos = size_t(-1);

  struct Group {
    uint8_t meta[kGroupSize];
    std::string keys[kGroupSize];
    Value values[kGroupSize];
  };

  std::vector<Group> groups_;
  size_t size_ = 0;
  size_t tombstones_ = 0;

  static bool is_tombstone(const Value& v) {
    // ⚠️ 约定：data=="" && ts>0 表示 tombstone
    return v.ts > 0 && v.data.empty();
  }

  static int ctz16(uint16_t x) { return __builtin_ctz(x); }

  static size_t next_pow2(size_t x) {
    size_t p = 1;
    while (p < x) p <<= 1;
    return p;
  }

  void init(size_t g) {
    groups_.assign(g, Group{});
    for (auto& gr : groups_)
      for (int i = 0; i < kGroupSize; ++i) gr.meta[i] = kEmpty;
  }

  static uint64_t hash64(const std::string& s) {
    return std::hash<std::string>{}(s);
  }

  static uint8_t h2_from_hash(uint64_t h) { return uint8_t(h & 0x7F); }

  size_t gindex_from_hash(uint64_t h) const {
    return (h >> 7) & (groups_.size() - 1);
  }

  size_t probe(size_t start, size_t step) const {
    return (start + step) & (groups_.size() - 1);
  }

  static uint16_t match_mask(const uint8_t* meta, uint8_t h2) {
    uint16_t m = 0;
    for (int i = 0; i < kGroupSize; ++i) m |= (meta[i] == h2) ? (1u << i) : 0;
    return m;
  }

  static uint16_t empty_mask(const uint8_t* meta) {
    uint16_t m = 0;
    for (int i = 0; i < kGroupSize; ++i) m |= (meta[i] == kEmpty) ? (1u << i) : 0;
    return m;
  }

  static uint16_t tomb_mask(const uint8_t* meta) {
    uint16_t m = 0;
    for (int i = 0; i < kGroupSize; ++i) m |= (meta[i] == kDeleted) ? (1u << i) : 0;
    return m;
  }

  void place(Group& g, int i, const Key& k, Value&& v, uint8_t h2) {
    g.keys[i] = k;
    g.values[i] = std::move(v);
    g.meta[i] = h2;
  }

  void maybe_grow_for_insert() {
    if ((size_ + tombstones_) * 4 >= groups_.size() * kGroupSize * 3) {
      rehash(groups_.size() * 2);
    }
  }

  void rehash(size_t ng) {
    auto old = std::move(groups_);
    size_ = 0;
    tombstones_ = 0;
    init(ng);

    for (auto& g : old) {
      for (int i = 0; i < kGroupSize; ++i) {
        if (g.meta[i] != kEmpty && g.meta[i] != kDeleted) {
          // 直接原样 reinsert（包含 tombstone 值也没问题）
          lww_upsert(g.keys[i], g.values[i]);
        } else if (g.meta[i] == kDeleted) {
          // 删除标记本身不搬（我们 tombstone 是 value 层实现，不依赖 meta=kDeleted）
        }
      }
    }
  }
};

// =========================
// KVStore implementation
// =========================
KVStore::KVStore() : table_(new OAHashTable()) {}
KVStore::~KVStore() { delete table_; }

bool KVStore::set(const std::string& key,
                  const std::string& value,
                  uint64_t ts) {
  std::unique_lock lk(mu_);

  auto old = table_->find_ts(key);
  if (old && old > ts) {
    // 忽略旧写
    return false;
  }

  table_->lww_upsert(key, Value{value, ts});
  return true;
}


std::optional<Value> KVStore::get(const std::string& key) const {
  std::shared_lock lk(mu_);
  return table_->find_visible(key);
}

// LWW delete: 写 tombstone，不物理 erase
bool KVStore::del(const std::string& key, uint64_t ts) {
  std::unique_lock lk(mu_);

  // 如果当前已有更大的版本，拒绝旧删除
  auto cur = table_->find_raw(key);
  if (cur && ts < cur->ts) return false;

  // 写入 tombstone（data="" && ts>0）
  return table_->lww_upsert(key, Value{"", ts});
}

void KVStore::batch_get(const std::string* keys,
                        std::optional<Value>* out,
                        size_t n) const {
  std::shared_lock lk(mu_);
  for (size_t i = 0; i < n; ++i) {
    out[i] = table_->find_visible(keys[i]);
  }
}

std::optional<Meta> KVStore::get_meta(const std::string& key) const {
  std::shared_lock lk(mu_);
  auto ts = table_->find_ts(key);
  if (!ts) return std::nullopt;
  return Meta{*ts};
}

void KVStore::batch_get_meta(const std::string* keys,
                             Meta* out,
                             uint8_t* present,
                             size_t n) const {
  std::shared_lock lk(mu_);
  for (size_t i = 0; i < n; ++i) {
    auto ts = table_->find_ts(keys[i]);
    if (ts) {
      out[i].ts = *ts;
      present[i] = 1;
    } else {
      out[i].ts = 0;
      present[i] = 0;
    }
  }
}
