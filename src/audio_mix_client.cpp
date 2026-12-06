// SPDX-License-Identifier: MPL-2.0
// The mixer's clients (nbt/app/audio_mix.hpp): an application's connection,
// its voice prompts, and the state file both sides read. Modules and guests
// play through the runner, so this file is not in their SDK (module/module.mk).
#include "nbt/app/audio_mix.hpp"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <new>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "audio_mix_internal.hpp"
#include "nbt/app/audio_pcm.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/log.hpp"

namespace nbt {
namespace app {
namespace mixwire {

bool parse_address(const char* text, struct sockaddr_in* out) {
  char host[32];
  unsigned port = 0;
  const char* colon = text ? strrchr(text, ':') : NULL;
  if (!colon || colon == text || static_cast<size_t>(colon - text) >= sizeof(host)) return false;
  memcpy(host, text, static_cast<size_t>(colon - text));
  host[colon - text] = 0;
  char* end = NULL;
  port = static_cast<unsigned>(strtoul(colon + 1, &end, 10));
  memset(out, 0, sizeof(*out));
  out->sin_family = AF_INET;
  out->sin_port = htons(static_cast<uint16_t>(port));
  return end && !*end && port > 0 && port < 65536 && inet_aton(host, &out->sin_addr);
}

bool send_all(int fd, const void* data, size_t size) {
  const char* p = static_cast<const char*>(data);
  while (size) {
    const ssize_t n = send(fd, p, size, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    p += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

}  // namespace mixwire

namespace {

using namespace mixwire;

const MixLevel kLevels[kMixLevels] = {{2, 3}, {3, 4}, {6, 8}, {10, 16}};

// One connection, greeted in `version`: the socket, or -1.
// `retry_v1` is true only when the peer explicitly closed or rejected the v2
// greeting (an older mixer), never on connect failure or timeout.
int connect_version(const struct sockaddr_in& where, int version, int* rate, bool* retry_v1) {
  *retry_v1 = false;
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  const int buffer = kSocketBuffer, on = 1;  // little latency between the application and the mix
  if (fd < 0) return -1;
  (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer));
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
  const int saved_flags = fcntl(fd, F_GETFL);
  if (saved_flags < 0 || fcntl(fd, F_SETFL, saved_flags | O_NONBLOCK) != 0) {
    close(fd);
    return -1;
  }
  const uint64_t deadline = monotonic_ms() + kMixGreetTimeoutMs;
  if (connect(fd, reinterpret_cast<const struct sockaddr*>(&where), sizeof(where)) != 0) {
    if (errno != EINPROGRESS) {
      close(fd);
      return -1;
    }
    for (;;) {
      const uint64_t now = monotonic_ms();
      if (now >= deadline) {
        close(fd);
        return -1;
      }
      struct pollfd p = {fd, POLLOUT, 0};
      const int ready = poll(&p, 1, static_cast<int>(deadline - now));
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0) {
        close(fd);
        return -1;
      }
      break;
    }
    int err = 0;
    socklen_t err_len = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
      close(fd);
      return -1;
    }
  }
  (void)fcntl(fd, F_SETFL, saved_flags);
  char reply[32];
  size_t have = 0;
  const char* hello = version == 2 ? kHello2 : kHello1;
  if (!send_all(fd, hello, sizeof(kHello1) - 1)) {
    close(fd);
    return -1;
  }
  while (have < sizeof(reply) - 1 && (!have || reply[have - 1] != '\n')) {
    const uint64_t now = monotonic_ms();
    if (now >= deadline) {
      close(fd);
      return -1;
    }
    struct pollfd p = {fd, POLLIN, 0};
    const int ready = poll(&p, 1, static_cast<int>(deadline - now));
    if (ready < 0 && errno == EINTR) continue;
    if (ready <= 0) {
      close(fd);
      return -1;
    }
    const ssize_t n = recv(fd, reply + have, 1, 0);
    if (n == 0) {
      *retry_v1 = true;
      break;
    }
    if (n < 0) {
      if (errno == EINTR) continue;
      if (errno == ECONNRESET) *retry_v1 = true;
      break;
    }
    have += static_cast<size_t>(n);
  }
  reply[have] = 0;
  int agreed = 0, value = 0;
  if (have && reply[have - 1] == '\n') {
    if (sscanf(reply, "NBTMIX%d %d\n", &agreed, &value) == 2 && agreed == version &&
        value >= 8000 && value <= 48000) {
      *rate = value;
      return fd;
    }
    *retry_v1 = true;
  }
  close(fd);
  return -1;
}

}  // namespace


// Version 2 first when asked; a mixer of an older SDK closes on its greeting,
// and version 1 follows. Timeouts and connection failures fail fast.
int mix_connect(const char* address, int* rate, bool* pull) {
  struct sockaddr_in where;
  if (!parse_address(address, &where) || !rate || !pull) return -1;
  if (*pull) {
    bool retry_v1 = false;
    const int fd = connect_version(where, 2, rate, &retry_v1);
    if (fd >= 0) return fd;
    if (!retry_v1) return -1;
    *pull = false;
  }
  bool unused = false;
  return connect_version(where, 1, rate, &unused);
}

// One send per record: a header sent alone would wait for its ACK (Nagle).
bool mix_send(int fd, char type, const void* data, uint16_t size) {
  if (size > kMixRecordMax) return false;
  uint8_t record[4 + kMixRecordMax];
  record[0] = static_cast<uint8_t>(type);
  record[1] = 0;
  record[2] = static_cast<uint8_t>(size);
  record[3] = static_cast<uint8_t>(size >> 8);
  if (size) memcpy(record + 4, data, size);
  return send_all(fd, record, 4u + size);
}

MixPrompts::MixPrompts() : fd_(-1), have_(0), focus_head_(0), focus_count_(0) {
  memset(played_, 0, sizeof(played_));
}

MixPrompts::~MixPrompts() {
  close();
}

bool MixPrompts::open() {
  const char* address = getenv("NBT_AUDIO_MIXER");
  return address && address[0] && open(address);
}

bool MixPrompts::open(const char* address) {
  close();
  struct sockaddr_in where;
  if (!parse_address(address, &where)) return false;
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  const int on = 1;
  if (fd < 0) return false;
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
  (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
  char reply[16];
  size_t have = 0;
  if (connect(fd, reinterpret_cast<const struct sockaddr*>(&where), sizeof(where)) ||
      !send_all(fd, kHelloPrompt, sizeof(kHelloPrompt) - 1)) {
    ::close(fd);
    return false;
  }
  const uint64_t deadline = monotonic_ms() + 1000;
  while (have < sizeof(reply) - 1 && (!have || reply[have - 1] != '\n')) {
    const uint64_t now = monotonic_ms();
    struct pollfd p = {fd, POLLIN, 0};
    if (now >= deadline || poll(&p, 1, static_cast<int>(deadline - now)) <= 0) break;
    const ssize_t n = recv(fd, reply + have, 1, 0);
    if (n <= 0) break;
    have += static_cast<size_t>(n);
  }
  reply[have] = 0;
  if (strcmp(reply, "NBTMIXP 1\n")) {  // an older mixer closes on the greeting
    ::close(fd);
    return false;
  }
  fd_ = fd;
  have_ = 0;
  memset(played_, 0, sizeof(played_));
  return true;
}

bool MixPrompts::send(char type, const void* data, size_t size) {
  if (fd_ < 0) return false;
  read_done();  // the mixer's records never fill its socket
  if (fd_ >= 0 && mix_send(fd_, type, data, static_cast<uint16_t>(size))) return true;
  close();
  return false;
}

bool MixPrompts::begin(int rate, int channels) {
  const uint8_t record[5] = {static_cast<uint8_t>(rate), static_cast<uint8_t>(rate >> 8),
                             static_cast<uint8_t>(rate >> 16), static_cast<uint8_t>(rate >> 24),
                             static_cast<uint8_t>(channels)};
  return send('B', record, sizeof(record));
}

bool MixPrompts::write(const void* pcm, size_t bytes) {
  const uint8_t* at = static_cast<const uint8_t*>(pcm);
  bytes &= ~static_cast<size_t>(1);
  while (bytes) {
    const size_t part = bytes < kMixRecordMax ? bytes : kMixRecordMax & ~3u;
    if (!send('P', at, part)) return false;
    at += part;
    bytes -= part;
  }
  return true;
}

bool MixPrompts::end() {
  return send('E', NULL, 0);
}

unsigned MixPrompts::played(int where) {
  read_done();
  return where >= 0 && where < 3 ? played_[where] : 0;
}

int MixPrompts::take_focus() {
  read_done();
  if (!focus_count_) return -1;
  const int focus = focus_[focus_head_];
  focus_head_ = (focus_head_ + 1) % kFocusQueue;
  --focus_count_;
  return focus;
}

// The mixer's 'D' and 'F' records waiting, without blocking. Others of the
// same shape are skipped: a later mixer's.
void MixPrompts::read_done() {
  while (fd_ >= 0) {
    const ssize_t n = recv(fd_, in_ + have_, 5 - have_, MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      close();
      return;
    }
    if (n < 0) return;
    have_ += static_cast<size_t>(n);
    if (have_ < 5) continue;
    have_ = 0;
    if (in_[0] == 'D' && in_[2] == 1 && in_[4] < 3) ++played_[in_[4]];
    if (in_[0] == 'F' && in_[2] == 1 && in_[4] <= kMixFocusReturning) {
      if (focus_count_ == kFocusQueue) {  // not taken: the oldest goes
        focus_head_ = (focus_head_ + 1) % kFocusQueue;
        --focus_count_;
      }
      focus_[(focus_head_ + focus_count_) % kFocusQueue] = in_[4];
      ++focus_count_;
    }
  }
}

void MixPrompts::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
  have_ = 0;
  focus_head_ = focus_count_ = 0;
}

MixLevel mix_level(int level) {
  return kLevels[level < 0 ? 0 : level >= kMixLevels ? kMixLevels - 1 : level];
}

const char* mix_state_path() {
  const char* path = getenv("NBT_MIX_STATE");
  if (path && path[0]) return path;
#ifdef __QNXNTO__
  return "/dev/shmem/nbt-mixer-level";
#else
  return NULL;
#endif
}

MixState mix_state_load() {
  const char* path = mix_state_path();
  FILE* in = path ? fopen(path, "r") : NULL;
  MixState state = {0, 0, 0};
  if (in) {
    const int fields = fscanf(in, "%d %u %u", &state.level, &state.gaps, &state.grown);
    if (fields < 1 || state.level < 0 || state.level >= kMixLevels) state.level = 0;
    if (fields < 2) state.gaps = 0;
    if (fields < 3) state.grown = 0;
    fclose(in);
  }
  return state;
}

void mix_state_save(const MixState& state) {
  const char* path = mix_state_path();
  FILE* out = path ? fopen(path, "w") : NULL;
  if (!out) return;
  fprintf(out, "%d %u %u\n", state.level, state.gaps, state.grown);
  fclose(out);
}

int mix_state_read() {
  return mix_state_load().level;
}

void mix_state_write(int level) {
  MixState state = mix_state_load();
  state.level = level;
  mix_state_save(state);
}

}  // namespace app
}  // namespace nbt
