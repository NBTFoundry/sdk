// SPDX-License-Identifier: MPL-2.0
/* A test double of the head unit's liba2i_client (A2iOutput's calls): a
 * fixed set of buffers, GetNotification "plays" one, the samples written are
 * kept for the test (fake_a2i_state).
 * NBT_FAKE_A2I_PACE=1: the buffers are played at the stream's rate instead,
 * from Start on, as the head unit does; with NBT_FAKE_A2I_GAP_MS=<n> the
 * output also stands still for 12 ms every n ms, and whenever it has nothing
 * queued (an underrun).
 * While the file NBT_FAKE_A2I_OFF names exists, no buffer comes free and none
 * is taken: the head unit in standby, its sound system off.
 * fake_a2i_stop_device(): another client stopped the input, which stops this
 * stream too: no buffer comes free until the next Start or Open.
 * A capture stream (direction 1) is kept apart: each buffer holds the next
 * values of a ramp (sample n = n), one buffer per its duration.
 * For a process the test cannot look into (the mixer):
 *   NBT_FAKE_A2I_EVENTS=<file>  a line per call: "open <play|capture>
 *                               <endpoint> <rate> <channels> <cookie hex>",
 *                               "start ...", "stop ...", "close ..."
 *   NBT_FAKE_A2I_DUMP=<file>    every playback buffer written, appended
 *   NBT_FAKE_A2I_RATE=<hz>      playback opens at another rate fail
 *   NBT_FAKE_A2I_COOKIE=<hex>   opens with another cookie fail
 *   NBT_FAKE_A2I_CAPTURE=0      capture opens fail */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nbt/app/audio_a2i.hpp"

using nbt::app::A2iParams;

namespace {

struct FakeA2i {
  A2iParams params;
  char endpoint[32];
  int opens, starts, stops, closes;
  int writes_before_start;
  unsigned queued;
  unsigned taken;
  unsigned char* slots;
  unsigned char captured[65536];
  unsigned captured_bytes;
  unsigned writes; /* buffers written, all opens */
  bool paced, started_this_open, device_stopped;
  uint64_t gap_period_us, start_us, lost_us, written_bytes;
};

FakeA2i g_fake;

struct FakeCapture {
  A2iParams params;
  char endpoint[32];
  unsigned char slot[4096];
  int16_t next;
  uint64_t started_us, delivered;
};

FakeCapture g_capture;

void event(const char* what, const A2iParams& p) {
  const char* path = getenv("NBT_FAKE_A2I_EVENTS");
  FILE* f = path && path[0] ? fopen(path, "a") : NULL;
  if (!f) return;
  fprintf(f, "%s %s %s %u %u %x\n", what, p.direction ? "capture" : "play",
          p.endpoint ? p.endpoint : "", p.rate, p.channels, p.cookie);
  fclose(f);
}

bool refused(const A2iParams* p) {
  const char* rate = getenv("NBT_FAKE_A2I_RATE");
  const char* cookie = getenv("NBT_FAKE_A2I_COOKIE");
  const char* capture = getenv("NBT_FAKE_A2I_CAPTURE");
  if (p->direction == 0 && rate && rate[0] && strtoul(rate, NULL, 10) != p->rate) return true;
  if (cookie && cookie[0] && strtoul(cookie, NULL, 16) != p->cookie) return true;
  return p->direction == 1 && capture && capture[0] == '0';
}

uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000000u + static_cast<uint64_t>(t.tv_nsec) / 1000u;
}

/* Paced: what is still queued, from the clock. */
void play() {
  if (!g_fake.paced || !g_fake.started_this_open) return;
  const uint64_t per_second = static_cast<uint64_t>(g_fake.params.rate) * 4u;
  uint64_t t = now_us() - g_fake.start_us - g_fake.lost_us;
  if (g_fake.gap_period_us) {
    const uint64_t still = t / g_fake.gap_period_us * 12000u;
    t -= still < t ? still : t;
  }
  uint64_t played = t * per_second / 1000000u;
  if (played > g_fake.written_bytes) { /* nothing queued: it stood still */
    g_fake.lost_us += (played - g_fake.written_bytes) * 1000000u / per_second;
    played = g_fake.written_bytes;
  }
  const uint64_t left = g_fake.written_bytes - played;
  g_fake.queued =
      static_cast<unsigned>((left + g_fake.params.buffer_bytes - 1) / g_fake.params.buffer_bytes);
}

}  // namespace

