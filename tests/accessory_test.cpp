// SPDX-License-Identifier: MPL-2.0
// nbt::app::Accessory against a fake manager side of capability `accessory`
// (NBT Manager's docs/accessory-bridge.md). Run from sdk_test's main.
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "nbt/accessory_wire.h"
#include "nbt/app/accessory.hpp"

using nbt::app::Accessory;

namespace {

#define ACHECK(cond)                                                           \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
      abort();                                                                 \
    }                                                                          \
  } while (0)

/* The manager's side: answers as the host does, and starts each session
 * with bytes an earlier process left (the rest of a frame, a READY of
 * another session). */
struct FakeHost {
  int fd;
  int hellos;
  size_t written;  // bytes of WRITE bodies
  int writes;      // WRITE frames
};

bool take(int fd, uint8_t* data, size_t size) {
  while (size) {
    const ssize_t n = recv(fd, data, size, 0);
    if (n <= 0) return false;
    data += n;
    size -= static_cast<size_t>(n);
  }
  return true;
}

void tell(int fd, uint8_t kind, uint8_t link, uint8_t argument, uint32_t value, const void* body,
          size_t size) {
  uint8_t out[NBT_ACCESSORY_FRAME_MAX];
  const int n = nbt_accessory_wire_encode(
      kind, link, argument, value, static_cast<const uint8_t*>(body), size, out, sizeof(out));
  ACHECK(n > 0 && send(fd, out, static_cast<size_t>(n), 0) == n);
}

void tell_text(int fd, uint8_t kind, uint8_t link, uint8_t argument, uint32_t value,
               const char* text) {
  tell(fd, kind, link, argument, value, text, strlen(text));
}

