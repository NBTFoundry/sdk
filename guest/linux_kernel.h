/* SPDX-License-Identifier: MPL-2.0 */
/* The few Linux system calls a Mode B guest uses, from the kernel's published
 * ARM EABI (call number in r7, arguments in r0-r5, "svc #0", the result or
 * minus the errno value in r0). No C library of the head unit is used. */
#ifndef NBT_GUEST_LINUX_KERNEL_H
#define NBT_GUEST_LINUX_KERNEL_H

#include <stdint.h>

enum {
  LK_EXIT = 1,
  LK_MUNMAP = 91,
  LK_CLONE = 120,
  LK_MPROTECT = 125,
  LK_SCHED_YIELD = 158,
  LK_MMAP2 = 192,
  LK_FUTEX = 240,
  LK_EXIT_GROUP = 248,
  LK_SET_TID_ADDRESS = 256,
  LK_CLOCK_GETTIME = 263,
  LK_CLOCK_NANOSLEEP = 265,
  LK_SENDMSG = 296,
  LK_RECVMSG = 297,
  LK_ARM_CACHEFLUSH = 0xf0002,
  LK_ARM_SET_TLS = 0xf0005
};

/* errno values: host_abi.h's NBT_E* are the same numbers. */
enum { LK_EINTR = 4, LK_EAGAIN = 11, LK_ETIMEDOUT = 110 };

enum { LK_CLOCK_REALTIME = 0, LK_CLOCK_MONOTONIC = 1 };
enum { LK_PROT_READ = 1, LK_PROT_WRITE = 2 }; /* as NBT_PROT_* */
enum { LK_MAP_SHARED = 0x01, LK_MAP_PRIVATE = 0x02, LK_MAP_FIXED = 0x10, LK_MAP_ANONYMOUS = 0x20 };
enum { LK_FUTEX_WAIT_PRIVATE = 128, LK_FUTEX_WAKE_PRIVATE = 129, LK_FUTEX_WAIT = 0 };
enum { LK_MSG_NOSIGNAL = 0x4000 };
/* A thread of this process: memory, files and signal handlers shared, its own
 * thread pointer, its id written before it runs and cleared (with a wake) once
 * it is gone. */
enum { LK_CLONE_THREAD_FLAGS = 0x100 | 0x200 | 0x400 | 0x800 | 0x10000 | 0x40000 | 0x80000 | 0x100000 | 0x200000 };

struct lk_timespec {
  int32_t sec;
  int32_t nsec;
};
struct lk_iov {
  const void* base;
  uint32_t len;
};
struct lk_msghdr {
  void* name;
  uint32_t namelen;
  struct lk_iov* iov;
  uint32_t iovlen;
  void* control;
  uint32_t controllen;
  uint32_t flags;
};

/* linux_calls.S */
int32_t lk_call(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t number);
/* clone: the thread starts with entry(thread) on the stack ending at
 * `stack_top`, its thread pointer `thread`; its id goes to *tid. */
int32_t lk_thread(uint32_t flags, void* stack_top, volatile int32_t* tid, void* thread, void (*entry)(void*));
/* Unmaps the running thread's own stack and ends the thread. */
void lk_exit_unmap(void* stack, uint32_t len) __attribute__((noreturn));

static inline void* lk_thread_pointer(void) {
  void* p;
  __asm__("mrc p15, 0, %0, c13, c0, 3" : "=r"(p));
  return p;
}

#endif
