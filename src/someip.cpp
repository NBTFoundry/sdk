// SPDX-License-Identifier: MPL-2.0
// Capability `someip`: each link a local stream pair, carried over
// NBT_SOMEIP_FD by one thread (NBT Manager's docs/someip-bridge.md).
#include "nbt/app/someip.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "nbt/someip_wire.h"

namespace nbt {
namespace app {

namespace {

// Links 0-6 are connect()'s; 7 is send_now()'s, never read back.
const unsigned kLinks = NBT_SOMEIP_LINKS - 1;
const unsigned kLastWords = NBT_SOMEIP_LINKS - 1;
// What the unit sent that the application has not read yet.
const size_t kPendingMax = 32768;

// Free: nobody's. Opening: connect() waits for OPENED. Open: the thread's
// alone. connect() and the thread change a link's state under the mutex.
enum State { kFree = 0, kOpening, kOpen };

int parse_fd(const char* text) {
  if (!text || !*text) return -1;
  char* end = NULL;
  const long value = strtol(text, &end, 10);
  if (!end || *end || value < 3 || value > 1023) return -1;
  return fcntl(static_cast<int>(value), F_GETFD) < 0 ? -1 : static_cast<int>(value);
}

int errno_of(const uint8_t* payload, size_t size) {
  if (size != 4) return 0;
  return static_cast<int>(static_cast<uint32_t>(payload[0]) << 24 |
                          static_cast<uint32_t>(payload[1]) << 16 |
                          static_cast<uint32_t>(payload[2]) << 8 | payload[3]);
}

void nonblocking(int fd) {
  (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

}  // namespace

struct Someip::Link {
  int state;
  int pump;    // the thread's end of the pair; -1 none
  int answer;  // OPENED's argument, -1 until it came
  int error;
  size_t got, want;      // the application's message being read
  size_t pending, sent;  // the unit's bytes for the application
  uint8_t in[NBT_SOMEIP_MESSAGE_MAX];
  uint8_t out[kPendingMax];
};

Someip::Someip()
    : fd_(-1),
      wake_(),
      thread_(),
      mutex_(),
      answered_(),
      running_(false),
      started_(false),
      links_(NULL) {
  wake_[0] = wake_[1] = -1;
  pthread_mutex_init(&mutex_, NULL);
  pthread_cond_init(&answered_, NULL);
}

Someip::~Someip() {
  stop();
  pthread_cond_destroy(&answered_);
  pthread_mutex_destroy(&mutex_);
}

bool Someip::init(int fd) {
  stop();
  const int channel = fd >= 0 ? fd : parse_fd(getenv("NBT_SOMEIP_FD"));
  if (channel < 0) return false;
  links_ = static_cast<Link*>(calloc(NBT_SOMEIP_LINKS, sizeof(Link)));
  if (!links_ || pipe(wake_)) {
    free(links_);
    links_ = NULL;
    wake_[0] = wake_[1] = -1;
    return false;
  }
  for (unsigned i = 0; i < NBT_SOMEIP_LINKS; ++i) {
    links_[i].pump = -1;
    links_[i].answer = -1;
  }
  (void)fcntl(channel, F_SETFD, FD_CLOEXEC);
  for (int i = 0; i < 2; ++i) {
    (void)fcntl(wake_[i], F_SETFD, FD_CLOEXEC);
    nonblocking(wake_[i]);
  }
  fd_ = channel;
  running_ = true;
  started_ = pthread_create(&thread_, NULL, &Someip::main, this) == 0;
  if (!started_) {
    running_ = false;
    stop();
  }
  return started_;
}

void Someip::stop() {
  if (started_) {
    pthread_mutex_lock(&mutex_);
    running_ = false;
    pthread_mutex_unlock(&mutex_);
    const char byte = 0;
    (void)!write(wake_[1], &byte, 1);
    pthread_join(thread_, NULL);
    started_ = false;
  }
  for (unsigned i = 0; links_ && i < kLinks; ++i) {
    if (links_[i].state == kOpen) (void)put(NBT_SOMEIP_CLOSE, i, NULL, 0);
    if (links_[i].pump >= 0) close(links_[i].pump);  // the application reads the end
  }
  free(links_);
  links_ = NULL;
  int* const fds[] = {&fd_, &wake_[0], &wake_[1]};
  for (unsigned i = 0; i < 3; ++i) {
    if (*fds[i] >= 0) close(*fds[i]);
    *fds[i] = -1;
  }
}

bool Someip::put(uint8_t kind, unsigned link, const uint8_t* payload, size_t size) const {
  uint8_t datagram[NBT_SOMEIP_WIRE_MAX];
  const int n = nbt_someip_wire_encode(kind, static_cast<uint8_t>(link), 0, payload, size, datagram,
                                       sizeof(datagram));
  if (n < 0 || fd_ < 0) return false;
  for (;;) {
    if (send(fd_, datagram, static_cast<size_t>(n), 0) == n) return true;
    if (errno != EINTR) return false;
  }
}

int Someip::connect(const char* unit, int timeout_ms) {
  const size_t length = unit ? strlen(unit) : 0;
  if (fd_ < 0 || !links_) {
    errno = ENOTCONN;
    return -1;
  }
  if (!length || length > NBT_SOMEIP_UNIT_NAME_MAX) {
    errno = EINVAL;
    return -1;
  }
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair)) return -1;
  (void)fcntl(pair[0], F_SETFD, FD_CLOEXEC);
  (void)fcntl(pair[1], F_SETFD, FD_CLOEXEC);
  nonblocking(pair[0]);
  pthread_mutex_lock(&mutex_);
  unsigned link = kLinks;
  for (unsigned i = 0; i < kLinks && link == kLinks; ++i) {
    if (links_[i].state == kFree) link = i;
  }
  if (link == kLinks || !running_) {
    pthread_mutex_unlock(&mutex_);
    close(pair[0]);
    close(pair[1]);
    errno = link == kLinks ? EMFILE : ENOTCONN;
    return -1;
  }
  Link& l = links_[link];
  l.state = kOpening;
  l.pump = pair[0];  // the thread polls it once OPENED made the link open
  l.answer = -1;
  l.error = 0;
  l.got = l.want = l.pending = l.sent = 0;
  pthread_mutex_unlock(&mutex_);
  const bool sent = put(NBT_SOMEIP_OPEN, link, reinterpret_cast<const uint8_t*>(unit), length);
  const int send_error = errno;
  struct timeval now;
  gettimeofday(&now, NULL);
  const long wait = timeout_ms > 0 ? timeout_ms : 0;
  struct timespec until;
  until.tv_sec = now.tv_sec + wait / 1000;
  until.tv_nsec = now.tv_usec * 1000L + (wait % 1000) * 1000000L;
  if (until.tv_nsec >= 1000000000L) {
    until.tv_sec += 1;
    until.tv_nsec -= 1000000000L;
  }
  pthread_mutex_lock(&mutex_);
  while (sent && l.answer < 0 && running_) {
    if (pthread_cond_timedwait(&answered_, &mutex_, &until) == ETIMEDOUT) break;
  }
  const int answer = l.answer;
  const int error = l.error;
  const bool running = running_;
  if (sent && answer == static_cast<int>(NBT_SOMEIP_OK)) {
    pthread_mutex_unlock(&mutex_);  // the thread made it open
    return pair[1];
  }
  l.state = kFree;
  l.pump = -1;
  pthread_mutex_unlock(&mutex_);
  if (sent && answer < 0) (void)put(NBT_SOMEIP_CLOSE, link, NULL, 0);  // too late: let it go
  close(pair[0]);
  close(pair[1]);
  if (!sent) {
    errno = send_error ? send_error : ENOTCONN;
  } else if (answer < 0) {
    errno = running ? ETIMEDOUT : ENOTCONN;
  } else if (answer == static_cast<int>(NBT_SOMEIP_UNDECLARED)) {
    errno = EACCES;
  } else if (answer == static_cast<int>(NBT_SOMEIP_UNREACHABLE)) {
    errno = error > 0 ? error : ECONNREFUSED;
  } else if (answer == static_cast<int>(NBT_SOMEIP_BUSY)) {
    errno = EBUSY;
  } else {
    errno = ECONNRESET;
  }
  return -1;
}

bool Someip::send_now(const char* unit, const uint8_t* const* messages, const size_t* sizes,
                      size_t count) const {
  const size_t length = unit ? strlen(unit) : 0;
  if (fd_ < 0 || !length || length > NBT_SOMEIP_UNIT_NAME_MAX) return false;
  bool ok = put(NBT_SOMEIP_CLOSE, kLastWords, NULL, 0) &&
            put(NBT_SOMEIP_OPEN, kLastWords, reinterpret_cast<const uint8_t*>(unit), length);
  for (size_t i = 0; ok && i < count; ++i) {
    ok = put(NBT_SOMEIP_SEND, kLastWords, messages[i], sizes[i]);
  }
  return ok;
}

void* Someip::main(void* self) {
  static_cast<Someip*>(self)->loop();
  return NULL;
}

void Someip::drop(unsigned link, bool tell) {
  Link& l = links_[link];
  if (tell) (void)put(NBT_SOMEIP_CLOSE, link, NULL, 0);
  pthread_mutex_lock(&mutex_);
  if (l.pump >= 0) close(l.pump);  // the application reads the end of the file
  l.pump = -1;
  l.state = kFree;
  pthread_mutex_unlock(&mutex_);
}

void Someip::datagram(const uint8_t* data, size_t size) {
  nbt_someip_datagram d;
  if (nbt_someip_wire_decode(data, size, &d) || d.link >= kLinks) return;
  Link& l = links_[d.link];
  pthread_mutex_lock(&mutex_);
  const int state = l.state;
  if (state == kOpening && l.answer < 0 &&
      (d.kind == NBT_SOMEIP_OPENED || d.kind == NBT_SOMEIP_CLOSED)) {
    int answer = d.argument;
    if (d.kind == NBT_SOMEIP_CLOSED && answer == static_cast<int>(NBT_SOMEIP_OK)) {
      answer = NBT_SOMEIP_ENDED;
    }
    l.answer = answer;
    l.error = errno_of(d.payload, d.size);
    if (answer == static_cast<int>(NBT_SOMEIP_OK)) l.state = kOpen;
    pthread_cond_broadcast(&answered_);
  }
  pthread_mutex_unlock(&mutex_);
  if (state != kOpen) return;  // an open link is this thread's alone
  if (d.kind == NBT_SOMEIP_CLOSED) {
    drop(d.link, false);
  } else if (d.kind == NBT_SOMEIP_RECV) {
    if (d.size > kPendingMax - l.pending) {
      drop(d.link, true);  // the application stopped reading
      return;
    }
    memcpy(l.out + l.pending, d.payload, d.size);
    l.pending += d.size;
  }
}

void Someip::from_app(unsigned link) {
  Link& l = links_[link];
  for (;;) {
    const size_t want = l.want ? l.want : 8;
    const ssize_t n = read(l.pump, l.in + l.got, want - l.got);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
    if (n <= 0) {
      drop(link, true);  // the application closed its end
      return;
    }
    l.got += static_cast<size_t>(n);
    if (!l.want && l.got == 8) {
      l.want = nbt_someip_message_size(l.in, 8);
      if (l.want < NBT_SOMEIP_MESSAGE_HEADER) {
        drop(link, true);  // not a message the bridge carries
        return;
      }
    }
    if (l.want && l.got == l.want) {
      if (!put(NBT_SOMEIP_SEND, link, l.in, l.got)) {
        drop(link, false);
        return;
      }
      l.got = l.want = 0;
    }
  }
}

void Someip::loop() {
  uint8_t* data = static_cast<uint8_t*>(malloc(NBT_SOMEIP_WIRE_MAX + 1));
  for (bool running = data != NULL; running;) {
    struct pollfd ready[2 + NBT_SOMEIP_LINKS];
    unsigned owner[2 + NBT_SOMEIP_LINKS];
    nfds_t count = 0;
    ready[count].fd = wake_[0];
    ready[count].events = POLLIN;
    ready[count++].revents = 0;
    ready[count].fd = fd_;
    ready[count].events = POLLIN;
    ready[count++].revents = 0;
    pthread_mutex_lock(&mutex_);
    running = running_;
    for (unsigned i = 0; i < kLinks; ++i) {
      if (links_[i].state != kOpen || links_[i].pump < 0) continue;
      ready[count].fd = links_[i].pump;
      ready[count].events = static_cast<short>(POLLIN | (links_[i].pending ? POLLOUT : 0));
      ready[count].revents = 0;
      owner[count++] = i;
    }
    pthread_mutex_unlock(&mutex_);
    if (!running) break;
    if (poll(ready, count, 500) < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (ready[0].revents & POLLIN) {
      char bytes[16];
      while (read(wake_[0], bytes, sizeof(bytes)) > 0) {
      }
    }
    if (ready[1].revents & POLLIN) {
      for (unsigned i = 0; i < 64; ++i) {
        const ssize_t n = recv(fd_, data, NBT_SOMEIP_WIRE_MAX + 1, MSG_DONTWAIT);
        if (n <= 0) break;
        datagram(data, static_cast<size_t>(n));
      }
    } else if (ready[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
      break;  // the manager went away
    }
    for (nfds_t k = 2; k < count; ++k) {
      Link& l = links_[owner[k]];
      if (l.state != kOpen || l.pump != ready[k].fd) continue;  // ended meanwhile
      if (l.pending && (ready[k].revents & POLLOUT)) {
        const ssize_t n = write(l.pump, l.out + l.sent, l.pending - l.sent);
        if (n > 0) {
          l.sent += static_cast<size_t>(n);
          if (l.sent == l.pending) l.pending = l.sent = 0;
        } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
          drop(owner[k], true);
          continue;
        }
      }
      if (ready[k].revents & (POLLIN | POLLHUP | POLLERR)) from_app(owner[k]);
    }
  }
  pthread_mutex_lock(&mutex_);
  running_ = false;
  pthread_cond_broadcast(&answered_);
  pthread_mutex_unlock(&mutex_);
  free(data);
}

}  // namespace app
}  // namespace nbt
