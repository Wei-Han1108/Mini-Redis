#include "consistent_hash.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

// ---------------- socket helpers ----------------

std::string send_resp(int port, const std::string& req) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  if (connect(fd, (sockaddr*)&addr, sizeof(addr)) != 0) {
    perror("connect");
    close(fd);
    return "";
  }

  write(fd, req.data(), req.size());

  char buf[4096];
  ssize_t n = read(fd, buf, sizeof(buf));
  close(fd);

  if (n <= 0) return "";
  return std::string(buf, n);
}

// ---------------- RESP helpers ----------------

std::string resp_cmd(const std::vector<std::string>& args) {
  std::string out = "*" + std::to_string(args.size()) + "\r\n";
  for (auto& a : args) {
    out += "$" + std::to_string(a.size()) + "\r\n";
    out += a + "\r\n";
  }
  return out;
}

// ---------------- test logic ----------------

void worker(int id,
            const std::vector<int>& ports,
            const ConsistentHashRing& ring) {
  for (int i = 0; i < 200; ++i) {
    std::string key = "key_" + std::to_string(id) + "_" + std::to_string(i);
    std::string owner = ring.pick_node(key);

    for (int p : ports) {
      std::string node = "127.0.0.1:" + std::to_string(p);
      if (node == owner) continue;

      std::string resp = send_resp(
          p,
          resp_cmd({"GET", key})
      );

      if (resp.find("-MOVED " + owner) == std::string::npos) {
        std::cerr << "[FAIL] key=" << key
                  << " sent_to=" << p
                  << " expected_owner=" << owner
                  << " resp=" << resp << "\n";
        std::exit(1);
      }
    }
  }
}

int main() {
  std::vector<int> ports = {6379, 6380, 6381};

  ConsistentHashRing ring(256);
  for (int p : ports)
    ring.add_node("127.0.0.1:" + std::to_string(p));

  const int kThreads = 8;
  std::vector<std::thread> threads;

  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back(worker, i, std::cref(ports), std::cref(ring));
  }

  for (auto& t : threads) t.join();

  std::cout << "Day5 cluster routing test PASSED\n";
  return 0;
}
