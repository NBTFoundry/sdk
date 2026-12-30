/* SPDX-License-Identifier: MPL-2.0 */
/* The module runtime's fflush() (module/runtime/stdio.c) on the desktop: the
 * very source, under other names, over streams with picolibc's `flush`.
 * fflush(NULL) flushes stdout and stderr, both even when one fails; a stream
 * without a flush function has nothing to do.
 * (tests/module/probe.c checks the same under the car's system, in the VM.) */
#include <stdio.h>

struct stream {
  int (*flush)(struct stream*);
  int result;
  unsigned flushed;
};
static struct stream std_out, std_err, other, plain;

static int print(const char* what, int ok) {
  printf("module stdio: %s %s\n", what, ok ? "ok" : "FAIL");
  return ok;
}

#undef stdout
#undef stderr
#define FILE struct stream
#define stdout (&std_out)
#define stderr (&std_err)
#define fflush nbt_rt_fflush
int fflush(FILE* stream);
#include "../module/runtime/stdio.c"

static int flush(struct stream* s) {
  ++s->flushed;
  return s->result;
}

int main(void) {
  std_out.flush = std_err.flush = other.flush = flush;
  int ok = print("one stream", fflush(&other) == 0 && other.flushed == 1 && !std_out.flushed && !std_err.flushed);
  ok &= print("a stream without flush", fflush(&plain) == 0);
  ok &= print("all streams", fflush(NULL) == 0 && std_out.flushed == 1 && std_err.flushed == 1);
  std_out.result = EOF;
  ok &= print("all streams, stdout failing", fflush(NULL) == EOF && std_out.flushed == 2 && std_err.flushed == 2);
  other.result = EOF;
  ok &= print("one stream failing", fflush(&other) == EOF);
  return ok ? 0 : 1;
}
