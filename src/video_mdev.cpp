// SPDX-License-Identifier: MPL-2.0
#include "video_mdev.hpp"

#include <errno.h>
#include <string.h>

#ifdef __QNXNTO__
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>
#endif

namespace nbt {
namespace app {

void mdev_header(MdevHeader* header, MdevCode code, size_t length) {
  memset(header, 0, sizeof(*header));
  header->code = static_cast<uint32_t>(code);
  header->length = static_cast<uint32_t>(length);
}

void mdev_format(MdevFormat* format, int width, int height, int fps) {
  memset(format, 0, sizeof(*format));
  format->magic = 2;
  format->fourcc = 0x48323634; /* 'H264' as the plugin reads it */
  format->width = static_cast<uint32_t>(width);
  format->height = static_cast<uint32_t>(height);
  format->depth = 16;
  format->fps = static_cast<uint32_t>(fps);
}

#ifdef __QNXNTO__

bool MdevChannel::open(const char* path, unsigned wait_ms) {
  close();
  /* The plugin attaches the name when mm-renderer starts the input. */
  for (unsigned waited = 0;; waited += 10) {
    coid_ = name_open(path, 0);
    if (coid_ >= 0 || waited >= wait_ms) break;
    usleep(10000);
  }
  return coid_ >= 0;
}

int MdevChannel::send(MdevCode code, const struct iovec* parts, int count, unsigned timeout_ms) {
  if (coid_ < 0 || count < 0 || count > kPartsMax) return EINVAL;
  size_t length = 0;
  for (int i = 0; i < count; ++i) length += parts[i].iov_len;
  MdevHeader header;
  mdev_header(&header, code, length);
  iov_t iov[1 + kPartsMax];
  SETIOV(&iov[0], &header, sizeof(header));
  for (int i = 0; i < count; ++i) iov[1 + i] = parts[i];
  /* Bounded: a plugin that stops taking records must not hold the caller. */
  const uint64_t timeout_ns = static_cast<uint64_t>(timeout_ms) * 1000000u;
  TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &timeout_ns, NULL);
  const int rc = MsgSendvs_r(coid_, iov, 1 + count, NULL, 0);
  return rc >= 0 ? 0 : -rc;
}

void MdevChannel::close() {
  if (coid_ >= 0) name_close(coid_);
  coid_ = -1;
}

#else

bool MdevChannel::open(const char*, unsigned) { return false; }
int MdevChannel::send(MdevCode, const struct iovec*, int, unsigned) { return ENOTSUP; }
void MdevChannel::close() { coid_ = -1; }

#endif

}  // namespace app
}  // namespace nbt
