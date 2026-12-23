/* SPDX-License-Identifier: MPL-2.0 */
/* Mode B guest: the host ABI (include/nbt/host_abi.h) implemented inside a
 * static process with kernel calls and requests to the runner
 * (include/nbt/guest_proto.h). No library or header of the head unit's
 * system is used, so the guest can carry GPL code: it is a separate program
 * that talks to the runner through messages and shared memory. The same file
 * starts on QNX and, on ARM, on Linux: the runner's environment tells which.
 * This part: start-up, environment and the host table (the others: guest.h).
 *
 * Nothing here may touch errno before the module runtime has the host table
 * (errno is thread-local, and thread-local storage goes through this table). */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "guest.h"

int32_t nbt_module_v1(const nbt_host_v1* host, int32_t argc, char** argv);
void nbt_guest_start(int argc, char** argv, char** envp) __attribute__((noreturn, used));

volatile uint32_t* guest_arena;
static char** guest_env;

/* --- environment --- */

const char* guest_getenv(const char* name) {
  if (!name || strncmp(name, "NBT_", 4) != 0 || !guest_env) return NULL;
  size_t n = strlen(name);
  for (char** e = guest_env; *e; ++e) {
    if (strncmp(*e, name, n) == 0 && (*e)[n] == '=') return *e + n + 1;
  }
  return NULL;
}

/* --- ABI self-test (same arithmetic as the runner's) --- */

static double NBT_HOST_CALL g_abi_test_mix(int32_t a, double b, float c, int64_t d, float e) {
  return (double)a + b * 2.0 + (double)c * 3.0 + (double)d + (double)e * 5.0;
}
static double NBT_HOST_CALL g_abi_test_callback(double (NBT_HOST_CALL *fn)(float, double, int64_t, int32_t)) {
  return fn(1.5f, 2.25, (int64_t)3 << 33, -9);
}

nbt_host_v1 guest_host = {
    .abi_major = NBT_HOST_ABI_MAJOR,
    .abi_minor = NBT_HOST_ABI_MINOR,
    .size = sizeof(nbt_host_v1),
    .get_env = guest_getenv,
    .abi_test_mix = g_abi_test_mix,
    .abi_test_callback = g_abi_test_callback,
};
const struct guest_kernel* guest_kernel;

/* --- start-up --- */

static void guest_exit(int32_t status) __attribute__((noreturn));
static void guest_exit(int32_t status) {
  guest_host.exit_process(status);
  for (;;) {
  }
}

/* Parses "<n>/<n>[/<n>]" (decimal, or hex with 0x). */
int guest_parse_numbers(const char* s, uint32_t* out, int count) {
  for (int i = 0; i < count; ++i) {
    if (!s || !*s) return 0;
    uint32_t v = 0, base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
      base = 16;
      s += 2;
    }
    const char* start = s;
    for (;; ++s) {
      uint32_t d;
      if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
      else if (base == 16 && *s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
      else if (base == 16 && *s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
      else break;
      v = v * base + d;
    }
    if (s == start) return 0;
    out[i] = v;
    if (i + 1 < count) {
      if (*s != '/') return 0;
      ++s;
    }
  }
  return 1;
}

static void say(const char* text) { guest_write_output(2, text, (uint32_t)strlen(text)); }

static void put_hex(char* out, uint32_t v) {
  for (int i = 0; i < 8; ++i) out[i] = "0123456789abcdef"[(v >> (28 - 4 * i)) & 15];
}

/* Maps the runner's arena at the runner's address, checks its magic and
 * protocol version, and answers. */
static int map_arena(void) {
  uint32_t v[3];
  const char* spec = guest_getenv("NBT_GUEST_ARENA");
  if (!spec) return 1; /* optional */
  if (!guest_parse_numbers(spec, v, 3) || v[2] < NBT_ARENA_SIZE) {
    say("guest: bad NBT_GUEST_ARENA\n");
    return 0;
  }
  /* The address is a hint first: the kernel takes it when the range is free,
   * and nothing of the guest's can be overwritten. */
  void* p = guest_kernel->map_shared(v[1], v[2], (int)v[0], 0);
  if (p && (uintptr_t)p != v[1]) {
    guest_host.mem_unmap(p, v[2]);
    say("guest: arena hint not taken, mapping it fixed\n");
    p = guest_kernel->map_shared(v[1], v[2], (int)v[0], 1);
  }
  if ((uintptr_t)p != v[1]) {
    say("guest: arena not mapped at the runner's address\n");
    return 0;
  }
  volatile uint32_t* arena = (volatile uint32_t*)p;
  if (arena[NBT_ARENA_MAGIC_WORD] != NBT_GUEST_ARENA_MAGIC) {
    say("guest: arena does not hold the runner's magic\n");
    return 0;
  }
  if (arena[NBT_ARENA_RUNNER_VERSION_WORD] < NBT_GUEST_PROTO_VERSION) {
    say("guest: the runner is older than this application; update NBT Manager\n");
    return 0;
  }
  arena[NBT_ARENA_GUEST_VERSION_WORD] = NBT_GUEST_PROTO_VERSION;
  arena[NBT_ARENA_ANSWER_WORD] = ~NBT_GUEST_ARENA_MAGIC;
  guest_arena = arena;
  char line[] = "guest: arena at 0x........ ok\n";
  put_hex(line + 18, (uint32_t)(uintptr_t)p);
  say(line);
  return 1;
}

void nbt_guest_start(int argc, char** argv, char** envp) {
  guest_env = envp;
#if defined(__arm__)
  /* Before any kernel call: the two systems' calls differ. */
  if (guest_getenv("NBT_GUEST_SOCKET")) {
    guest_kernel = &guest_linux;
    guest_linux_fill(&guest_host);
  } else
#endif
  {
    guest_kernel = &guest_qnx;
    guest_qnx_fill(&guest_host);
  }
  const int failed = guest_kernel->connect();
  if (failed) guest_exit(failed);
  if (!map_arena()) guest_exit(122);

  guest_rpc_fill(&guest_host);
  guest_media_fill(&guest_host);
  guest_exit(nbt_module_v1(&guest_host, argc, argv));
}
