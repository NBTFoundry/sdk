/* SPDX-License-Identifier: MPL-2.0 */
/* Mode B guest on Linux (ARM): time, memory, threads, waiting, the runner's
 * socket and exit, with system calls alone (linux_kernel.h, guest.h). */
#include <stddef.h>
#include <string.h>

#include "guest.h"
#include "linux_kernel.h"

#define U(x) ((uint32_t)(uintptr_t)(x))
#define CALL0(n) lk_call(0, 0, 0, 0, 0, 0, (n))
#define CALL3(n, a, b, c) lk_call(U(a), U(b), U(c), 0, 0, 0, (n))
#define CALL4(n, a, b, c, d) lk_call(U(a), U(b), U(c), U(d), 0, 0, (n))

/* The kernel's error numbers are the host ABI's. */
static int32_t result(int32_t rc) { return rc < 0 ? rc : 0; }

/* --- time --- */

static int64_t clock_ns(int id) {
  struct lk_timespec t = {0, 0};
  CALL3(LK_CLOCK_GETTIME, id, &t, 0);
  return (int64_t)t.sec * 1000000000 + t.nsec;
}
static int64_t g_monotonic_ns(void) { return clock_ns(LK_CLOCK_MONOTONIC); }
static int64_t g_realtime_ns(void) { return clock_ns(LK_CLOCK_REALTIME); }

static struct lk_timespec timespec_of(int64_t ns) {
  const int64_t sec = ns / 1000000000;
  const struct lk_timespec t = {sec > INT32_MAX ? INT32_MAX : (int32_t)sec, (int32_t)(ns % 1000000000)};
  return t;
}

static int32_t g_sleep_ns(int64_t ns) {
  if (ns <= 0) return 0;
  struct lk_timespec t = timespec_of(ns);
  int32_t rc;
  do {
    rc = CALL4(LK_CLOCK_NANOSLEEP, LK_CLOCK_MONOTONIC, 0, &t, &t); /* what is left, when interrupted */
  } while (rc == -LK_EINTR);
  return result(rc);
}

/* --- memory --- */

static void* map(uintptr_t addr, uint32_t len, uint32_t prot, uint32_t flags, int fd) {
  const int32_t p = lk_call(addr, len, prot, flags, U(fd), 0, LK_MMAP2);
  return (uint32_t)p >= (uint32_t)-4095 ? NULL : (void*)(uintptr_t)(uint32_t)p;
}
/* Pages are committed on first use, whatever NBT_MAP_LAZY says. */
static void* g_mem_map(uint32_t len, int32_t prot, int32_t flags) {
  (void)flags;
  return map(0, len, (uint32_t)prot & 7u, LK_MAP_PRIVATE | LK_MAP_ANONYMOUS, -1);
}
static int32_t g_mem_unmap(void* addr, uint32_t len) { return result(CALL3(LK_MUNMAP, addr, len, 0)); }
static int32_t g_mem_protect(void* addr, uint32_t len, int32_t prot) {
  return result(CALL3(LK_MPROTECT, addr, len, prot & 7));
}
static int32_t g_icache_flush(void* addr, uint32_t len) {
  return result(CALL3(LK_ARM_CACHEFLUSH, addr, U(addr) + len, 0));
}

/* --- waiting: the kernel's futexes --- */

static int32_t g_wait(volatile uint32_t* addr, uint32_t expected, int64_t timeout_ns) {
  struct lk_timespec t;
  if (timeout_ns >= 0) t = timespec_of(timeout_ns);
  const int32_t rc = CALL4(LK_FUTEX, addr, LK_FUTEX_WAIT_PRIVATE, expected, timeout_ns >= 0 ? &t : NULL);
  return rc == -LK_EAGAIN ? -NBT_EAGAIN : rc == -LK_ETIMEDOUT ? -NBT_ETIMEDOUT : 0;
}
static int32_t g_wake(volatile uint32_t* addr, int32_t count) {
  const int32_t rc = CALL3(LK_FUTEX, addr, LK_FUTEX_WAKE_PRIVATE, count < 0 ? INT32_MAX : count);
  return rc < 0 ? 0 : rc;
}

