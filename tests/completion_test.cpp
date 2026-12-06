// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/completion.hpp"
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <time.h>

static bool fail_clock, fail_attr, fail_wait, spurious;
static int wait_calls, realtime_calls;
static timespec first_deadline;

static int test_clock_gettime(clockid_t clock, timespec* value) {
  if (clock == CLOCK_REALTIME) ++realtime_calls;
  if (fail_clock) { errno = EINVAL; return -1; }
  int rc = clock_gettime(clock, value);
  // Simulate a wall-clock rollback between deadline calculation and waiting.
  if (!rc && clock == CLOCK_REALTIME) value->tv_sec += 3;
  return rc;
}
static int test_setclock(pthread_condattr_t* attr, clockid_t clock) {
  assert(clock == CLOCK_MONOTONIC);
  return fail_attr ? EINVAL : pthread_condattr_setclock(attr, clock);
}
static int test_wait(pthread_cond_t* cond, pthread_mutex_t* mutex, const timespec* until) {
  if (++wait_calls == 1) first_deadline = *until;
  else assert(until->tv_sec == first_deadline.tv_sec && until->tv_nsec == first_deadline.tv_nsec);
  if (fail_wait) return EINVAL;
  if (spurious && wait_calls < 4) return 0;
  return pthread_cond_timedwait(cond, mutex, until);
}
#define clock_gettime test_clock_gettime
#define pthread_condattr_setclock test_setclock
#define pthread_cond_timedwait test_wait
#include "../src/completion.cpp"
#undef clock_gettime
#undef pthread_condattr_setclock
#undef pthread_cond_timedwait

using nbt::app::Completion;
int main() {
  fail_attr = true;
  { Completion c; assert(!c.valid()); assert(c.wait(10) == Completion::kError); c.complete(); }
  fail_attr = false;
  Completion c;
  assert(c.valid());
  assert(c.wait(0) == Completion::kTimeout && wait_calls == 0);
  fail_clock = true;
  assert(c.wait(20) == Completion::kError && wait_calls == 0);
  fail_clock = false; fail_wait = true;
  assert(c.wait(20) == Completion::kError && wait_calls == 1);
  fail_wait = false; wait_calls = 0; spurious = true;
  timespec before, after;
  clock_gettime(CLOCK_MONOTONIC, &before);
  assert(c.wait(80) == Completion::kTimeout && wait_calls == 4);
  clock_gettime(CLOCK_MONOTONIC, &after);
  double elapsed = after.tv_sec - before.tv_sec + (after.tv_nsec - before.tv_nsec) / 1e9;
  assert(elapsed >= 0.06 && elapsed < 1.0 && realtime_calls == 0);
  c.complete(); c.complete();
  fail_clock = true;
  assert(c.wait(0) == Completion::kCompleted);
  assert(c.wait(100) == Completion::kCompleted);
  std::puts("completion: monotonic deadline, spurious wakeups and failure paths passed");
}
