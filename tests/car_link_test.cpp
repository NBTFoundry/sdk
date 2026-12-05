// SPDX-License-Identifier: MPL-2.0
// nbt::app::Wifi, Spp and Tap against fake manager sides of capabilities
// `wifi`, `spp` and `tap` (NBT Manager's docs/wifi-bridge.md,
// spp-bridge.md, tap-bridge.md). Run from sdk_test's main.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include "nbt/app/capture.hpp"
#include "nbt/app/car_profile.hpp"
#include "nbt/app/spp.hpp"
#include "nbt/app/tap.hpp"
#include "nbt/app/wifi.hpp"
#include "nbt/capture_wire.h"
#include "nbt/spp_wire.h"
#include "nbt/tap_wire.h"

using nbt::app::Capture;
using nbt::app::Spp;
using nbt::app::Tap;
using nbt::app::Wifi;

namespace {

#define LCHECK(cond)                                                           \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
      abort();                                                                 \
    }                                                                          \
  } while (0)

/* The manager's `wifi` side: the hotspot answered, after a stale answer for
 * the other network; Wi-Fi Direct never. */
void* fake_wifi_host(void* arg) {
  const int fd = *static_cast<int*>(arg);
  uint8_t data[NBT_WIFI_WIRE_MAX], out[NBT_WIFI_WIRE_MAX];
  for (;;) {
    const ssize_t n = recv(fd, data, sizeof(data), 0);
    uint8_t kind = 0, network = 0;
    if (n <= 0) return NULL;
    if (nbt_wifi_wire_decode(data, static_cast<size_t>(n), &kind, &network, NULL) ||
        network != NBT_WIFI_HOTSPOT)
      continue;
    nbt_wifi_ap ap;
    memset(&ap, 0, sizeof(ap));
    ap.network = NBT_WIFI_DIRECT;
    strcpy(ap.ifname, "wfd0");
    int m = nbt_wifi_wire_answer(&ap, out, sizeof(out));
    LCHECK(m > 0 && send(fd, out, static_cast<size_t>(m), 0) == m);
    ap.network = NBT_WIFI_HOTSPOT;
    ap.up = NBT_WIFI_UP;
    strcpy(ap.ssid, "Car CarPlay");
    ap.passes = 2;
    strcpy(ap.pass[0], "newsecret1");
    strcpy(ap.pass[1], "oldsecret2");
    ap.ip[0] = 192;
    strcpy(ap.ifname, "uap0");
    m = nbt_wifi_wire_answer(&ap, out, sizeof(out));
    LCHECK(m > 0 && send(fd, out, static_cast<size_t>(m), 0) == m);
  }
}

void test_wifi() {
  unsetenv("NBT_WIFI_FD");
  Wifi none;
  nbt_wifi_ap ap;
  LCHECK(!none.init() && !none.available());
  LCHECK(!none.ask(NBT_WIFI_HOTSPOT, &ap, 10) && errno == ENOTCONN);
  int pair[2];
  LCHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  char number[16];
  snprintf(number, sizeof(number), "%d", pair[0]);
  setenv("NBT_WIFI_FD", number, 1);
  pthread_t thread;
  LCHECK(pthread_create(&thread, NULL, fake_wifi_host, &pair[1]) == 0);
  Wifi wifi;
  LCHECK(wifi.init() && wifi.available());
  LCHECK(wifi.ask(NBT_WIFI_HOTSPOT, &ap, 1000));
  LCHECK(ap.network == NBT_WIFI_HOTSPOT && ap.up == NBT_WIFI_UP &&
         !strcmp(ap.ssid, "Car CarPlay") && ap.passes == 2 && !strcmp(ap.pass[1], "oldsecret2") &&
         ap.ip[0] == 192 && !strcmp(ap.ifname, "uap0"));
  LCHECK(!wifi.ask(NBT_WIFI_DIRECT, &ap, 50) && errno == ETIMEDOUT);
  LCHECK(!wifi.ask(2, &ap, 50) && errno == EINVAL);
  LCHECK(wifi.ask(NBT_WIFI_HOTSPOT, &ap, 1000) && ap.passes == 2);  // after a question unanswered
  wifi.stop();
  LCHECK(!wifi.available());
  shutdown(pair[1], SHUT_RDWR);
  close(pair[1]);
  pthread_join(thread, NULL);
  unsetenv("NBT_WIFI_FD");
}

/* The manager's `spp` side: links 1 and 3; link 1 opens as a pipe's writing
 * end, link 3 does not open, a datagram for another node comes first. */
struct FakeSpp {
  int fd, pipe_read;
};

