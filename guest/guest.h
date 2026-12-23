/* SPDX-License-Identifier: MPL-2.0 */
/* The parts of the Mode B guest runtime (guest/), which implements the host
 * ABI (include/nbt/host_abi.h) inside a static process:
 *   host.c   start-up, environment, the host table
 *   qnx.c, qnx_sync.c   QNX: time, memory, threads, waiting, the runner's
 *            channel
 *   linux.c  the same on Linux (ARM)
 *   rpc.c    requests to the runner (include/nbt/guest_proto.h): output,
 *            files, randomness, application services
 *   media.c  video, GL (gl_stream.c) and audio through the shared arena
 * Each part fills its members of the host table. */
#ifndef NBT_GUEST_GUEST_H
#define NBT_GUEST_GUEST_H

#include <stdint.h>

#include "nbt/guest_proto.h"
#include "nbt/host_abi.h"

#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define XCHG(p, v) __atomic_exchange_n((p), (v), __ATOMIC_ACQ_REL)

/* host.c */
extern volatile uint32_t* guest_arena; /* NULL when the runner shares none */
extern nbt_host_v1 guest_host;
const char* guest_getenv(const char* name); /* NBT_* only */
/* Parses "<n>/<n>[/<n>]" (decimal, or hex with 0x). */
int guest_parse_numbers(const char* text, uint32_t* out, int count);

/* What a system does besides its members of the host table. */
struct guest_buffer {
  const void* base;
  uint32_t len;
};
struct guest_kernel {
  /* Reaches the runner the environment names: 0, or the exit status. */
  int (*connect)(void);
  /* One request in three parts and its answer: 0, or -1 without a runner. */
  int (*call)(const struct guest_buffer send[3], nbt_guest_rep* rep, void* out, uint32_t out_len);
  /* Shared, read-write: at `addr` when the range is free (fixed: whatever is
   * there), else elsewhere; NULL when it cannot. */
  void* (*map_shared)(uintptr_t addr, uint32_t len, int fd, int fixed);
};
extern const struct guest_kernel* guest_kernel; /* the running system's */

/* qnx.c, qnx_sync.c */
extern const struct guest_kernel guest_qnx;
void guest_qnx_fill(nbt_host_v1* host);
int32_t guest_qnx_error(int qnx_errno); /* as -NBT_E* */
int64_t guest_qnx_monotonic_ns(void);
void guest_qnx_sync_init(int pid, const uint8_t* const* cpupage);
void guest_qnx_sync_fill(nbt_host_v1* host);

/* linux.c */
extern const struct guest_kernel guest_linux;
void guest_linux_fill(nbt_host_v1* host);

/* rpc.c. A request: integer arguments, one payload in, the output back. */
void guest_rpc_fill(nbt_host_v1* host);
int64_t guest_call(uint16_t op, int32_t a, int32_t b, const void* in, uint32_t in_len, void* out, uint32_t out_len);
int32_t guest_write_output(int32_t fd, const void* buf, uint32_t len);

/* media.c */
void guest_media_fill(nbt_host_v1* host);

#endif
