/* SPDX-License-Identifier: MPL-2.0 */
/* The module runtime's poll(), recv() and send() (module/runtime/sys_poll.c)
 * on the desktop: the very source, under other names, over a host table
 * whose clock only moves when the runtime sleeps. A wait lasts its timeout,
 * a datagram ends it within a slice and is reported and then read, in order.
 * (tests/module/probe.c checks the same under the car's system, in the VM.) */
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "nbt/host_abi.h"

#define poll nbt_rt_poll
#define recv nbt_rt_recv
#define send nbt_rt_send
#include "../module/runtime/sys_poll.c"
#undef poll
#undef recv
#undef send

/* --- the host: a clock, and datagrams due at a time --- */

static int64_t now_ns, late_ns; /* late_ns: how much longer each sleep lasts */
static unsigned sleeps, yields;

struct datagram {
  int source;
  int64_t due_ns;
  const char* text;
};
static struct datagram queue[8];
static unsigned queued, taken;
static int32_t broken[NBT_BRIDGE_SOURCES]; /* a source's error, when not 0 */
static unsigned sent;

static int64_t h_monotonic_ns(void) { return now_ns; }
static int32_t h_sleep_ns(int64_t ns) {
  now_ns += ns + late_ns;
  ++sleeps;
  return 0;
}
static void h_thread_yield(void) { ++yields; }

static int32_t h_bridge_recv(int32_t source, void* buf, uint32_t len) {
  if (broken[source]) return broken[source];
  for (unsigned i = taken; i < queued; ++i) {
    if (queue[i].source != source) continue;
    if (queue[i].due_ns > now_ns) break; /* in order */
    uint32_t n = (uint32_t)strlen(queue[i].text);
    if (n > len) n = len;
    memcpy(buf, queue[i].text, n);
    queue[i].source = -1;
    while (taken < queued && queue[taken].source == -1) ++taken;
    return (int32_t)n;
  }
  return -NBT_EAGAIN;
}

static int32_t h_bridge_send(int32_t source, const void* buf, uint32_t len) {
  (void)source;
  (void)buf;
  ++sent;
  return (int32_t)len;
}

static nbt_host_v1 table;
const nbt_host_v1* nbt_host = &table;

int nbt_fail(int32_t rc) {
  errno = rc == -NBT_EAGAIN ? EAGAIN : rc == -NBT_EBADF ? EBADF : rc == -NBT_EINVAL ? EINVAL : EIO;
  return -1;
}

static void arrive(int source, int after_ms, const char* text) {
  queue[queued].source = source;
  queue[queued].due_ns = now_ns + (int64_t)after_ms * 1000000;
  queue[queued].text = text;
  ++queued;
}

/* --- the checks --- */

static int failed, checks;
#define CHECK(cond)                                                            \
  do {                                                                         \
    ++checks;                                                                  \
    if (!(cond)) {                                                             \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
      ++failed;                                                                \
    }                                                                          \
  } while (0)

enum { kController = NBT_FD_BRIDGE + NBT_BRIDGE_CONTROLLER, kPad = NBT_FD_BRIDGE + NBT_BRIDGE_GAMEPAD,
       kTouch = NBT_FD_BRIDGE + NBT_BRIDGE_TOUCH, kDiag = NBT_FD_BRIDGE + NBT_BRIDGE_DIAG };

static int64_t ms_since(int64_t start) { return (now_ns - start) / 1000000; }