void answer(int fd, uint8_t kind, uint8_t node, uint8_t argument, int link) {
  uint8_t data[NBT_SPP_WIRE_SIZE];
  LCHECK(nbt_spp_wire_encode(kind, node, argument, data, sizeof(data)) == 4);
  struct iovec part = {data, sizeof(data)};
  union {
    struct cmsghdr header;
    char room[CMSG_SPACE(sizeof(int))];
  } control;
  memset(&control, 0, sizeof(control));
  struct msghdr message;
  memset(&message, 0, sizeof(message));
  message.msg_iov = &part;
  message.msg_iovlen = 1;
  if (link >= 0) {
    message.msg_control = control.room;
    message.msg_controllen = sizeof(control.room);
    struct cmsghdr* c = CMSG_FIRSTHDR(&message);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &link, sizeof(int));
  }
  LCHECK(sendmsg(fd, &message, 0) == 4);
}

void* fake_spp_host(void* arg) {
  FakeSpp* host = static_cast<FakeSpp*>(arg);
  uint8_t data[8];
  for (;;) {
    const ssize_t n = recv(host->fd, data, sizeof(data), 0);
    nbt_spp_datagram d;
    if (n <= 0) return NULL;
    if (nbt_spp_wire_decode(data, static_cast<size_t>(n), &d)) continue;
    if (d.kind == NBT_SPP_LIST) {
      answer(host->fd, NBT_SPP_NODES_KIND, 0, 0x0a, -1);
    } else if (d.node == 1) {
      int ends[2];
      LCHECK(pipe(ends) == 0);
      answer(host->fd, NBT_SPP_OPENED, 5, NBT_SPP_OK, ends[1]);  // not this question's
      answer(host->fd, NBT_SPP_OPENED, 1, NBT_SPP_OK, ends[1]);
      close(ends[1]);
      host->pipe_read = ends[0];
    } else if (d.node == 3) {
      answer(host->fd, NBT_SPP_OPENED, 3, NBT_SPP_FAILED, -1);
    } else if (d.node != 7) {
      answer(host->fd, NBT_SPP_OPENED, d.node, NBT_SPP_ABSENT, -1);
    }
  }
}

void test_spp() {
  unsetenv("NBT_SPP_FD");
  Spp none;
  LCHECK(!none.init() && none.list(10) < 0 && errno == ENOTCONN);
  int pair[2];
  LCHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  FakeSpp host = {pair[1], -1};
  pthread_t thread;
  LCHECK(pthread_create(&thread, NULL, fake_spp_host, &host) == 0);
  Spp spp;
  LCHECK(spp.init(pair[0]) && spp.available());
  LCHECK(spp.list(1000) == 0x0a);
  const int link = spp.open(1, 1000);
  LCHECK(link >= 0 && (fcntl(link, F_GETFD) & FD_CLOEXEC));
  LCHECK(write(link, "wpp", 3) == 3);
  close(link);
  char got[4] = {0};
  LCHECK(host.pipe_read >= 0 && read(host.pipe_read, got, sizeof(got)) == 3 &&
         !memcmp(got, "wpp", 3));
  LCHECK(read(host.pipe_read, got, sizeof(got)) == 0);  // the stale answer's copy was closed too
  close(host.pipe_read);
  LCHECK(spp.open(2, 1000) < 0 && errno == ENOENT);
  LCHECK(spp.open(3, 1000) < 0 && errno == EIO);
  LCHECK(spp.open(7, 50) < 0 && errno == ETIMEDOUT);
  LCHECK(spp.open(8, 50) < 0 && errno == EINVAL);
  spp.stop();
  shutdown(pair[1], SHUT_RDWR);
  close(pair[1]);
  pthread_join(thread, NULL);
}

/* The manager's `capture` side: COPY answers a pipe's reading end holding
 * "BM", once without a panel; BAR on is refused once, then done. */
struct FakeCapture {
  int fd, copies, bars;
};

void capture_answer(int fd, uint8_t kind, uint8_t argument, int file) {
  uint8_t data[NBT_CAPTURE_WIRE_SIZE];
  LCHECK(nbt_capture_wire_encode(kind, argument, data, sizeof(data)) == 4);
  struct iovec part = {data, sizeof(data)};
  union {
    struct cmsghdr header;
    char room[CMSG_SPACE(sizeof(int))];
  } control;
  memset(&control, 0, sizeof(control));
  struct msghdr message;
  memset(&message, 0, sizeof(message));
  message.msg_iov = &part;
  message.msg_iovlen = 1;
  if (file >= 0) {
    message.msg_control = control.room;
    message.msg_controllen = sizeof(control.room);
    struct cmsghdr* c = CMSG_FIRSTHDR(&message);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c), &file, sizeof(int));
  }
  LCHECK(sendmsg(fd, &message, 0) == 4);
}

