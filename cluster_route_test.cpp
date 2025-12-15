#include "consistent_hash.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

static std::string send_cmd(int port, const std::string& req) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  assert(connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0);
  write(fd, req.data(), req.size());

  char buf[4096];
  ssize_t n = read(fd, buf, sizeof(buf));
  close(fd);

  return std::string(buf, n);
}

static std::string resp_array(const std::vector<std::string>& args) {
  std::string out = "*" + std::to_string(args.size()) + "\r\n";
  for (auto& a : args) {
    out += "$" + std::to_string(a.size()) + "\r\n";
    out += a + "\r\n";
  }
  return out;
}

int main() {
  ConsistentHashRing ring(256);
  std::vector<int> ports = {6379, 6380, 6381};

  for (int p : ports)
    ring.add_node("127.0.0.1:" + std::to_string(p));

  for (int i = 0; i < 200; ++i) {
    std::string key = "key_" + std::to_string(i);
    std::string owner = ring.pick_node(key);

    for (int p : ports) {
      std::string node = "127.0.0.1:" + std::to_string(p);
      if (node == owner) continue;

      std::string resp = send_cmd(
        p,
        resp_array({"GET", key})
      );

      if (resp.find("-MOVED " + owner) == std::string::npos) {
        std::cerr << "Routing error for key=" << key
                  << " at port=" << p
                  << " resp=" << resp << "\n";
        return 1;
      }
    }
  }

  std::cout << "Cluster routing test PASSED\n";
  return 0;
}