void* fake_host(void* arg) {
  FakeHost* h = static_cast<FakeHost*>(arg);
  const int fd = h->fd;
  const uint8_t none = NBT_ACCESSORY_NO_LINK;
  std::vector<uint8_t> frame(NBT_ACCESSORY_FRAME_MAX);
  for (;;) {
    uint8_t head[4];
    if (!take(fd, head, 4)) break;
    const long size = nbt_accessory_wire_size(head);
    ACHECK(size > 0 && take(fd, &frame[0], static_cast<size_t>(size)));
    nbt_accessory_frame f;
    ACHECK(!nbt_accessory_wire_decode(&frame[0], static_cast<size_t>(size), &f));
    const std::string body(reinterpret_cast<const char*>(f.body), f.size);
    switch (f.kind) {
      case NBT_ACCESSORY_HELLO: {
        const char* fields[NBT_ACCESSORY_FIELDS];
        ACHECK(!nbt_accessory_identity_parse(f.body, f.size, fields));
        ACHECK(!strcmp(fields[0], "NBTFoundry") && !strcmp(fields[5], ""));
        ++h->hellos;
        // The start of a DATA frame an earlier process had begun reading,
        // then a READY of another session: both skipped.
        const uint8_t stale[] = {0x40, 0x00, 0x01, 0x8b, 0x00, 0x00, 0x00, 0x00, 0x00, 7, 7, 7};
        ACHECK(send(fd, stale, sizeof(stale), 0) == static_cast<ssize_t>(sizeof(stale)));
        const uint8_t flags = NBT_ACCESSORY_DRIVER_CLAIMED;
        tell(fd, NBT_ACCESSORY_READY, none, NBT_ACCESSORY_OK, f.value ^ 1, &flags, 1);
        tell(fd, NBT_ACCESSORY_READY, none, NBT_ACCESSORY_OK, f.value, &flags, 1);
        if (h->hellos == 1) {
          tell_text(fd, NBT_ACCESSORY_PLUGGED, none, 1, 0x18d12d01, "usb1.5.1");
          tell_text(fd, NBT_ACCESSORY_PLUGGED, none, 0, 0x18d12d00, "usb1.6.1");
        } else {
          tell_text(fd, NBT_ACCESSORY_PLUGGED, none, 1, 0x18d12d01, "usb1.5.2");
        }
        break;
      }
      case NBT_ACCESSORY_SWITCH:
        tell(fd, NBT_ACCESSORY_SWITCHED, none, NBT_ACCESSORY_OK, f.value == 1000 ? 2 : 0, NULL, 0);
        break;
      case NBT_ACCESSORY_OPEN:
        tell(fd, NBT_ACCESSORY_OPENED, f.link,
             body == "usb1.5.1" ? NBT_ACCESSORY_OK : NBT_ACCESSORY_NO_DEVICE, 0, NULL, 0);
        break;
      case NBT_ACCESSORY_RECEIVE:
        tell_text(fd, NBT_ACCESSORY_DATA, f.link, 0, 0, "one");
        tell_text(fd, NBT_ACCESSORY_DATA, f.link, 0, 1, "two");
        break;
      case NBT_ACCESSORY_WRITE:
        ++h->writes;
        h->written += f.size;
        if (body == "fail") {
          tell(fd, NBT_ACCESSORY_WRITTEN, f.link, NBT_ACCESSORY_IO, 0, NULL, 0);
        } else if (body == "end") {
          tell(fd, NBT_ACCESSORY_WRITTEN, f.link, NBT_ACCESSORY_OK, 0, NULL, 0);
          tell_text(fd, NBT_ACCESSORY_ENDED, f.link, NBT_ACCESSORY_IO, 0, "a USB read failed");
        } else if (body != "slow") {
          tell(fd, NBT_ACCESSORY_WRITTEN, f.link, NBT_ACCESSORY_OK, 0, NULL, 0);
          if (f.size < 64) tell(fd, NBT_ACCESSORY_DATA, f.link, 0, 2, f.body, f.size);
        }
        break;
      case NBT_ACCESSORY_ABORT:
        tell_text(fd, NBT_ACCESSORY_ENDED, f.link, NBT_ACCESSORY_OK, 0, "aborted by the host");
        break;
      case NBT_ACCESSORY_CLOSE:
        tell(fd, NBT_ACCESSORY_CLOSED, f.link, NBT_ACCESSORY_OK, 0, NULL, 0);
        break;
      case NBT_ACCESSORY_RESET:
        tell(fd, NBT_ACCESSORY_RESET_DONE, none, NBT_ACCESSORY_OK, 0, f.body, f.size);
        tell(fd, NBT_ACCESSORY_UNPLUGGED, none, 0, 0, f.body, f.size);
        tell_text(fd, NBT_ACCESSORY_PLUGGED, none, 0, 0x18d12d01, "usb1.5.2");
        break;
      default:
        break;
    }
  }
  return NULL;
}

struct Reads {
  pthread_mutex_t mutex;
  std::vector<std::string> seen;  // "<link>:<data>", "<link>:END"
};

bool on_read(int link, const uint8_t* data, size_t size, void* user) {
  Reads* r = static_cast<Reads*>(user);
  char prefix[8];
  snprintf(prefix, sizeof(prefix), "%d:", link);
  pthread_mutex_lock(&r->mutex);
  r->seen.push_back(prefix + (data ? std::string(reinterpret_cast<const char*>(data), size)
                                   : std::string("END")));
  pthread_mutex_unlock(&r->mutex);
  return true;
}

bool reads_reach(Reads* r, size_t count) {
  for (int tries = 0; tries < 200; ++tries) {
    pthread_mutex_lock(&r->mutex);
    const bool done = r->seen.size() >= count;
    pthread_mutex_unlock(&r->mutex);
    if (done) return true;
    usleep(5000);
  }
  return false;
}

bool has_device(Accessory& a, const char* key, size_t count) {
  for (int tries = 0; tries < 200; ++tries) {
    Accessory::Device d[4];
    const size_t n = a.devices(d, 4);
    bool found = false;
    for (size_t i = 0; i < n; ++i) found = found || !strcmp(d[i].key, key);
    if (found && n == count) return true;
    usleep(5000);
  }
  return false;
}

}  // namespace

