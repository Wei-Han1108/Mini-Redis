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

static constexpr int PORT = 6379;
static constexpr int NCLIENT = 50;
static constexpr int NOPS = 50;

// -------- RESP helpers (client side) --------

std::string resp_array(const std::vector<std::string>& args) {
  std::string out = "*" + std::to_string(args.size()) + "\r\n";
  for (auto& a : args) {
    out += "$" + std::to_string(a.size()) + "\r\n";
    out += a + "\r\n";
  }
  return out;
}

std::string read_all(int fd) {
  char buf[4096];
  std::string out;
  ssize_t n = read(fd, buf, sizeof(buf));
  if (n > 0) out.assign(buf, n);
  return out;
}

// -------- client worker --------

void client_worker(int id) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(PORT);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  int rc = connect(fd, (sockaddr*)&addr, sizeof(addr));
  assert(rc == 0);

  for (int i = 0; i < NOPS; ++i) {
    std::string key = "k" + std::to_string(id) + "_" + std::to_string(i);
    std::string val = "v" + std::to_string(id) + "_" + std::to_string(i);

    // ----- SET -----
    {
      std::string cmd = resp_array({"SET", key, val});
      write(fd, cmd.data(), cmd.size());
      std::string resp = read_all(fd);
      if (resp.find("+OK") == std::string::npos) {
        std::cerr << "[SET failed] resp=" << resp << "\n";
        assert(false);
      }
    }

    // ----- GET -----
    {
      std::string cmd = resp_array({"GET", key});
      write(fd, cmd.data(), cmd.size());
      std::string resp = read_all(fd);

      // Expect: $len\r\nvalue\r\n
      if (resp.find("$") != 0 || resp.find(val) == std::string::npos) {
        std::cerr << "[GET failed] key=" << key
                  << " expected=" << val
                  << " resp=" << resp << "\n";
        assert(false);
      }
    }
  }

  // ----- DEL (multi-key test) -----
  {
    std::vector<std::string> args = {"DEL"};
    for (int i = 0; i < 5; ++i)
      args.push_back("k" + std::to_string(id) + "_" + std::to_string(i));

    std::string cmd = resp_array(args);
    write(fd, cmd.data(), cmd.size());
    std::string resp = read_all(fd);

    if (resp.find(":") != 0) {
      std::cerr << "[DEL failed] resp=" << resp << "\n";
      assert(false);
    }
  }

  // ----- QUIT -----
  {
    std::string cmd = resp_array({"QUIT"});
    write(fd, cmd.data(), cmd.size());
    std::string resp = read_all(fd);
    if (resp.find("+OK") == std::string::npos) {
      std::cerr << "[QUIT failed] resp=" << resp << "\n";
      assert(false);
    }
  }

  close(fd);
}

// -------- main --------

int main() {
  std::cout << "Starting RESP concurrency test...\n";

  std::vector<std::thread> threads;
  threads.reserve(NCLIENT);

  for (int i = 0; i < NCLIENT; ++i) {
    threads.emplace_back(client_worker, i);
  }

  for (auto& t : threads) t.join();

  std::cout << "RESP concurrency test PASSED\n";
  return 0;
}
