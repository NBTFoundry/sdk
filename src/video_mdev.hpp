// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_MDEV_HPP
#define NBT_APP_SRC_VIDEO_MDEV_HPP

/* mm-renderer's push input, "mdevpush:/dev/name/local/<name>" (its
 * mdev_streamer plugin; NBT Manager's docs/head-unit-interfaces.md, "Video
 * decoding"): the plugin attaches <name> and takes one QNX message per
 * record, a 24-byte header then the payload:
 *   header   u32 reserved[4] (0), u32 code, u32 payload bytes
 *   kReset   u32 1: a new stream starts
 *   kFormat  u32 2, fourcc 'H264', width, height, depth 16, fps, 0, 0
 *   kConfig  the SPS and PPS, Annex B
 *   kPacket  u64 presentation time (us, CLOCK_MONOTONIC), one access unit
 * The send returns once the plugin has queued the record. */

#include <stddef.h>
#include <stdint.h>
#include <sys/uio.h>

namespace nbt {
namespace app {

enum MdevCode { kMdevFormat = 2, kMdevPacket = 3, kMdevConfig = 4, kMdevReset = 5 };

struct MdevHeader {
  uint32_t reserved[4];
  uint32_t code;
  uint32_t length;
};

struct MdevFormat {
  uint32_t magic, fourcc, width, height, depth, fps, zero[2];
};

void mdev_header(MdevHeader* header, MdevCode code, size_t length);
void mdev_format(MdevFormat* format, int width, int height, int fps);

/* The plugin's channel, on the head unit. */
class MdevChannel {
 public:
  MdevChannel() : coid_(-1) {}
  ~MdevChannel() { close(); }
  /* Waits up to `wait_ms` for the plugin to attach `path`. */
  bool open(const char* path, unsigned wait_ms);
  bool is_open() const { return coid_ >= 0; }
  /* One record: `parts` after its header. 0, or the errno: ETIMEDOUT when the
   * plugin did not take it within `timeout_ms`, others when it is gone. */
  int send(MdevCode code, const struct iovec* parts, int count, unsigned timeout_ms);
  void close();

  enum { kPartsMax = 4 };

 private:
  MdevChannel(const MdevChannel&);
  MdevChannel& operator=(const MdevChannel&);
  int coid_;
};

}  // namespace app
}  // namespace nbt

#endif
