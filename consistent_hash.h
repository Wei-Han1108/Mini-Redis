#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

struct NodeInfo {
  std::string id;      // e.g. "127.0.0.1:6379"
  uint32_t    weight;  // optional, default 1
};

class ConsistentHashRing {
public:
  explicit ConsistentHashRing(uint32_t vnodes_per_node = 128);

  // Add/remove physical node
  void add_node(const std::string& node_id, uint32_t weight = 1);
  void remove_node(const std::string& node_id);

  // Pick node for a key
  std::string pick_node(const std::string& key) const;

  // Helpers
  bool has_node(const std::string& node_id) const;
  size_t vnode_count() const { return ring_.size(); }
  size_t node_count() const { return nodes_.size(); }

private:
  uint32_t vnodes_per_node_;

  // ring token -> node_id
  std::map<uint64_t, std::string> ring_;

  // node_id -> list of tokens (for removal)
  std::unordered_map<std::string, std::vector<uint64_t>> nodes_;

  static uint64_t hash64(const std::string& s);
  uint64_t vnode_token(const std::string& node_id, uint32_t vnode_idx) const;
};
