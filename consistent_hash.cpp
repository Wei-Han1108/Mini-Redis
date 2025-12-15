#include "consistent_hash.h"
#include <stdexcept>

ConsistentHashRing::ConsistentHashRing(uint32_t vnodes_per_node)
  : vnodes_per_node_(vnodes_per_node) {}

uint64_t ConsistentHashRing::hash64(const std::string& s) {
  return std::hash<std::string>{}(s);
}

uint64_t ConsistentHashRing::vnode_token(const std::string& node_id, uint32_t vnode_idx) const {
  // stable token string: node#idx
  return hash64(node_id + "#" + std::to_string(vnode_idx));
}

bool ConsistentHashRing::has_node(const std::string& node_id) const {
  return nodes_.find(node_id) != nodes_.end();
}

void ConsistentHashRing::add_node(const std::string& node_id, uint32_t weight) {
  if (has_node(node_id)) return;

  uint32_t total = vnodes_per_node_ * (weight == 0 ? 1 : weight);
  std::vector<uint64_t> tokens;
  tokens.reserve(total);

  for (uint32_t i = 0; i < total; ++i) {
    uint64_t t = vnode_token(node_id, i);

    // Extremely unlikely collision; if happens, linear probe on token.
    while (ring_.find(t) != ring_.end()) ++t;

    ring_[t] = node_id;
    tokens.push_back(t);
  }

  nodes_[node_id] = std::move(tokens);
}

void ConsistentHashRing::remove_node(const std::string& node_id) {
  auto it = nodes_.find(node_id);
  if (it == nodes_.end()) return;

  for (uint64_t t : it->second) {
    auto r = ring_.find(t);
    if (r != ring_.end() && r->second == node_id) {
      ring_.erase(r);
    }
  }

  nodes_.erase(it);
}

std::string ConsistentHashRing::pick_node(const std::string& key) const {
  if (ring_.empty()) throw std::runtime_error("ring is empty");

  uint64_t h = hash64(key);
  auto it = ring_.lower_bound(h);
  if (it == ring_.end()) it = ring_.begin();
  return it->second;
}
