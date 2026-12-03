// SPDX-License-Identifier: MPL-2.0
// For tests/test_tls.py: nbt::app::TlsClient over TCP to a server on
// 127.0.0.1:<port> (Python's ssl, that is OpenSSL). Sends each argument after
// the port as a line, prints each line the server sends back, prints the
// suite first. Usage: tls-peer PORT CERT KEY LINE...  (CERT and KEY "-": none)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>

#include "nbt/app/tls.hpp"

namespace {

std::string slurp(const char* path) {
  std::string text;
  FILE* f = fopen(path, "rb");
  if (!f) return text;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
  fclose(f);
  return text;
}

bool flush(int fd, nbt::app::TlsClient& tls) {
  uint8_t buf[8192];
  size_t n;
  while ((n = tls.take(buf, sizeof(buf))) > 0) {
    size_t at = 0;
    while (at < n) {
      const ssize_t w = send(fd, buf + at, n - at, 0);
      if (w <= 0) return false;
      at += static_cast<size_t>(w);
    }
  }
  return true;
}

bool pump(int fd, nbt::app::TlsClient& tls) {
  uint8_t buf[4096];
  const ssize_t n = recv(fd, buf, sizeof(buf), 0);
  if (n <= 0) return false;
  return tls.feed(buf, static_cast<size_t>(n));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(atoi(argv[1])));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 3;
  const bool with_cert = strcmp(argv[2], "-") != 0;
  const std::string cert = with_cert ? slurp(argv[2]) : "", key = with_cert ? slurp(argv[3]) : "";
  nbt::app::TlsClient tls;
  if (!tls.start(with_cert ? cert.c_str() : NULL, with_cert ? key.c_str() : NULL)) {
    fprintf(stderr, "start: %s\n", tls.error());
    return 4;
  }
  while (!tls.connected()) {
    if (!flush(fd, tls) || !pump(fd, tls)) {
      fprintf(stderr, "handshake: %s\n", tls.error());
      return 5;
    }
  }
  flush(fd, tls);
  printf("%s\n", tls.cipher());
  for (int i = 4; i < argc; ++i) {
    std::string line = std::string(argv[i]) + "\n";
    if (!tls.write(reinterpret_cast<const uint8_t*>(line.data()), line.size()) || !flush(fd, tls)) return 6;
    std::string got;
    while (got.find('\n') == std::string::npos) {
      char buf[512];
      const size_t n = tls.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
      if (n) {
        got.append(buf, n);
        continue;
      }
      if (!pump(fd, tls)) {
        fprintf(stderr, "read: %s\n", tls.error());
        return 7;
      }
    }
    fputs(got.c_str(), stdout);
  }
  fflush(stdout);
  close(fd);
  return 0;
}
