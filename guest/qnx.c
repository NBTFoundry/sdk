/* SPDX-License-Identifier: MPL-2.0 */
/* Mode B guest on QNX: time, memory, the runner's channel and exit, with
 * kernel calls and memory-manager messages (qnx_kernel.h); threads and
 * waiting are in qnx_sync.c (guest.h). */
#include <stddef.h>
#include <string.h>

#include "guest.h"
#include "qnx_kernel.h"

static int runner_coid = -1;

int32_t guest_qnx_error(int qnx_errno) {
  switch (qnx_errno) {
    case QK_EINTR: return -NBT_EINTR;
    case QK_EAGAIN: return -NBT_EAGAIN;
    case QK_ENOMEM: return -NBT_ENOMEM;
    case QK_EINVAL: return -NBT_EINVAL;
    case QK_ETIMEDOUT: return -NBT_ETIMEDOUT;
    default: return -NBT_EIO;
  }
}

/* --- time --- */

static int64_t clock_ns(int id) {
  uint64_t ns = 0;
  qk_clock_time(id, NULL, &ns);
  return (int64_t)ns;
}
int64_t guest_qnx_monotonic_ns(void) { return clock_ns(QK_CLOCK_MONOTONIC); }
static int64_t g_realtime_ns(void) { return clock_ns(QK_CLOCK_REALTIME); }

static int32_t g_sleep_ns(int64_t ns) {
  if (ns <= 0) return 0;
  uint64_t t = (uint64_t)ns;
  int rc = qk_timer_timeout(QK_CLOCK_MONOTONIC, QK_TIMEOUT_NANOSLEEP, NULL, &t, NULL);
  if (rc >= 0 || rc == -QK_ETIMEDOUT) return 0;
  return guest_qnx_error(-rc);
}

/* --- memory: messages to the process manager --- */

static uint32_t qnx_prot(int32_t p) {
  return (p & NBT_PROT_READ ? QK_PROT_READ : 0) | (p & NBT_PROT_WRITE ? QK_PROT_WRITE : 0) |
         (p & NBT_PROT_EXEC ? QK_PROT_EXEC : 0);
}

static void* map(uintptr_t addr, uint32_t len, uint32_t prot, uint32_t flags, int fd) {
  struct qk_mem_map m;
  struct qk_mem_map_reply r;
  memset(&m, 0, sizeof(m));
  m.type = QK_MEM_MAP;
  m.addr = addr;
  m.len = len;
  m.prot = prot;
  m.flags = flags;
  m.fd = fd;
  if (qk_msg_sendvnc(QK_SYSMGR_COID, &m, -(int)sizeof(m), &r, -(int)sizeof(r)) < 0) return NULL;
  return (void*)(uintptr_t)r.addr;
}

static int32_t mem_ctrl(uint16_t subtype, void* addr, uint32_t len, int32_t flags) {
  struct qk_mem_ctrl m;
  memset(&m, 0, sizeof(m));
  m.type = QK_MEM_CTRL;
  m.subtype = subtype;
  m.flags = flags;
  m.addr = (uintptr_t)addr;
  m.len = len;
  int rc = qk_msg_sendvnc(QK_SYSMGR_COID, &m, -(int)sizeof(m), NULL, 0);
  return rc < 0 ? guest_qnx_error(-rc) : 0;
}

static void* g_mem_map(uint32_t len, int32_t prot, int32_t flags) {
  return map(0, len, qnx_prot(prot), QK_MAP_PRIVATE | QK_MAP_ANON | (flags & NBT_MAP_LAZY ? QK_MAP_LAZY : 0),
             QK_NOFD);
}
static int32_t g_mem_unmap(void* addr, uint32_t len) { return mem_ctrl(QK_MEM_CTRL_UNMAP, addr, len, 0); }
static int32_t g_mem_protect(void* addr, uint32_t len, int32_t prot) {
  return mem_ctrl(QK_MEM_CTRL_PROTECT, addr, len, (int32_t)qnx_prot(prot));
}
static int32_t g_icache_flush(void* addr, uint32_t len) {
  return mem_ctrl(QK_MEM_CTRL_SYNC, addr, len, QK_MS_INVALIDATE_ICACHE);
}

static void g_exit_process(int32_t status) __attribute__((noreturn));
static void g_exit_process(int32_t status) {
  qk_thread_destroy(-1, -1, (void*)(intptr_t)status);
  for (;;) {
  }
}

/* --- the runner --- */

static int g_connect(void) {
  uint32_t ch[2];
  const char* spec = guest_getenv("NBT_GUEST_CHANNEL");
  if (!spec || !guest_parse_numbers(spec, ch, 2)) return 120;
  runner_coid = qk_connect_attach(0, (int)ch[0], (int)ch[1], QK_SIDE_CHANNEL, 0);
  return runner_coid < 0 ? 121 : 0;
}

static int g_call(const struct guest_buffer send[3], nbt_guest_rep* rep, void* out, uint32_t out_len) {
  const struct qk_iov msg[3] = {
      {send[0].base, send[0].len}, {send[1].base, send[1].len}, {send[2].base, send[2].len}};
  struct qk_iov recv[2] = {{rep, sizeof(*rep)}, {out, out_len}};
  return qk_msg_sendv(runner_coid, msg, 3, recv, out ? 2 : 1) < 0 ? -1 : 0;
}

static void* g_map_shared(uintptr_t addr, uint32_t len, int fd, int fixed) {
  return map(addr, len, QK_PROT_READ | QK_PROT_WRITE, QK_MAP_SHARED | (fixed ? QK_MAP_FIXED : 0), fd);
}

const struct guest_kernel guest_qnx = {g_connect, g_call, g_map_shared};

void guest_qnx_fill(nbt_host_v1* h) {
  const uint8_t* const* cpupage = (const uint8_t* const*)qk_cpupage_get(QK_CPUPAGE_ADDR);
  guest_qnx_sync_init(*(const int32_t*)(const void*)(qk_tls(cpupage) + QK_TLS_PID_OFFSET), cpupage);
  h->monotonic_ns = guest_qnx_monotonic_ns;
  h->realtime_ns = g_realtime_ns;
  h->sleep_ns = g_sleep_ns;
  h->mem_map = g_mem_map;
  h->mem_unmap = g_mem_unmap;
  h->mem_protect = g_mem_protect;
  h->icache_flush = g_icache_flush;
  h->exit_process = g_exit_process;
  guest_qnx_sync_fill(h);
}