int accessory_tests() {
  unsetenv("NBT_ACCESSORY_FD");
  Accessory none;
  ACHECK(!none.init() && !none.available());
  int pair[2];
  ACHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
  char number[16];
  snprintf(number, sizeof(number), "%d", pair[0]);
  setenv("NBT_ACCESSORY_FD", number, 1);
  FakeHost host;
  memset(&host, 0, sizeof(host));
  host.fd = pair[1];
  pthread_t thread;
  ACHECK(pthread_create(&thread, NULL, fake_host, &host) == 0);
  Accessory a;
  ACHECK(a.init() && a.available());
  unsetenv("NBT_ACCESSORY_FD");
  ACHECK(a.switch_phones(1000, 100) < 0 && errno == ENOTCONN);  // no session yet
  const Accessory::Identity id = {
      "NBTFoundry", "Android Auto", "Android Auto", "1.0", "https://nbtfoundry.github.io", ""};
  const Accessory::Identity bad = {"NBT\nFoundry", "", "", "", "", ""};
  ACHECK(!a.hello(bad, 100) && errno == EINVAL);
  ACHECK(a.hello(id, 1000) && a.driver_claimed());
  ACHECK(has_device(a, "usb1.6.1", 2));
  ACHECK(a.take_present_at_start("usb1.5.1") && !a.take_present_at_start("usb1.5.1"));
  ACHECK(!a.take_present_at_start("usb1.6.1"));
  ACHECK(a.switch_phones(1000, 1000) == 2);
  ACHECK(a.open("usb1.6.1", 1000) < 0 && errno == ENOENT);
  ACHECK(a.open("usb 1", 1000) < 0 && errno == EINVAL);

  Reads reads;
  pthread_mutex_init(&reads.mutex, NULL);
  const int link = a.open("usb1.5.1", 1000);
  ACHECK(link == 0 && a.receive(link, on_read, &reads) && reads_reach(&reads, 2));
  ACHECK(!a.receive(link, on_read, &reads));  // already receiving
  ACHECK(a.write(link, reinterpret_cast<const uint8_t*>("hello"), 5, 1000));
  ACHECK(reads_reach(&reads, 3));
  ACHECK(!a.write(link, reinterpret_cast<const uint8_t*>("fail"), 4, 1000) && errno == EIO);
  std::vector<uint8_t> big(70000, 'x');
  const int writes = host.writes;
  ACHECK(a.write(link, &big[0], big.size(), -1) && host.writes == writes + 2);
  ACHECK(!a.write(link, reinterpret_cast<const uint8_t*>("slow"), 4, 50) && errno == ETIMEDOUT);
  a.abort(link);
  ACHECK(!strcmp(a.why(link), "aborted"));
  ACHECK(!a.write(link, reinterpret_cast<const uint8_t*>("late"), 4, 100) && errno == ECANCELED);
  const int second = a.open("usb1.5.1", 1000);
  ACHECK(second == 1 && a.receive(second, on_read, &reads) && reads_reach(&reads, 5));
  ACHECK(a.write(second, reinterpret_cast<const uint8_t*>("end"), 3, 1000));
  ACHECK(reads_reach(&reads, 6) && !strcmp(a.why(second), "a USB read failed"));
  pthread_mutex_lock(&reads.mutex);
  const char* const want[] = {"0:one", "0:two", "0:hello", "1:one", "1:two", "1:END"};
  ACHECK(reads.seen.size() == 6);
  for (size_t i = 0; i < 6; ++i) ACHECK(reads.seen[i] == want[i]);
  pthread_mutex_unlock(&reads.mutex);
  a.close(link, 1000);
  a.close(second, 1000);
  ACHECK(a.open("usb1.5.1", 1000) == 0);  // free again
  a.close(0, 1000);

  ACHECK(a.reset("usb1.5.1", 1000) && has_device(a, "usb1.5.2", 2));
  ACHECK(!a.reset("", 100) && errno == EINVAL);
  // A restarted process on the same channel: a new session.
  ACHECK(a.hello(id, 1000) && host.hellos == 2);
  ACHECK(has_device(a, "usb1.5.2", 1) && a.take_present_at_start("usb1.5.2"));
  a.stop();
  ACHECK(!a.available() && a.switch_phones(0, 100) < 0);
  pthread_join(thread, NULL);
  close(pair[1]);
  pthread_mutex_destroy(&reads.mutex);
  return 1;
}
