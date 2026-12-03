// SPDX-License-Identifier: MPL-2.0
// Capability `accessory`: the thread that reads the manager's frames. Until
// the READY of this process's session it skips everything: the channel may
// hold the rest of a frame an earlier process on it had begun reading.
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "accessory_internal.hpp"
#include "nbt/app/clock.hpp"

namespace nbt {
namespace app {

void* Accessory::main(void* self) {
  static_cast<Accessory*>(self)->loop();
  return NULL;
}

void Accessory::loop() {
  bool broken = false;
  while (!broken) {
    struct pollfd ready[2] = {{wake_[0], POLLIN, 0}, {fd_, POLLIN, 0}};
    if (poll(ready, 2, -1) < 0 && errno != EINTR) break;
    if (ready[0].revents & POLLIN) break;
    if ((ready[1].revents & (POLLERR | POLLNVAL)) ||
        (!(ready[1].revents & POLLIN) && (ready[1].revents & POLLHUP))) {
      break;
    }
    if (!(ready[1].revents & POLLIN)) continue;
    if (in_start_) {  // at most one frame's start is left
      memmove(in_, in_ + in_start_, in_end_ - in_start_);
      in_end_ -= in_start_;
      in_start_ = 0;
    }
    const ssize_t n = recv(fd_, in_ + in_end_, kAccessoryInput - in_end_, 0);
    if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) break;
    if (n < 0) continue;
    in_end_ += static_cast<size_t>(n);
    for (;;) {
      pthread_mutex_lock(&mutex_);
      const bool synced = synced_;
      pthread_mutex_unlock(&mutex_);
      if (!synced) {
        if (!scan()) break;
        continue;
      }
      const size_t have = in_end_ - in_start_;
      if (have < 4) break;
      const long size = nbt_accessory_wire_size(in_ + in_start_);
      if (size < 0) {
        broken = true;  // not a frame: the channel cannot be read on
        break;
      }
      if (have < 4 + static_cast<size_t>(size)) break;
      nbt_accessory_frame f;
      if (!nbt_accessory_wire_decode(in_ + in_start_ + 4, static_cast<size_t>(size), &f)) frame(f);
      in_start_ += 4 + static_cast<size_t>(size);
    }
    if (in_start_ == in_end_) in_start_ = in_end_ = 0;
  }
  pthread_mutex_lock(&mutex_);
  running_ = false;  // waiting calls end
  pthread_cond_broadcast(&answered_);
  pthread_mutex_unlock(&mutex_);
}

/* Looks for the READY of the session hello() waits for: its first 12 bytes,
 * the reason aside. True once found (the input then starts there). */
bool Accessory::scan() {
  pthread_mutex_lock(&mutex_);
  const uint32_t session = session_;
  pthread_mutex_unlock(&mutex_);
  if (!session) {
    in_start_ = in_end_;  // nothing asked for yet
    return false;
  }
  const uint8_t head[12] = {0,
                            0,
                            0,
                            NBT_ACCESSORY_HEADER + 1,
                            NBT_ACCESSORY_WIRE_VERSION,
                            NBT_ACCESSORY_READY,
                            NBT_ACCESSORY_NO_LINK,
                            0,
                            static_cast<uint8_t>(session >> 24),
                            static_cast<uint8_t>(session >> 16),
                            static_cast<uint8_t>(session >> 8),
                            static_cast<uint8_t>(session)};
  for (size_t at = in_start_; at + sizeof(head) <= in_end_; ++at) {
    const uint8_t* p = in_ + at;
    if (!memcmp(p, head, 7) && !memcmp(p + 8, head + 8, 4)) {
      in_start_ = at;
      pthread_mutex_lock(&mutex_);
      const bool current = session_ == session;
      synced_ = current;
      pthread_mutex_unlock(&mutex_);
      return current;
    }
  }
  if (in_end_ - in_start_ >= sizeof(head)) in_start_ = in_end_ - (sizeof(head) - 1);
  return false;
}

void Accessory::frame(const nbt_accessory_frame& f) {
  pthread_mutex_lock(&mutex_);
  Link* l = f.link < NBT_ACCESSORY_LINKS ? &links_[f.link] : NULL;
  if (!synced_) {
    pthread_mutex_unlock(&mutex_);  // hello() started over meanwhile
    return;
  }
  switch (f.kind) {
    case NBT_ACCESSORY_READY:
      if (f.value == session_) {
        claimed_ = (f.body[0] & NBT_ACCESSORY_DRIVER_CLAIMED) != 0;
        ready_ = f.argument;
      }
      break;
    case NBT_ACCESSORY_SWITCHED:
      switched_count_ = f.value;
      switched_ = f.argument;
      break;
    case NBT_ACCESSORY_RESET_DONE:
      reset_ = f.argument;
      break;
    case NBT_ACCESSORY_OPENED:
      if (l->used && !l->zombie) l->opened = f.argument;
      break;
    case NBT_ACCESSORY_WRITTEN:
      if (l->used) l->written = f.argument;
      break;
    case NBT_ACCESSORY_CLOSED:
      if (l->zombie) {
        memset(l, 0, sizeof(*l));
      } else if (l->used) {
        l->closed = NBT_ACCESSORY_OK;
      }
      break;
    case NBT_ACCESSORY_PLUGGED:
    case NBT_ACCESSORY_UNPLUGGED:
      plugged(f);
      break;
    case NBT_ACCESSORY_DATA:
      data(f);  // unlocks for the callback
      break;
    case NBT_ACCESSORY_ENDED:
      ended(f);  // unlocks for the callback
      break;
    default:
      break;
  }
  pthread_cond_broadcast(&answered_);
  pthread_mutex_unlock(&mutex_);
}

/* mutex_ held. */
void Accessory::plugged(const nbt_accessory_frame& f) {
  if (nbt_accessory_key_check(f.body, f.size)) return;
  char key[NBT_ACCESSORY_KEY_MAX + 1];
  memcpy(key, f.body, f.size);
  key[f.size] = 0;
  size_t i = 0;
  while (i < device_count_ && strcmp(devices_[i].key, key)) ++i;
  if (f.kind == NBT_ACCESSORY_UNPLUGGED) {
    if (i < device_count_) {
      memmove(&devices_[i], &devices_[i + 1], (device_count_ - i - 1) * sizeof(Device));
      --device_count_;
    }
    return;
  }
  if (i == device_count_) {
    if (device_count_ == kAccessoryDevices) return;
    ++device_count_;
    memset(&devices_[i], 0, sizeof(Device));
    memcpy(devices_[i].key, key, sizeof(key));
    devices_[i].plugged_ms = monotonic_ms();
  }
  devices_[i].vendor = static_cast<uint16_t>(f.value >> 16);
  devices_[i].product = static_cast<uint16_t>(f.value);
  devices_[i].present_at_start = (f.argument & 1) != 0;
}

/* mutex_ held; released around the callback. */
void Accessory::data(const nbt_accessory_frame& f) {
  Link& l = links_[f.link];
  if (!l.used || !l.receiving || !l.receive) return;
  const Receive receive = l.receive;
  void* const user = l.user;
  const uint32_t session = session_;
  l.calling = true;
  pthread_mutex_unlock(&mutex_);
  const bool more = receive(f.link, f.body, f.size, user);
  pthread_mutex_lock(&mutex_);
  l.calling = false;  // frame() wakes abort() and close()
  if (more || session_ != session || !l.receiving) return;
  l.receiving = false;
  snprintf(l.why, sizeof(l.why), "stopped by the application");
  pthread_mutex_unlock(&mutex_);
  (void)put(NBT_ACCESSORY_ABORT, f.link, 0, NULL, 0);
  pthread_mutex_lock(&mutex_);
}

/* mutex_ held; released around the callback. */
void Accessory::ended(const nbt_accessory_frame& f) {
  Link& l = links_[f.link];
  if (!l.used) return;
  if (!l.why[0]) {
    const size_t n = f.size < sizeof(l.why) - 1 ? f.size : sizeof(l.why) - 1;
    memcpy(l.why, f.body, n);
    l.why[n] = 0;
    if (!n) snprintf(l.why, sizeof(l.why), "ended (%u)", static_cast<unsigned>(f.argument));
  }
  if (!l.receiving) return;
  l.receiving = false;
  const Receive receive = l.receive;
  void* const user = l.user;
  l.calling = true;
  pthread_mutex_unlock(&mutex_);
  (void)receive(f.link, NULL, 0, user);
  pthread_mutex_lock(&mutex_);
  l.calling = false;
}

}  // namespace app
}  // namespace nbt
