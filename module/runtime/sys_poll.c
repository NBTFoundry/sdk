/* SPDX-License-Identifier: MPL-2.0 */
/* The bridge's datagrams (pseudo descriptors, see nbt_module.h): recv, send
 * and the wait for them, poll. The only descriptors a module can wait on.
 *
 * The host tells no readiness and cannot be asked to wait: bridge input is
 * read without waiting (bridge_recv), and reading takes the datagram. So
 * poll() looks every slice by reading: a datagram it finds is kept here, one
 * per source, reported in revents and handed to the next recv() on that
 * descriptor, before anything newer. What callers may rely on:
 *
 *  - poll() returns when a descriptor asked for POLLIN has a datagram
 *    (at once when one waits already, else within a slice of its arrival:
 *    kPollSliceMs, kPollDiagMs with the diagnostic channel among them, where
 *    many answers are waited for in a second, each after the last), or when
 *    its timeout has passed, and not before: a loop that asks for 250 ms
 *    sleeps 250 ms. revents and the count returned are POSIX's.
 *  - timeout 0 looks once and returns. A negative timeout waits until there
 *    is input; with no bridge descriptor to wait on it would never return and
 *    fails with EINVAL.
 *  - POLLOUT is always ready: send() never waits (EAGAIN when the queue is
 *    full). An input that was not granted reports POLLNVAL, one whose read
 *    fails POLLERR, both at once, as a closed descriptor would.
 *  - Descriptors that are not the bridge's (files) are never reported: a
 *    wait on those alone sleeps its whole timeout.
 *  - Nothing interrupts the wait: a module has no signals. Stop and show
 *    requests come through the runner (Lifecycle), so a loop that must see
 *    them soon keeps its timeouts short (nbt::ui::Window::wait looks
 *    every 50 ms).
 */
#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>

#include "nbt_module.h"

enum { kPollSliceMs = 10, kPollDiagMs = 2 };
/* The longest datagram of any source (NBT_DIAG_WIRE_MAX; a guest's
 * bridge_recv carries no more). */
enum { kPeekMax = 4096 };
#define NBT_BRIDGE_SOURCES (NBT_BRIDGE_HUD + 1)

/* A datagram poll() found, until recv() takes it. */
static struct {
  int held;
  uint32_t size;
  unsigned char data[kPeekMax];
} peeked[NBT_BRIDGE_SOURCES];
static volatile unsigned char peek_lock; /* poll and recv may be on two threads */

static void lock(void) {
  while (__atomic_test_and_set(&peek_lock, __ATOMIC_ACQUIRE)) nbt_host->thread_yield();
}

static void unlock(void) { __atomic_clear(&peek_lock, __ATOMIC_RELEASE); }

ssize_t recv(int fd, void* buf, size_t len, int flags) {
  (void)flags; /* always non-blocking */
  if (!NBT_FD_IS_BRIDGE(fd) || !NBT_HAS(bridge_recv)) return nbt_fail(-NBT_EBADF);
  const int source = fd - NBT_FD_BRIDGE;
  int32_t rc;
  lock();
  if (peeked[source].held) { /* a datagram: cut to the caller's room, as any */
    rc = (int32_t)(peeked[source].size < len ? peeked[source].size : len);
    memcpy(buf, peeked[source].data, (size_t)rc);
    peeked[source].held = 0;
  } else {
    rc = nbt_host->bridge_recv(source, buf, (uint32_t)len);
  }
  unlock();
  return rc < 0 ? nbt_fail(rc) : rc;
}

ssize_t send(int fd, const void* buf, size_t len, int flags) {
  (void)flags; /* always non-blocking */
  if (!NBT_FD_IS_BRIDGE(fd) || !NBT_HAS(bridge_send)) return nbt_fail(-NBT_EBADF);
  int32_t rc = nbt_host->bridge_send(fd - NBT_FD_BRIDGE, buf, (uint32_t)len);
  return rc < 0 ? nbt_fail(rc) : rc;
}

/* POLLIN, POLLNVAL or POLLERR for a bridge source, or 0: nothing yet. */
static short look(int source) {
  short found = 0;
  if (!NBT_HAS(bridge_recv)) return POLLNVAL;
  lock();
  if (peeked[source].held) {
    found = POLLIN;
  } else {
    const int32_t rc = nbt_host->bridge_recv(source, peeked[source].data, kPeekMax);
    if (rc >= 0) {
      peeked[source].held = 1;
      peeked[source].size = (uint32_t)rc;
      found = POLLIN;
    } else if (rc != -NBT_EAGAIN) {
      found = rc == -NBT_EBADF ? POLLNVAL : POLLERR;
    }
  }
  unlock();
  return found;
}

/* Fills revents; how many descriptors have something. */
static int look_all(struct pollfd* fds, nfds_t nfds) {
  int ready = 0;
  for (nfds_t i = 0; i < nfds; ++i) {
    fds[i].revents = 0;
    if (!NBT_FD_IS_BRIDGE(fds[i].fd)) continue;
    if (fds[i].events & POLLOUT) fds[i].revents |= POLLOUT;
    if (fds[i].events & POLLIN) fds[i].revents |= look(fds[i].fd - NBT_FD_BRIDGE);
    if (fds[i].revents) ++ready;
  }
  return ready;
}

int poll(struct pollfd* fds, nfds_t nfds, int timeout) {
  int bridge = 0;
  int slice = kPollSliceMs;
  for (nfds_t i = 0; i < nfds; ++i) {
    if (NBT_FD_IS_BRIDGE(fds[i].fd)) bridge = 1;
    if (fds[i].fd == NBT_FD_BRIDGE + NBT_BRIDGE_DIAG) slice = kPollDiagMs;
  }
  int ready = look_all(fds, nfds);
  if (ready || timeout == 0) return ready;
  if (!bridge) {
    if (timeout < 0) return nbt_fail(-NBT_EINVAL); /* would never return */
    const int32_t rc = nbt_host->sleep_ns((int64_t)timeout * 1000000);
    return rc < 0 ? nbt_fail(rc) : 0;
  }
  /* By the clock, not by counting slices: a sleep ends up to a tick late. */
  const int64_t slice_ns = (int64_t)slice * 1000000;
  const int64_t end = nbt_host->monotonic_ns() + (int64_t)timeout * 1000000;
  for (;;) {
    int64_t left = slice_ns;
    if (timeout > 0) {
      left = end - nbt_host->monotonic_ns();
      if (left <= 0) return 0;
      if (left > slice_ns) left = slice_ns;
    }
    const int32_t rc = nbt_host->sleep_ns(left);
    if (rc < 0) return nbt_fail(rc);
    ready = look_all(fds, nfds);
    if (ready) return ready;
  }
}
