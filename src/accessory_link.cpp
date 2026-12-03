// SPDX-License-Identifier: MPL-2.0
// Capability `accessory`: links, an accessory's bulk pair each.
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "accessory_internal.hpp"

namespace nbt {
namespace app {

/* Waits out a callback of `l` in progress, unless called from it (mutex_
 * held). */
void Accessory::settle(const Link* l) {
  while (l->calling && started_ && !pthread_equal(pthread_self(), thread_)) {
    pthread_cond_wait(&answered_, &mutex_);
  }
}

int Accessory::open(const char* key, int timeout_ms) {
  const size_t n = key ? strlen(key) : 0;
  if (nbt_accessory_key_check(reinterpret_cast<const uint8_t*>(key), n)) {
    errno = EINVAL;
    return -1;
  }
  pthread_mutex_lock(&mutex_);
  const uint32_t session = session_;
  int index = -1;
  for (unsigned i = 0; links_ && i < NBT_ACCESSORY_LINKS && index < 0; ++i) {
    if (!links_[i].used) index = static_cast<int>(i);
  }
  if (!session || index < 0) {
    pthread_mutex_unlock(&mutex_);
    errno = !session ? ENOTCONN : EMFILE;
    return -1;
  }
  Link& l = links_[index];
  memset(&l, 0, sizeof(l));
  l.used = true;
  l.opened = l.written = l.closed = -1;
  pthread_mutex_unlock(&mutex_);
  bool ok = put(NBT_ACCESSORY_OPEN, index, 0, reinterpret_cast<const uint8_t*>(key), n);
  pthread_mutex_lock(&mutex_);
  ok = ok && wait(&l.opened, timeout_ms, session);
  const int error = errno;
  if (ok && l.opened == NBT_ACCESSORY_OK) {
    pthread_mutex_unlock(&mutex_);
    return index;
  }
  const bool late = !ok && error == ETIMEDOUT && session_ == session;
  if (late) {
    l.zombie = true;  // the manager may open it yet: closed, then free
  } else if (session_ == session) {
    l.used = false;
  }
  const int answer = l.opened;
  pthread_mutex_unlock(&mutex_);
  if (late) (void)put(NBT_ACCESSORY_CLOSE, index, 0, NULL, 0);
  errno = ok ? accessory_errno(answer) : error;
  return -1;
}

bool Accessory::receive(int index, Receive receive, void* user) {
  pthread_mutex_lock(&mutex_);
  Link* l = link(index);
  const bool ok = l && receive && l->opened == NBT_ACCESSORY_OK && !l->receiving && !l->aborted;
  if (ok) {
    l->receive = receive;
    l->user = user;
    l->receiving = true;
    l->why[0] = 0;
  }
  pthread_mutex_unlock(&mutex_);
  if (!ok) {
    errno = l ? EINVAL : EBADF;
    return false;
  }
  return put(NBT_ACCESSORY_RECEIVE, index, 0, NULL, 0);
}

bool Accessory::write(int index, const uint8_t* data, size_t size, int timeout_ms) {
  if (size && !data) {
    errno = EINVAL;
    return false;
  }
  size_t at = 0;
  do {
    const size_t n = size - at > NBT_ACCESSORY_BODY_MAX ? NBT_ACCESSORY_BODY_MAX : size - at;
    pthread_mutex_lock(&mutex_);
    Link* l = link(index);
    const uint32_t session = session_;
    if (!l || l->opened != NBT_ACCESSORY_OK || l->aborted) {
      errno = !l ? EBADF : l->aborted ? ECANCELED : EBADF;
      pthread_mutex_unlock(&mutex_);
      return false;
    }
    l->written = -1;
    pthread_mutex_unlock(&mutex_);
    bool ok = put(NBT_ACCESSORY_WRITE, index, 0, data + at, n);
    pthread_mutex_lock(&mutex_);
    ok = ok && wait(&l->written, timeout_ms, session, l);
    if (ok && l->written != NBT_ACCESSORY_OK) {
      errno = accessory_errno(l->written);
      ok = false;
    }
    pthread_mutex_unlock(&mutex_);
    if (!ok) return false;
    at += n;
  } while (at < size);
  return true;
}

void Accessory::abort(int index) {
  pthread_mutex_lock(&mutex_);
  Link* l = link(index);
  if (l) {
    l->aborted = true;
    if (l->receiving) snprintf(l->why, sizeof(l->why), "aborted");
    l->receiving = false;  // no callback from now on
    pthread_cond_broadcast(&answered_);
    settle(l);
  }
  pthread_mutex_unlock(&mutex_);
  if (l) (void)put(NBT_ACCESSORY_ABORT, index, 0, NULL, 0);
}

const char* Accessory::why(int index) const {
  return links_ && index >= 0 && index < static_cast<int>(NBT_ACCESSORY_LINKS) ? links_[index].why
                                                                               : "";
}

void Accessory::close(int index, int timeout_ms) {
  pthread_mutex_lock(&mutex_);
  Link* l = link(index);
  const uint32_t session = session_;
  if (l) {
    l->closed = -1;
    l->receiving = false;
    l->aborted = true;  // a write still waiting ends; wait() below is for CLOSED
    pthread_cond_broadcast(&answered_);
    settle(l);
  }
  pthread_mutex_unlock(&mutex_);
  if (!l) return;
  const bool sent = put(NBT_ACCESSORY_CLOSE, index, 0, NULL, 0);
  pthread_mutex_lock(&mutex_);
  if (session_ == session) {
    const bool closed = sent && wait(&l->closed, timeout_ms, session);
    if (session_ == session) {
      if (closed || !sent) {
        memset(l, 0, sizeof(*l));
      } else {
        l->zombie = true;  // free once CLOSED comes
      }
    }
  }
  pthread_mutex_unlock(&mutex_);
}

}  // namespace app
}  // namespace nbt
