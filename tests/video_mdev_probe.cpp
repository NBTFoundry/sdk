// SPDX-License-Identifier: MPL-2.0
// The video decoder's input channel under QNX 6.5 SP1 (make vm-video): a fake
// mm-renderer streamer attaches a name as the car's does; the channel's
// records arrive whole, a streamer that does not take one within the timeout
// leaves the sender unblocked in time, and one that has gone is reported.
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#include "../src/video_mdev.hpp"

using nbt::app::MdevChannel;
using nbt::app::MdevHeader;

namespace {

const char kName[] = "nbt-video-probe";
const unsigned kIoConnect = 0x100; /* _IO_CONNECT: name_open's connect */

struct Server {
  name_attach_t* attach;
  int records, bad;
  bool stall; /* do not reply to the next record */
  uint32_t last_code, last_length;
  unsigned char last_payload[64];
};

void* serve(void* arg) {
  Server* s = static_cast<Server*>(arg);
  union {
    struct _pulse pulse;
    uint16_t type;
    unsigned char bytes[256];
  } msg;
  int stalled = -1;
  for (;;) {
    struct _msg_info info;
    const int rcvid = MsgReceive(s->attach->chid, &msg, sizeof(msg), &info);
    if (rcvid < 0) return NULL;
    if (rcvid == 0) { /* a pulse */
      if (msg.pulse.code == _PULSE_CODE_UNBLOCK && stalled > 0) {
        MsgError(stalled, EAGAIN); /* as the car's: "client request unblock" */
        stalled = -1;
      }
      if (msg.pulse.code == _PULSE_CODE_DISCONNECT) ConnectDetach(msg.pulse.scoid);
      continue;
    }
    if (msg.type >= kIoConnect && msg.type < kIoConnect + 0x100) {
      MsgReply(rcvid, msg.type == kIoConnect ? EOK : ENOSYS, NULL, 0);
      continue;
    }
    MdevHeader h;
    memcpy(&h, msg.bytes, sizeof(h));
    const bool whole = info.srcmsglen == static_cast<int>(sizeof(h) + h.length) &&
                       !h.reserved[0] && !h.reserved[1] && !h.reserved[2] && !h.reserved[3];
    s->last_code = h.code;
    s->last_length = h.length;
    memset(s->last_payload, 0, sizeof(s->last_payload));
    MsgRead(rcvid, s->last_payload, sizeof(s->last_payload), sizeof(h));
    ++s->records;
    if (!whole) ++s->bad;
    if (s->stall) {
      s->stall = false;
      stalled = rcvid;
      continue;
    }
    MsgReply(rcvid, EOK, NULL, 0);
  }
}

uint64_t ms_now() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<uint64_t>(ts.tv_sec) * 1000u + static_cast<uint64_t>(ts.tv_nsec) / 1000000u;
}

}  // namespace

int main() {
  Server s;
  memset(&s, 0, sizeof(s));
  s.attach = name_attach(NULL, kName, 0);
  if (!s.attach) {
    printf("video-mdev-probe: name_attach failed (errno %d)\n", errno);
    return 1;
  }
  pthread_t thread;
  pthread_create(&thread, NULL, serve, &s);
  MdevChannel channel;
  char path[64];
  snprintf(path, sizeof(path), "/dev/name/local/%s", kName);
  if (!channel.open(path, 1000)) {
    printf("video-mdev-probe: open failed (errno %d)\n", errno);
    return 1;
  }
  nbt::app::MdevFormat format;
  nbt::app::mdev_format(&format, 800, 480, 30);
  const struct iovec fmt = {&format, sizeof(format)};
  const uint64_t pts = 1234;
  static const unsigned char kUnit[] = {0, 0, 0, 1, 0x65, 0x88, 0x84};
  const struct iovec packet[2] = {{const_cast<uint64_t*>(&pts), sizeof(pts)},
                                  {const_cast<unsigned char*>(kUnit), sizeof(kUnit)}};
  const bool records = channel.send(nbt::app::kMdevFormat, &fmt, 1, 1000) == 0 &&
                       s.last_code == 2 && s.last_length == 32 &&
                       !memcmp(s.last_payload, &format, sizeof(format)) &&
                       channel.send(nbt::app::kMdevPacket, packet, 2, 1000) == 0 &&
                       s.last_code == 3 && s.last_length == 8 + sizeof(kUnit) &&
                       !memcmp(s.last_payload + 8, kUnit, sizeof(kUnit)) && s.bad == 0;
  s.stall = true;
  const uint64_t begin = ms_now();
  const int stalled = channel.send(nbt::app::kMdevPacket, packet, 2, 100);
  const unsigned waited = static_cast<unsigned>(ms_now() - begin);
  name_detach(s.attach, 0); /* the streamer goes */
  pthread_join(thread, NULL);
  const int gone = channel.send(nbt::app::kMdevPacket, packet, 2, 100);
  printf("video-mdev-probe: records %s, stalled errno %d after %s, gone errno %d\n",
         records ? "ok" : "BAD", stalled,
         waited >= 90 && waited < 400 ? "the timeout" : "the wrong time", gone);
  return records && (stalled == EAGAIN || stalled == ETIMEDOUT) && gone != 0 ? 0 : 1;
}
