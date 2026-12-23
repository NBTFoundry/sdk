// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/log.hpp"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__QNXNTO__) || defined(NBT_ENTRYNAV2)
#include <dlfcn.h>
#include <fcntl.h>
#include <ucontext.h>
#endif
#include <unistd.h>

namespace nbt {
namespace app {

namespace {

enum { kTagMax = 23 };

/* Plain arrays and scalars only: no constructors run before main. */
char g_tag[kTagMax + 1];
const char* volatile g_stage = "startup";
bool g_debug_enabled = false;
struct {
  const char* path;
  const void* base;
  size_t size;
} g_loaded; /* log_set_loaded_code */

const char* tag() {
  return g_tag[0] ? g_tag : "app";
}

void write_all_fd(int fd, const char* buf, size_t len) {
  size_t off = 0;
  while (off < len) {
    ssize_t w = write(fd, buf + off, len - off);
    if (w <= 0) break;
    off += static_cast<size_t>(w);
  }
}

size_t append_str(char* dst, size_t pos, size_t cap, const char* s) {
  if (!s) s = "(null)";
  while (*s && pos + 1 < cap) {
    dst[pos++] = *s++;
  }
  return pos;
}

size_t append_tag(char* dst, size_t pos, size_t cap) {
  pos = append_str(dst, pos, cap, "[");
  pos = append_str(dst, pos, cap, tag());
  return append_str(dst, pos, cap, "] ");
}

size_t append_hex(char* dst, size_t pos, size_t cap, uintptr_t v) {
  static const char kHex[] = "0123456789abcdef";
  char tmp[2 * sizeof(uintptr_t) + 2];
  size_t n = 0;
  if (v == 0) {
    tmp[n++] = '0';
  } else {
    while (v != 0 && n < sizeof(tmp)) {
      tmp[n++] = kHex[v & 0xfu];
      v >>= 4;
    }
  }
  pos = append_str(dst, pos, cap, "0x");
  while (n > 0 && pos + 1 < cap) {
    dst[pos++] = tmp[--n];
  }
  return pos;
}

size_t append_dec(char* dst, size_t pos, size_t cap, int v) {
  char tmp[24];
  size_t n = 0;
  unsigned int u;
  if (v < 0) {
    if (pos + 1 < cap) dst[pos++] = '-';
    u = static_cast<unsigned int>(-(v + 1)) + 1u;
  } else {
    u = static_cast<unsigned int>(v);
  }
  if (u == 0) {
    tmp[n++] = '0';
  } else {
    while (u != 0 && n < sizeof(tmp)) {
      tmp[n++] = static_cast<char>('0' + (u % 10u));
      u /= 10u;
    }
  }
  while (n > 0 && pos + 1 < cap) {
    dst[pos++] = tmp[--n];
  }
  return pos;
}

#if (defined(__QNXNTO__) && (defined(__ARM__) || defined(__X86__))) || defined(NBT_ENTRYNAV2)
#define NBT_LOG_CRASH_REGISTERS 1

/* What a crash line reports on every head unit: where it stopped (pc), the
 * code it would return to (lr) and the stack (sp). */
struct CrashRegisters {
  uintptr_t pc, lr, sp;
};

#if defined(__X86__)
/* x86 has no link register, and our code keeps no frame pointer: lr is the
 * first word above sp that follows a call instruction, the innermost return
 * address as a stack scan finds it (exact for a function that stopped before
 * calling another, such as libc's string functions). Memory is read through
 * /proc/self/as (fd), which answers an address that is not mapped with an
 * error where a load would fault again. */
bool read_own(int fd, uintptr_t address, void* out, size_t len) {
  return pread64(fd, out, len, static_cast<off64_t>(address)) == static_cast<ssize_t>(len);
}

/* Whether `address` follows a call: e8 rel32, or ff /2 (indirect) of the
 * length its ModRM, SIB and displacement give. */
bool after_call(int fd, uintptr_t address) {
  uint8_t b[7];
  if (address < 0x1000 || !read_own(fd, address - sizeof(b), b, sizeof(b))) return false;
  if (b[2] == 0xe8) return true;
  for (size_t len = 2; len <= sizeof(b); ++len) {
    const uint8_t* op = b + sizeof(b) - len;
    const unsigned mod = op[1] >> 6, rm = op[1] & 7u;
    if (op[0] != 0xff || (op[1] >> 3 & 7u) != 2) continue;
    size_t need = 2;
    const bool sib = mod != 3 && rm == 4;
    if (sib) ++need;
    if (mod == 1) need += 1;
    if (mod == 2 || (mod == 0 && (rm == 5 || (sib && len > 2 && (op[2] & 7u) == 5)))) need += 4;
    if (need == len) return true;
  }
  return false;
}

uintptr_t scan_return_address(uintptr_t sp) {
  enum { kScanBytes = 4096 };
  const int fd = open("/proc/self/as", O_RDONLY);
  if (fd < 0) return 0;
  uintptr_t found = 0;
  uint32_t words[16];
  const uintptr_t base = sp & ~static_cast<uintptr_t>(3);
  for (uintptr_t at = base; !found && at - base < kScanBytes; at += sizeof(words)) {
    if (!read_own(fd, at, words, sizeof(words))) break;
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]) && !found; ++i) {
      if (after_call(fd, words[i])) found = words[i];
    }
  }
  close(fd);
  return found;
}
#endif