void* fake_capture_host(void* arg) {
  FakeCapture* host = static_cast<FakeCapture*>(arg);
  uint8_t data[8];
  for (;;) {
    const ssize_t n = recv(host->fd, data, sizeof(data), 0);
    nbt_capture_datagram d;
    if (n <= 0) return NULL;
    if (nbt_capture_wire_decode(data, static_cast<size_t>(n), &d)) continue;
    if (d.kind == NBT_CAPTURE_COPY && host->copies++ == 0) {
      capture_answer(host->fd, NBT_CAPTURE_COPIED, NBT_CAPTURE_UNAVAILABLE, -1);
    } else if (d.kind == NBT_CAPTURE_COPY) {
      int ends[2];
      LCHECK(pipe(ends) == 0 && write(ends[1], "BM", 2) == 2);
      close(ends[1]);
      capture_answer(host->fd, NBT_CAPTURE_COPIED, NBT_CAPTURE_OK, ends[0]);
      close(ends[0]);
    } else if (d.argument && host->bars++ == 0) {
      capture_answer(host->fd, NBT_CAPTURE_BAR_SET, NBT_CAPTURE_UNAVAILABLE, -1);
    } else {
      capture_answer(host->fd, NBT_CAPTURE_BAR_SET,
                     d.argument ? NBT_CAPTURE_OK : NBT_CAPTURE_FAILED, -1);
    }
  }
}

void test_capture() {
  unsetenv("NBT_CAPTURE_FD");
  Capture none;
  LCHECK(!none.init() && none.copy(10) < 0 && errno == ENOTCONN);
  int pair[2];
  LCHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  FakeCapture host = {pair[1], 0, 0};
  pthread_t thread;
  LCHECK(pthread_create(&thread, NULL, fake_capture_host, &host) == 0);
  Capture capture;
  LCHECK(capture.init(pair[0]) && capture.available());
  LCHECK(capture.copy(1000) < 0 && errno == EAGAIN);
  const int file = capture.copy(1000);
  LCHECK(file >= 0 && (fcntl(file, F_GETFD) & FD_CLOEXEC));
  char got[4] = {0};
  LCHECK(read(file, got, sizeof(got)) == 2 && !memcmp(got, "BM", 2));
  close(file);
  LCHECK(!capture.bar(true, 1000) && errno == EAGAIN);
  LCHECK(capture.bar(true, 1000));
  LCHECK(!capture.bar(false, 1000) && errno == EIO);
  capture.stop();
  LCHECK(!capture.bar(true, 10) && errno == ENOTCONN);
  shutdown(pair[1], SHUT_RDWR);
  close(pair[1]);
  pthread_join(thread, NULL);
  LCHECK(nbt_capture_band_rows(540) == 64);
}

struct TapSeen {
  pthread_mutex_t mutex;
  int states, copies, frames;
  size_t frame_size;
  bool on;
  unsigned rule;
  uint8_t source[4];
  uint16_t port;
  char body[16];
};

void tap_state(unsigned rule, bool on, void* user) {
  TapSeen* s = static_cast<TapSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->states;
  s->on = on;
  s->rule = rule;
  pthread_mutex_unlock(&s->mutex);
}

void tap_datagram(unsigned rule, const uint8_t source[4], uint16_t port, const uint8_t* body,
                  size_t size, void* user) {
  TapSeen* s = static_cast<TapSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->copies;
  s->rule = rule;
  memcpy(s->source, source, 4);
  s->port = port;
  memset(s->body, 0, sizeof(s->body));
  memcpy(s->body, body, size < sizeof(s->body) - 1 ? size : sizeof(s->body) - 1);
  pthread_mutex_unlock(&s->mutex);
}

void tap_frame(unsigned rule, const uint8_t* data, size_t size, void* user) {
  TapSeen* s = static_cast<TapSeen*>(user);
  pthread_mutex_lock(&s->mutex);
  ++s->frames;
  s->rule = rule;
  s->frame_size = data[13] == 0x00 && data[12] == 0x08 ? size : 0;
  pthread_mutex_unlock(&s->mutex);
}

bool tap_wait(TapSeen* s, const int* counter, int want) {
  for (int i = 0; i < 200; ++i) {
    pthread_mutex_lock(&s->mutex);
    const bool done = *counter >= want;
    pthread_mutex_unlock(&s->mutex);
    if (done) return true;
    usleep(5000);
  }
  return false;
}