extern "C" {

/* opens, starts, stops, closes, writes before the start. */
__attribute__((visibility("default"))) void fake_a2i_counts(int out[5]) {
  out[0] = g_fake.opens;
  out[1] = g_fake.starts;
  out[2] = g_fake.stops;
  out[3] = g_fake.closes;
  out[4] = g_fake.writes_before_start;
}

__attribute__((visibility("default"))) void fake_a2i_params(A2iParams* out) {
  *out = g_fake.params;
}

__attribute__((visibility("default"))) unsigned fake_a2i_captured(const unsigned char** data) {
  *data = g_fake.captured;
  return __atomic_load_n(&g_fake.captured_bytes, __ATOMIC_ACQUIRE);
}

__attribute__((visibility("default"))) void fake_a2i_stop_device() {
  __atomic_store_n(&g_fake.device_stopped, true, __ATOMIC_RELEASE);
}

__attribute__((visibility("default"))) unsigned fake_a2i_writes() {
  return __atomic_load_n(&g_fake.writes, __ATOMIC_ACQUIRE);
}

__attribute__((visibility("default"))) int A2I_Client_Open(void** handle, const A2iParams* p) {
  event(refused(p) ? "refused" : "open", *p);
  if (refused(p)) return 5;
  if (p->direction == 1) {
    g_capture.params = *p;
    strncpy(g_capture.endpoint, p->endpoint ? p->endpoint : "", sizeof(g_capture.endpoint) - 1);
    g_capture.params.endpoint = g_capture.endpoint;
    g_capture.started_us = g_capture.delivered = 0;
    *handle = &g_capture;
    return 0;
  }
  g_fake.params = *p;
  strncpy(g_fake.endpoint, p->endpoint ? p->endpoint : "", sizeof(g_fake.endpoint) - 1);
  g_fake.params.endpoint = g_fake.endpoint;
  g_fake.opens++;
  delete[] g_fake.slots;
  g_fake.slots = new unsigned char[p->buffers * p->buffer_bytes];
  g_fake.queued = g_fake.taken = 0;
  const char* pace = getenv("NBT_FAKE_A2I_PACE");
  const char* gap = getenv("NBT_FAKE_A2I_GAP_MS");
  g_fake.paced = pace && pace[0] == '1';
  g_fake.gap_period_us = gap ? strtoul(gap, NULL, 10) * 1000u : 0;
  g_fake.lost_us = g_fake.written_bytes = 0;
  g_fake.started_this_open = false;
  __atomic_store_n(&g_fake.device_stopped, false, __ATOMIC_RELEASE);
  *handle = &g_fake;
  return 0;
}

__attribute__((visibility("default"))) int A2I_Client_Start(void* handle) {
  if (handle == &g_capture) {
    event("start", g_capture.params);
    g_capture.started_us = now_us();
    return 0;
  }
  event("start", g_fake.params);
  g_fake.starts++;
  g_fake.start_us = now_us();
  g_fake.started_this_open = true;
  __atomic_store_n(&g_fake.device_stopped, false, __ATOMIC_RELEASE);
  return 0;
}

__attribute__((visibility("default"))) int A2I_Client_Stop(void* handle) {
  event("stop", handle == &g_capture ? g_capture.params : g_fake.params);
  if (handle == &g_capture) return 0;
  g_fake.stops++;
  return 0;
}

__attribute__((visibility("default"))) int A2I_Client_Close(void** handle) {
  event("close", *handle == &g_capture ? g_capture.params : g_fake.params);
  if (*handle == &g_capture) {
    *handle = NULL;
    return 0;
  }
  g_fake.closes++;
  delete[] g_fake.slots;
  g_fake.slots = NULL;
  *handle = NULL;
  return 0;
}

__attribute__((visibility("default"))) int A2I_Client_GetNotification(void* handle) {
  if (handle == &g_capture) { /* a buffer each buffer's duration after the start */
    const uint64_t per = 1000000ull * g_capture.params.buffer_bytes /
                         (2ull * g_capture.params.channels * g_capture.params.rate);
    if (now_us() < g_capture.started_us + (g_capture.delivered + 1) * per) {
      usleep(1000);
      return 1;
    }
    return 0;
  }
  if (g_fake.paced) {
    usleep(300);
    return 0;
  }
  usleep(1000);
  if (g_fake.queued > 0) g_fake.queued--;
  return 0;
}

__attribute__((visibility("default"))) int A2I_Client_GetBuffer(void* handle, void** buffer,
                                                                uint32_t* bytes) {
  if (handle == &g_capture) {
    const unsigned size = g_capture.params.buffer_bytes < sizeof(g_capture.slot)
                              ? g_capture.params.buffer_bytes
                              : static_cast<unsigned>(sizeof(g_capture.slot));
    for (unsigned i = 0; i + 1 < size; i += 2) {
      memcpy(g_capture.slot + i, &g_capture.next, 2);
      ++g_capture.next;
    }
    ++g_capture.delivered;
    *buffer = g_capture.slot;
    *bytes = size;
    return 0;
  }
  const char* off = getenv("NBT_FAKE_A2I_OFF");
  if (off && off[0] && access(off, F_OK) == 0) return nbt::app::kA2iNoBuffer;
  if (__atomic_load_n(&g_fake.device_stopped, __ATOMIC_ACQUIRE)) return nbt::app::kA2iNoBuffer;
  if (g_fake.started_this_open) play();
  if (g_fake.queued >= g_fake.params.buffers) return nbt::app::kA2iNoBuffer;
  const unsigned slot = g_fake.taken++ % g_fake.params.buffers;
  *buffer = g_fake.slots + slot * g_fake.params.buffer_bytes;
  *bytes = g_fake.params.buffer_bytes;
  return 0;
}

__attribute__((visibility("default"))) int A2I_Client_Out_Write(void*, const void* buffer,
                                                                uint32_t bytes, uint32_t) {
  if (!g_fake.starts) g_fake.writes_before_start++;
  __atomic_add_fetch(&g_fake.writes, 1u, __ATOMIC_RELEASE);
  g_fake.queued++;
  g_fake.written_bytes += bytes;
  unsigned n = bytes;
  if (n > sizeof(g_fake.captured) - g_fake.captured_bytes) {
    n = sizeof(g_fake.captured) - g_fake.captured_bytes;
  }
  memcpy(g_fake.captured + g_fake.captured_bytes, buffer, n);
  const char* dump = getenv("NBT_FAKE_A2I_DUMP");
  FILE* f = dump && dump[0] ? fopen(dump, "ab") : NULL;
  if (f) {
    fwrite(buffer, 1, bytes, f);
    fclose(f);
  }
  __atomic_store_n(&g_fake.captured_bytes, g_fake.captured_bytes + n, __ATOMIC_RELEASE);
  return 0;
}

}  // extern "C"