CrashRegisters crash_registers(const ucontext_t* uc) {
  CrashRegisters r;
#if defined(NBT_ENTRYNAV2)
  r.pc = static_cast<uintptr_t>(uc->uc_mcontext.arm_pc);
  r.lr = static_cast<uintptr_t>(uc->uc_mcontext.arm_lr);
  r.sp = static_cast<uintptr_t>(uc->uc_mcontext.arm_sp);
#elif defined(__ARM__)
  r.pc = static_cast<uintptr_t>(uc->uc_mcontext.cpu.gpr[ARM_REG_PC]);
  r.lr = static_cast<uintptr_t>(uc->uc_mcontext.cpu.gpr[ARM_REG_LR]);
  r.sp = static_cast<uintptr_t>(uc->uc_mcontext.cpu.gpr[ARM_REG_SP]);
#else
  r.pc = static_cast<uintptr_t>(uc->uc_mcontext.cpu.eip);
  r.sp = static_cast<uintptr_t>(uc->uc_mcontext.cpu.esp);
  r.lr = scan_return_address(r.sp);
#endif
  return r;
}

/* "[tag] pc in /lib/libc.so.3+0x3e8dc (memcpy+0x1c)" */
void log_code_address(const char* name, uintptr_t address) {
  char msg[256];
  size_t pos = append_tag(msg, 0, sizeof(msg));
  pos = append_str(msg, pos, sizeof(msg), name);
  Dl_info info;
  memset(&info, 0, sizeof(info));
  const uintptr_t loaded = reinterpret_cast<uintptr_t>(g_loaded.base);
  if (loaded && address - loaded < g_loaded.size) {
    pos = append_str(msg, pos, sizeof(msg), " in ");
    pos = append_str(msg, pos, sizeof(msg), g_loaded.path);
    pos = append_str(msg, pos, sizeof(msg), "+");
    pos = append_hex(msg, pos, sizeof(msg), address - loaded);
  } else if (!dladdr(reinterpret_cast<void*>(address), &info) || !info.dli_fname) {
    pos = append_str(msg, pos, sizeof(msg), " in no loaded object");
  } else {
    pos = append_str(msg, pos, sizeof(msg), " in ");
    pos = append_str(msg, pos, sizeof(msg), info.dli_fname);
    pos = append_str(msg, pos, sizeof(msg), "+");
    pos = append_hex(msg, pos, sizeof(msg), address - reinterpret_cast<uintptr_t>(info.dli_fbase));
    if (info.dli_sname) {
      pos = append_str(msg, pos, sizeof(msg), " (");
      pos = append_str(msg, pos, sizeof(msg), info.dli_sname);
      pos = append_str(msg, pos, sizeof(msg), "+");
      pos =
          append_hex(msg, pos, sizeof(msg), address - reinterpret_cast<uintptr_t>(info.dli_saddr));
      pos = append_str(msg, pos, sizeof(msg), ")");
    }
  }
  if (pos + 1 < sizeof(msg)) msg[pos++] = '\n';
  write_all_fd(STDERR_FILENO, msg, pos);
}
#endif