int main(void) {
  table.abi_major = NBT_HOST_ABI_MAJOR;
  table.abi_minor = NBT_HOST_ABI_MINOR;
  table.size = sizeof(table);
  table.monotonic_ns = h_monotonic_ns;
  table.sleep_ns = h_sleep_ns;
  table.thread_yield = h_thread_yield;
  table.bridge_recv = h_bridge_recv;
  table.bridge_send = h_bridge_send;
  now_ns = 5000000000;
  char buf[64];

  /* Nothing comes: the wait lasts its timeout, whatever the descriptors (it
   * returned after one 10 ms slice: a loop asking for 250 ms ran 25 times). */
  struct pollfd inputs[3] = {{kController, POLLIN, 0}, {kPad, POLLIN, 0}, {kTouch, POLLIN, 0}};
  int64_t start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, 250) == 0 && ms_since(start) == 250);
  CHECK(!inputs[0].revents && !inputs[1].revents && !inputs[2].revents);
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 1, 1000) == 0 && ms_since(start) == 1000);
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, 7) == 0 && ms_since(start) == 7); /* shorter than a slice */
  /* A loop that asks for 33 ms a frame runs 30 times a second, not 100. */
  start = now_ns;
  unsigned frames = 0;
  while (ms_since(start) < 1000) {
    CHECK(nbt_rt_poll(inputs, 3, 33) == 0);
    ++frames;
  }
  CHECK(frames == 31);
  /* Sleeps end late (up to a tick each): the timeout is the clock's, the
   * lateness of ten slices does not add up. */
  late_ns = 1000000;
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, 100) == 0 && ms_since(start) >= 100 && ms_since(start) <= 102);
  late_ns = 0;

  /* Input in the middle of a wait ends it within a slice, is reported for
   * its descriptor alone, and is what recv() then reads. */
  arrive(NBT_BRIDGE_GAMEPAD, 95, "pad");
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, 1000) == 1 && ms_since(start) >= 95 && ms_since(start) <= 105);
  CHECK(!inputs[0].revents && inputs[1].revents == POLLIN && !inputs[2].revents);
  CHECK(nbt_rt_poll(inputs, 3, 1000) == 1 && ms_since(start) <= 105); /* still there: at once */
  CHECK(nbt_rt_recv(kPad, buf, sizeof(buf), 0) == 3 && !memcmp(buf, "pad", 3));
  CHECK(nbt_rt_recv(kPad, buf, sizeof(buf), 0) == -1 && errno == EAGAIN);
  /* Already there: no sleep at all. Two of one source come in their order,
   * the one poll() saw first; two sources are both reported. */
  arrive(NBT_BRIDGE_CONTROLLER, 0, "one");
  arrive(NBT_BRIDGE_CONTROLLER, 0, "two");
  arrive(NBT_BRIDGE_TOUCH, 0, "finger");
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, 500) == 2 && ms_since(start) == 0);
  CHECK(inputs[0].revents == POLLIN && !inputs[1].revents && inputs[2].revents == POLLIN);
  CHECK(nbt_rt_recv(kController, buf, sizeof(buf), 0) == 3 && !memcmp(buf, "one", 3));
  CHECK(nbt_rt_recv(kController, buf, sizeof(buf), 0) == 3 && !memcmp(buf, "two", 3));
  CHECK(nbt_rt_recv(kController, buf, sizeof(buf), 0) == -1 && errno == EAGAIN);
  /* A datagram kept by poll() is cut to the reader's room, as any. */
  CHECK(nbt_rt_recv(kTouch, buf, 3, 0) == 3 && !memcmp(buf, "fin", 3));
  CHECK(nbt_rt_recv(kTouch, buf, sizeof(buf), 0) == -1 && errno == EAGAIN);
  /* Only what was asked for is looked at: the pad's stays with the host. */
  arrive(NBT_BRIDGE_GAMEPAD, 0, "kept");
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 1, 40) == 0 && ms_since(start) == 40);
  CHECK(nbt_rt_recv(kPad, buf, sizeof(buf), 0) == 4);

  /* Timeout 0: one look, no sleep. */
  start = now_ns;
  sleeps = 0;
  CHECK(nbt_rt_poll(inputs, 3, 0) == 0 && ms_since(start) == 0 && sleeps == 0);
  arrive(NBT_BRIDGE_CONTROLLER, 0, "now");
  CHECK(nbt_rt_poll(inputs, 3, 0) == 1 && inputs[0].revents == POLLIN && sleeps == 0);
  CHECK(nbt_rt_recv(kController, buf, sizeof(buf), 0) == 3);

  /* A negative timeout waits for input however long; with nothing to wait
   * on it would never return: EINVAL. No descriptor: the timeout, slept. */
  arrive(NBT_BRIDGE_CONTROLLER, 2500, "late");
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, -1) == 1 && ms_since(start) >= 2500 && ms_since(start) <= 2510);
  CHECK(nbt_rt_recv(kController, buf, sizeof(buf), 0) == 4);
  errno = 0;
  CHECK(nbt_rt_poll(NULL, 0, -1) == -1 && errno == EINVAL);
  struct pollfd file = {5, POLLIN, 0};
  errno = 0;
  CHECK(nbt_rt_poll(&file, 1, -1) == -1 && errno == EINVAL);
  start = now_ns;
  CHECK(nbt_rt_poll(NULL, 0, 30) == 0 && ms_since(start) == 30);
  start = now_ns;
  CHECK(nbt_rt_poll(&file, 1, 30) == 0 && ms_since(start) == 30 && !file.revents);

  /* A diagnostic answer is looked for every 2 ms. */
  struct pollfd diag = {kDiag, POLLIN, 0};
  arrive(NBT_BRIDGE_DIAG, 3, "answer");
  start = now_ns;
  CHECK(nbt_rt_poll(&diag, 1, 100) == 1 && ms_since(start) >= 3 && ms_since(start) <= 4);
  CHECK(nbt_rt_recv(kDiag, buf, sizeof(buf), 0) == 6);
  start = now_ns;
  CHECK(nbt_rt_poll(&diag, 1, 100) == 0 && ms_since(start) == 100);

  /* Never waits to send; an input not granted, and one that fails, are
   * told at once (their recv() fails the same). */
  struct pollfd out = {kDiag, POLLOUT, 0};
  start = now_ns;
  CHECK(nbt_rt_poll(&out, 1, 100) == 1 && out.revents == POLLOUT && ms_since(start) == 0);
  CHECK(nbt_rt_send(kDiag, "q", 1, 0) == 1 && sent == 1);
  broken[NBT_BRIDGE_GAMEPAD] = -NBT_EBADF;
  broken[NBT_BRIDGE_TOUCH] = -NBT_EIO;
  start = now_ns;
  CHECK(nbt_rt_poll(inputs, 3, 100) == 2 && ms_since(start) == 0);
  CHECK(!inputs[0].revents && inputs[1].revents == POLLNVAL && inputs[2].revents == POLLERR);
  CHECK(nbt_rt_recv(kPad, buf, sizeof(buf), 0) == -1 && errno == EBADF);
  CHECK(nbt_rt_recv(5, buf, sizeof(buf), 0) == -1 && errno == EBADF);

  if (failed) {
    fprintf(stderr, "module-poll: %d of %d checks FAILED\n", failed, checks);
    return 1;
  }
  printf("module-poll: %d checks, 0 failed\n", checks);
  return 0;
}
