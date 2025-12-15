#pragma once

#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <string>

/// LWW 的最小版本化数据单元
struct Value {
  std::string data;
  uint64_t ts = 0;
};

struct Meta {
  uint64_t ts = 0;
};


class KVStore {
public:
  KVStore();
  ~KVStore();

  // LWW SET：只有 ts 更新才生效
  // 返回 true 表示写入成功（覆盖或新建）
  bool set(const std::string& key,
           const std::string& value,
           uint64_t ts);

  // GET：返回 (value, ts)
  std::optional<Value> get(const std::string& key) const;

  // LWW DEL：必须带 ts（⚠️ 这是关键）
  bool del(const std::string& key, uint64_t ts);

  // 批量 GET（为 Stage 1 / SIMD 做准备）
  // keys: 输入 key 数组
  // out : 输出 Value（按顺序一一对应）
  // n   : 数量
  void batch_get(const std::string* keys,
                 std::optional<Value>* out,
                 size_t n) const;
  // 🔑 只读元数据（不返回 value）
  std::optional<Meta> get_meta(const std::string& key) const;

  // 🔑 批量版（为 SIMD 做准备）
  void batch_get_meta(const std::string* keys,
                      Meta* out,        // ts-only
                      uint8_t* present,    // 是否存在
                      size_t n) const;


private:
  mutable std::shared_mutex mu_;

  class OAHashTable;   // open addressing hash table
  OAHashTable* table_ = nullptr;
};