void test_tap() {
  unsetenv("NBT_TAP_FD");
  TapSeen seen;
  memset(&seen, 0, sizeof(seen));
  pthread_mutex_init(&seen.mutex, NULL);
  Tap::Handlers handlers;
  memset(&handlers, 0, sizeof(handlers));
  handlers.state = tap_state;
  handlers.datagram = tap_datagram;
  handlers.frame = tap_frame;
  handlers.user = &seen;
  Tap none;
  LCHECK(!none.init(handlers) && !none.available());
  int pair[2];
  LCHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
  uint8_t data[NBT_TAP_WIRE_MAX];
  const uint8_t from[4] = {160, 48, 199, 21};
  // Sent before the application reads: the channel keeps it.
  int n = nbt_tap_wire_encode(NBT_TAP_STATE, 2, NBT_TAP_ON, NULL, 0, NULL, 0, data, sizeof(data));
  LCHECK(n == 4 && send(pair[1], data, 4, 0) == 4);
  Tap::Handlers no_copies = handlers;
  no_copies.datagram = NULL;
  no_copies.frame = NULL;
  Tap tap;
  LCHECK(!tap.init(no_copies, pair[0]));
  LCHECK(tap.init(handlers, pair[0]) && tap.available());
  LCHECK(tap_wait(&seen, &seen.states, 1) && seen.on && seen.rule == 2);
  LCHECK(send(pair[1], "\x01\x82", 2, 0) == 2);  // malformed: skipped
  n = nbt_tap_wire_encode(NBT_TAP_DATAGRAM, 1, 0, from, 0xc000,
                          reinterpret_cast<const uint8_t*>("hand"), 4, data, sizeof(data));
  LCHECK(n > 0 && send(pair[1], data, static_cast<size_t>(n), 0) == n);
  LCHECK(tap_wait(&seen, &seen.copies, 1));
  pthread_mutex_lock(&seen.mutex);
  LCHECK(seen.copies == 1 && seen.rule == 1 && !memcmp(seen.source, from, 4) &&
         seen.port == 0xc000 && !strcmp(seen.body, "hand"));
  pthread_mutex_unlock(&seen.mutex);
  uint8_t frame[60];
  memset(frame, 0, sizeof(frame));
  frame[12] = 0x08;
  n = nbt_tap_wire_encode(NBT_TAP_FRAME, 3, 0, NULL, 0, frame, sizeof(frame), data, sizeof(data));
  LCHECK(n == 64 && send(pair[1], data, static_cast<size_t>(n), 0) == n);
  LCHECK(tap_wait(&seen, &seen.frames, 1));
  pthread_mutex_lock(&seen.mutex);
  LCHECK(seen.rule == 3 && seen.frame_size == sizeof(frame));
  pthread_mutex_unlock(&seen.mutex);
  tap.stop();
  LCHECK(!tap.available());
  close(pair[1]);
  pthread_mutex_destroy(&seen.mutex);
}

}  // namespace

/* The car's CarPlay configuration as the head unit writes it (a MINI). */
void test_car_profile() {
  static const char kIni[] =
      "#Coded is: def,1180_480,touch_screen\r\n"
      "[General]\n"
      "  Manufacturer = BMW \n"
      "Model=F56-NBTEvo-0719\n"
      "OEMIconSet=Path:/opt/conn/data/carplay/OEM_MINI.png;Width:120;Height:120\n"
      "[Screen]\n"
      "Width=1180\n"
      "Height=480\n"
      "[Screen]\n"
      "Width=900\n"
      "[Other]\n"
      "Manufacturer=Toyota\n";
  nbt::app::CarProfile p;
  nbt::app::parse_car_profile(kIni, sizeof(kIni) - 1, &p);
  LCHECK(!strcmp(p.coding, "def,1180_480,touch_screen"));
  LCHECK(!strcmp(p.manufacturer, "BMW") && !strcmp(p.model, "F56-NBTEvo-0719"));
  LCHECK(!strcmp(p.logo, "OEM_MINI.png"));
  LCHECK(p.width == 1180 && p.height == 480);
  nbt::app::parse_car_profile("[Screen]\nWidth=99999\nHeight=x\n", 30, &p);
  LCHECK(p.width == 0 && p.height == 0 && !p.manufacturer[0]);

  char path[] = "/tmp/nbt-sdk-carplay-XXXXXX";
  const int fd = mkstemp(path);
  LCHECK(fd >= 0 && write(fd, kIni, sizeof(kIni) - 1) == static_cast<ssize_t>(sizeof(kIni) - 1));
  close(fd);
  LCHECK(nbt::app::read_car_profile(&p, path) && !strcmp(p.path, path) && p.width == 1180);
  unlink(path);
  LCHECK(!nbt::app::read_car_profile(&p, path) && !p.path[0] && !p.manufacturer[0]);
}

int car_link_tests() {
  test_wifi();
  test_spp();
  test_capture();
  test_tap();
  test_car_profile();
  return 5;
}
