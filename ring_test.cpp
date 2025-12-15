#include "consistent_hash.h"
#include <iostream>
#include <unordered_map>
#include <vector>

int main() {
  ConsistentHashRing ring(256); // vnodes
  std::vector<std::string> nodes = {
    "n1:6379", "n2:6379", "n3:6379"
  };

  for (auto& n : nodes) ring.add_node(n);

  const int K = 200000;
  std::unordered_map<std::string, std::string> before;
  before.reserve(K);

  for (int i = 0; i < K; ++i) {
    std::string key = "key_" + std::to_string(i);
    before[key] = ring.pick_node(key);
  }

  // add node
  ring.add_node("n4:6379");

  int moved_add = 0;
  for (int i = 0; i < K; ++i) {
    std::string key = "key_" + std::to_string(i);
    auto after = ring.pick_node(key);
    if (after != before[key]) ++moved_add;
  }

  std::cout << "Add node moved ratio = "
            << (double)moved_add / K << "\n";

    // 在 remove 之前，重新记录一次
    std::unordered_map<std::string, std::string> before_remove;
    for (int i = 0; i < K; ++i) {
    std::string key = "key_" + std::to_string(i);
    before_remove[key] = ring.pick_node(key);
    }

    ring.remove_node("n2:6379");

    int moved = 0;
    for (int i = 0; i < K; ++i) {
    std::string key = "key_" + std::to_string(i);
    if (ring.pick_node(key) != before_remove[key])
        ++moved;
    }

    std::cout << "Remove-only moved ratio = "
            << double(moved) / K << "\n";

  return 0;
}