/* 0 free, 1 held, 2 held with waiters. */
static void lock(volatile uint32_t* l) {
  uint32_t seen = 0;
  if (__atomic_compare_exchange_n(l, &seen, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
  while (XCHG(l, 2)) g_wait(l, 2, -1);
}
static void unlock(volatile uint32_t* l) {
  if (XCHG(l, 0) == 2) g_wake(l, 1);
}

/* --- threads: the thread pointer is the thread's entry here --- */

#define MAX_THREADS 256
#define MIN_STACK 65536u
#define GUARD 4096u

enum { FREE = 0, JOINABLE, DETACHED, ENDED };
struct guest_thread {
  void* word;               /* thread_word_get/set */
  volatile int32_t tid;     /* the kernel's: 0 once it is gone */
  volatile uint32_t state;
  void* stack;              /* its mapping, the guard page included */
  uint32_t stack_len;
  void* (*fn)(void*);
  void* arg;
  void* result;
};
static struct guest_thread threads[MAX_THREADS + 1]; /* 0: the main thread */

static struct guest_thread* self(void) { return (struct guest_thread*)lk_thread_pointer(); }

static int change(struct guest_thread* t, uint32_t from, uint32_t to) {
  return __atomic_compare_exchange_n(&t->state, &from, to, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void thread_main(void* arg) {
  struct guest_thread* t = (struct guest_thread*)arg;
  t->result = t->fn(t->arg);
  if (change(t, JOINABLE, ENDED)) {
    for (;;) CALL3(LK_EXIT, 0, 0, 0); /* the kernel clears tid and wakes the joiner */
  }
  /* Detached: the entry is free before the thread ends, so the kernel must
   * not write to it any more. */
  void* stack = t->stack;
  const uint32_t len = t->stack_len;
  CALL3(LK_SET_TID_ADDRESS, 0, 0, 0);
  STORE(&t->state, FREE);
  lk_exit_unmap(stack, len);
}

static int32_t g_thread_create(uintptr_t* handle, void* (*fn)(void*), void* arg, uint32_t stack_size) {
  int i = 1;
  while (i <= MAX_THREADS && !change(&threads[i], FREE, JOINABLE)) ++i;
  if (i > MAX_THREADS) return -NBT_EAGAIN;
  struct guest_thread* t = &threads[i];
  if (stack_size < MIN_STACK) stack_size = MIN_STACK;
  t->stack_len = ((stack_size + 4095u) & ~4095u) + GUARD;
  t->stack = map(0, t->stack_len, LK_PROT_READ | LK_PROT_WRITE, LK_MAP_PRIVATE | LK_MAP_ANONYMOUS, -1);
  if (!t->stack) {
    STORE(&t->state, FREE);
    return -NBT_ENOMEM;
  }
  g_mem_protect(t->stack, GUARD, 0);
  t->word = NULL;
  t->result = NULL;
  t->fn = fn;
  t->arg = arg;
  const int32_t rc = lk_thread(LK_CLONE_THREAD_FLAGS, (uint8_t*)t->stack + t->stack_len, &t->tid, t, thread_main);
  if (rc < 0) {
    g_mem_unmap(t->stack, t->stack_len);
    STORE(&t->state, FREE);
    return rc;
  }
  *handle = (uintptr_t)i;
  return 0;
}

static struct guest_thread* thread_of(uintptr_t handle) {
  return handle >= 1 && handle <= MAX_THREADS ? &threads[handle] : NULL;
}

static int32_t g_thread_join(uintptr_t handle, void** result_out) {
  struct guest_thread* t = thread_of(handle);
  if (!t || t == self()) return -NBT_EINVAL;
  for (int32_t tid; (tid = LOAD(&t->tid)) != 0;) {
    /* The kernel's own wake at a thread's end is not a private one. */
    CALL4(LK_FUTEX, &t->tid, LK_FUTEX_WAIT, tid, 0);
  }
  if (result_out) *result_out = t->result;
  g_mem_unmap(t->stack, t->stack_len);
  STORE(&t->state, FREE);
  return 0;
}

static int32_t g_thread_detach(uintptr_t handle) {
  struct guest_thread* t = thread_of(handle);
  if (!t) return -NBT_EINVAL;
  return change(t, JOINABLE, DETACHED) ? 0 : g_thread_join(handle, NULL);
}

static void g_thread_yield(void) { CALL0(LK_SCHED_YIELD); }
static void* g_thread_word_get(void) { return self()->word; }
static void g_thread_word_set(void* value) { self()->word = value; }

/* --- the runner --- */

static int runner_socket = -1;
static volatile uint32_t runner_lock;

static int g_connect(void) {
  uint32_t fd;
  if (!guest_parse_numbers(guest_getenv("NBT_GUEST_SOCKET"), &fd, 1)) return 120;
  runner_socket = (int)fd;
  return 0;
}

static int32_t transfer(uint32_t call, struct lk_iov* iov, uint32_t count) {
  struct lk_msghdr m;
  memset(&m, 0, sizeof(m));
  m.iov = iov;
  m.iovlen = count;
  int32_t rc;
  do {
    rc = CALL3(call, runner_socket, &m, LK_MSG_NOSIGNAL);
  } while (rc == -LK_EINTR);
  return rc;
}

static int g_call(const struct guest_buffer send[3], nbt_guest_rep* rep, void* out, uint32_t out_len) {
  struct lk_iov msg[3] = {{send[0].base, send[0].len}, {send[1].base, send[1].len}, {send[2].base, send[2].len}};
  struct lk_iov answer[2] = {{rep, sizeof(*rep)}, {out, out_len}};
  lock(&runner_lock);
  int32_t rc = transfer(LK_SENDMSG, msg, 3);
  if (rc >= 0) rc = transfer(LK_RECVMSG, answer, out ? 2 : 1);
  unlock(&runner_lock);
  return rc < (int32_t)sizeof(*rep) ? -1 : 0;
}

static void* g_map_shared(uintptr_t addr, uint32_t len, int fd, int fixed) {
  return map(addr, len, LK_PROT_READ | LK_PROT_WRITE, LK_MAP_SHARED | (fixed ? LK_MAP_FIXED : 0), fd);
}

const struct guest_kernel guest_linux = {g_connect, g_call, g_map_shared};

static void g_exit_process(int32_t status) {
  for (;;) CALL3(LK_EXIT_GROUP, status, 0, 0);
}

void guest_linux_fill(nbt_host_v1* h) {
  threads[0].state = JOINABLE;
  CALL3(LK_ARM_SET_TLS, &threads[0], 0, 0);
  h->monotonic_ns = g_monotonic_ns;
  h->realtime_ns = g_realtime_ns;
  h->sleep_ns = g_sleep_ns;
  h->mem_map = g_mem_map;
  h->mem_unmap = g_mem_unmap;
  h->mem_protect = g_mem_protect;
  h->icache_flush = g_icache_flush;
  h->exit_process = g_exit_process;
  h->thread_create = g_thread_create;
  h->thread_join = g_thread_join;
  h->thread_detach = g_thread_detach;
  h->thread_yield = g_thread_yield;
  h->thread_word_get = g_thread_word_get;
  h->thread_word_set = g_thread_word_set;
  h->wait = g_wait;
  h->wake = g_wake;
}
