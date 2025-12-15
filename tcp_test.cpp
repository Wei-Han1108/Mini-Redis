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

void client_worker(int id) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(PORT);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  int rc = connect(fd, (sockaddr*)&addr, sizeof(addr));
  assert(rc == 0);
  std::cout << "[Client " << id << "] 连接服务端成功" << std::endl;

  char buf[4096];
  memset(buf, 0, sizeof(buf)); // 清空缓冲区

  // read WELCOME
  ssize_t n = read(fd, buf, sizeof(buf));
  assert(n > 0);
  std::string welcome_resp(buf, n);
  std::cout << "[Client " << id << "] 读出欢迎语: " << welcome_resp;

  for (int i = 0; i < NOPS; ++i) {
    std::string key = "k" + std::to_string(id) + "_" + std::to_string(i);
    std::string val = "v" + std::to_string(id) + "_" + std::to_string(i);

    // SET 操作
    std::string set_cmd = "SET " + key + " " + val + "\n";
    write(fd, set_cmd.c_str(), set_cmd.size());
    std::cout << "[Client " << id << "] 写入 SET 指令: " << set_cmd;

    memset(buf, 0, sizeof(buf));
    n = read(fd, buf, sizeof(buf));
    assert(n > 0);
    std::string set_resp(buf, n);
    std::cout << "[Client " << id << "] 读出 SET 响应: " << set_resp;
    assert(set_resp.find("OK") != std::string::npos);

    // GET 操作
    std::string get_cmd = "GET " + key + "\n";
    write(fd, get_cmd.c_str(), get_cmd.size());
    std::cout << "[Client " << id << "] 写入 GET 指令: " << get_cmd;

    memset(buf, 0, sizeof(buf));
    n = read(fd, buf, sizeof(buf));
    assert(n > 0);
    std::string get_resp(buf, n);
    std::cout << "[Client " << id << "] 读出 GET 响应: " << get_resp;

    std::string expected = "VALUE " + val;
    if (get_resp.find(expected) == std::string::npos) {
      std::cerr << "[Client " << id << "] 响应不匹配! 期望: " << expected 
                << " 实际: " << get_resp << "\n";
      assert(false);
    }
  }

  // QUIT 操作
  std::string quit_cmd = "QUIT\n";
  write(fd, quit_cmd.c_str(), quit_cmd.size());
  std::cout << "[Client " << id << "] 写入 QUIT 指令: " << quit_cmd;

  close(fd);
  std::cout << "[Client " << id << "] 关闭连接" << std::endl;
}

int main() {
  std::cout << "Starting TCP concurrency test...\n";
  std::cout << "客户端数量: " << NCLIENT << ", 每个客户端操作次数: " << NOPS << "\n\n";

  std::vector<std::thread> threads;
  threads.reserve(NCLIENT);

  for (int i = 0; i < NCLIENT; ++i) {
    threads.emplace_back(client_worker, i);
  }

  for (auto& t : threads) t.join();

  std::cout << "\nTCP concurrency test PASSED" << std::endl;
  return 0;
}