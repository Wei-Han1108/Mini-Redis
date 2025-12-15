// resp.cpp
#include <fcntl.h>
#include <poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cerrno>

#include "resp.h"

// -------- RESP helpers --------
void resp_array_header(FILE* fp, size_t n) {
  fprintf(fp, "*%zu\r\n", n);
}
bool read_resp_array(FILE* fp, std::vector<std::string>& out) {
  out.clear();

  std::string line;
  if (!read_line_crlf(fp, line)) return false;

  // NIL: "$-1"
  if (!line.empty() && line[0] == '$' && line == "$-1") {
    return true; // empty out
  }

  // 必须是 array
  if (line.empty() || line[0] != '*') return false;

  int n = std::stoi(line.substr(1));
  for (int i = 0; i < n; ++i) {
    // 读 $len
    if (!read_line_crlf(fp, line)) return false;
    if (line.empty() || line[0] != '$') return false;

    int len = std::stoi(line.substr(1));
    if (len < 0) {
      out.emplace_back(); // nil element
      continue;
    }

    // 读内容
    std::string s;
    if (!read_exact(fp, s, len)) return false;
    out.push_back(std::move(s));

    // 吃掉 \r\n
    if (!read_line_crlf(fp, line)) return false;
  }
  return true;
}


void resp_array(FILE* fp, const std::vector<std::string>& arr) {
  fprintf(fp, "*%zu\r\n", arr.size());
  for (const auto& s : arr) {
    fprintf(fp, "$%zu\r\n", s.size());
    fwrite(s.data(), 1, s.size(), fp);
    fprintf(fp, "\r\n");
  }
  fflush(fp);
}

void resp_simple(FILE* fp, const std::string& s) {
  // +OK\r\n, +PONG\r\n
  fputc('+', fp);
  fputs(s.c_str(), fp);
  fputs("\r\n", fp);
}

void resp_error(FILE* fp, const std::string& msg) {
  // -ERR ...\r\n
  fputc('-', fp);
  fputs(msg.c_str(), fp);
  fputs("\r\n", fp);
}

void resp_integer(FILE* fp, long long x) {
  // :1\r\n
  fputc(':', fp);
  fprintf(fp, "%lld\r\n", x);
}

void resp_bulk(FILE* fp, const std::string& s) {
  // $len\r\n...\r\n
  fprintf(fp, "$%zu\r\n", s.size());
  fwrite(s.data(), 1, s.size(), fp);
  fputs("\r\n", fp);
}

void resp_nil(FILE* fp) {
  // $-1\r\n
  fputs("$-1\r\n", fp);
}


bool read_line_crlf(FILE* fp, std::string& out) {
  out.clear();
  char buf[4096];
  if (!fgets(buf, sizeof(buf), fp)) return false;
  out = buf;
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  return true;
}

 bool read_exact(FILE* fp, std::string& out, size_t n) {
  out.resize(n);
  size_t got = 0;
  while (got < n) {
    size_t r = fread(&out[got], 1, n - got, fp);
    if (r == 0) return false;
    got += r;
  }
  return true;
}
bool read_exact(FILE* fp, void* buf, size_t n) {
  size_t got = 0;
  char* p = static_cast<char*>(buf);

  while (got < n) {
    size_t r = fread(p + got, 1, n - got, fp);
    if (r == 0) return false;
    got += r;
  }
  return true;
}

// Parse one RESP Array command: *N\r\n $len\r\narg\r\n ...
// Returns false on EOF or parse failure.
 bool parse_resp_command(FILE* fp, std::vector<std::string>& argv) {
  argv.clear();

  int c = fgetc(fp);
  if (c == EOF) return false;

  if (c != '*') {
    // Not RESP array; consume rest of line (best-effort) and fail.
    std::string dummy;
    read_line_crlf(fp, dummy);
    return false;
  }

  std::string line;
  if (!read_line_crlf(fp, line)) return false;

  int n = 0;
  try {
    n = std::stoi(line);
  } catch (...) {
    return false;
  }
  if (n <= 0 || n > 1024) return false;

  argv.reserve(n);

  for (int i = 0; i < n; ++i) {
    int t = fgetc(fp);
    if (t == EOF) return false;

    if (t != '$') return false;

    if (!read_line_crlf(fp, line)) return false;

    int len = 0;
    try {
      len = std::stoi(line);
    } catch (...) {
      return false;
    }

    if (len < 0) {
      // Null bulk string
      argv.emplace_back();
      continue;
    }

    std::string bulk;
    if (!read_exact(fp, bulk, static_cast<size_t>(len))) return false;

    // Consume trailing \r\n after bulk
    int r1 = fgetc(fp);
    int r2 = fgetc(fp);
    if (r1 != '\r' || r2 != '\n') return false;

    argv.emplace_back(std::move(bulk));
  }

  return true;
}

static bool parse_addr(const std::string& addr,
                       std::string& host,
                       int& port) {
  auto pos = addr.find(':');
  if (pos == std::string::npos) return false;
  host = addr.substr(0, pos);
  port = std::stoi(addr.substr(pos + 1));
  return true;
}

void send_cmd(FILE* fp, const std::vector<std::string>& args) {
  if (!fp) return;

  // 1) Array header
  std::fprintf(fp, "*%zu\r\n", args.size());

  // 2) Each bulk string
  for (const auto& arg : args) {
    std::fprintf(fp, "$%zu\r\n", arg.size());
    if (!arg.empty()) {
      std::fwrite(arg.data(), 1, arg.size(), fp);
    }
    std::fwrite("\r\n", 1, 2, fp);
  }

  std::fflush(fp);
}

bool connect_to(const std::string& addr, FILE** out) {
  *out = nullptr;

  std::string host;
  int port;
  if (!parse_addr(addr, host, port)) return false;

  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;

  // ---- 非阻塞 ----
  int flags = fcntl(fd, F_GETFL, 0);
  fcntl(fd, F_SETFL, flags | O_NONBLOCK);

  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(port);
  if (inet_pton(AF_INET, host.c_str(), &sa.sin_addr) != 1) {
    close(fd);
    return false;
  }

  int ret = connect(fd, (sockaddr*)&sa, sizeof(sa));
  if (ret < 0 && errno != EINPROGRESS) {
    close(fd);
    return false;
  }

  // ---- poll 等待 connect 完成 ----
  pollfd pfd{};
  pfd.fd = fd;
  pfd.events = POLLOUT;

  constexpr int CONNECT_TIMEOUT_MS = 200;
  ret = poll(&pfd, 1, CONNECT_TIMEOUT_MS);
  if (ret <= 0) {
    close(fd);
    return false;   // 超时或错误
  }

  // ---- 检查 connect 结果 ----
  int so_error = 0;
  socklen_t len = sizeof(so_error);
  getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len);
  if (so_error != 0) {
    close(fd);
    return false;
  }

  // ---- 恢复阻塞（可选，但推荐）----
  fcntl(fd, F_SETFL, flags);

  // ---- 设置读写超时 ----
  timeval tv{};
  tv.tv_sec = 0;
  tv.tv_usec = 200 * 1000; // 200ms
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  FILE* fp = fdopen(fd, "r+");
  if (!fp) {
    close(fd);
    return false;
  }

  *out = fp;
  return true;
}