void crash_signal_handler(int sig, siginfo_t* info, void* uctx) {
  char msg[256];
  size_t pos = append_tag(msg, 0, sizeof(msg));
  pos = append_str(msg, pos, sizeof(msg), "FATAL sig=");
  pos = append_dec(msg, pos, sizeof(msg), sig);
  if (info) {
    pos = append_str(msg, pos, sizeof(msg), " code=");
    pos = append_dec(msg, pos, sizeof(msg), info->si_code);
    pos = append_str(msg, pos, sizeof(msg), " addr=");
    pos = append_hex(msg, pos, sizeof(msg), reinterpret_cast<uintptr_t>(info->si_addr));
  }
#if defined(NBT_LOG_CRASH_REGISTERS)
  CrashRegisters regs = {0, 0, 0};
  if (uctx) {
    regs = crash_registers(static_cast<const ucontext_t*>(uctx));
    pos = append_str(msg, pos, sizeof(msg), " pc=");
    pos = append_hex(msg, pos, sizeof(msg), regs.pc);
    pos = append_str(msg, pos, sizeof(msg), " lr=");
    pos = append_hex(msg, pos, sizeof(msg), regs.lr);
    pos = append_str(msg, pos, sizeof(msg), " sp=");
    pos = append_hex(msg, pos, sizeof(msg), regs.sp);
  }
#else
  (void)uctx;
#endif
  pos = append_str(msg, pos, sizeof(msg), " stage=");
  pos = append_str(msg, pos, sizeof(msg), g_stage);
  if (pos + 1 < sizeof(msg)) msg[pos++] = '\n';
  msg[pos] = '\0';

  write_all_fd(STDERR_FILENO, msg, pos);
#if defined(NBT_LOG_CRASH_REGISTERS)
  /* Which library pc and lr lie in, once the line above is out: dladdr is not
   * async-signal-safe, but the process is ending. QNX 6.5's libc exports it. */
  if (uctx) {
    log_code_address("pc", regs.pc);
    if (regs.lr) log_code_address("lr", regs.lr);
  }
#endif

  struct sigaction dfl;
  memset(&dfl, 0, sizeof(dfl));
  dfl.sa_handler = SIG_DFL;
  sigemptyset(&dfl.sa_mask);
  sigaction(sig, &dfl, NULL);
  raise(sig);
}

void emit_line(bool debug, const char* fmt, va_list ap) {
  char msg[384];
  vsnprintf(msg, sizeof(msg), fmt, ap);
  fprintf(stderr, "[%s]%s %s\n", tag(), debug ? "[dbg]" : "", msg);
  fflush(stderr);
}

}  // namespace

void log_init(const char* new_tag) {
  if (!new_tag) new_tag = "";
  // An application's service (NBT_ROLE=service) says so on each line: its log
  // reaches the phone after the application's.
  const char* role = getenv("NBT_ROLE");
  const bool service = role && !strcmp(role, "service");
  snprintf(g_tag, sizeof(g_tag), "%s%s", new_tag, service ? ":service" : "");
}

const char* log_tag() {
  return tag();
}

void log_set_debug(bool enabled) {
  g_debug_enabled = enabled;
}

bool log_debug_enabled() {
  return g_debug_enabled;
}

void log_stage(const char* stage) {
  g_stage = stage ? stage : "(null)";
  log_info("stage: %s", g_stage);
}

const char* log_current_stage() {
  return g_stage;
}

void log_set_loaded_code(const char* path, const void* base, size_t size) {
  g_loaded.path = path;
  g_loaded.base = base;
  g_loaded.size = size;
}

void log_install_crash_handlers() {
  static const int kSignals[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
  struct sigaction sa;
  memset(&sa, 0, sizeof(sa));
  sa.sa_sigaction = crash_signal_handler;
  sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
  sigemptyset(&sa.sa_mask);
  for (size_t i = 0; i < sizeof(kSignals) / sizeof(kSignals[0]); i++) {
    sigaction(kSignals[i], &sa, NULL);
  }
}

void log_info_v(const char* fmt, va_list ap) {
  if (fmt) emit_line(false, fmt, ap);
}

void log_debug_v(const char* fmt, va_list ap) {
  if (fmt && g_debug_enabled) emit_line(true, fmt, ap);
}

void log_info(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  log_info_v(fmt, ap);
  va_end(ap);
}

void log_debug(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  log_debug_v(fmt, ap);
  va_end(ap);
}

}  // namespace app
}  // namespace nbt
