// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_MMR_HPP
#define NBT_APP_SRC_VIDEO_MMR_HPP

/* The head unit's video pipeline (docs/video.md): an mm-renderer context of
 * this process, its screen writer on a LayerManager surface and its push
 * input on an mdev name of this process, built as iDrive's CarPlay builds its
 * own (NBT Manager's docs/head-unit-interfaces.md, "Video decoding"). Head
 * unit only; the client libraries are the car's, opened at run time. */

#include <stddef.h>

#include "nbt/app/video_decoder.hpp"

namespace nbt {
namespace app {

class MmrPipeline {
 public:
  MmrPipeline();
  ~MmrPipeline();
  /* `mdev_path`: /dev/name/local/<name>, attached by the input. */
  bool open(const char* mdev_path, const VideoStream& stream, const VideoPlacement& where,
            unsigned queue_capacity);
  void close();

 private:
  MmrPipeline(const MmrPipeline&);
  MmrPipeline& operator=(const MmrPipeline&);
  bool parent_window(VideoPlacement& where); /* fills a size of 0 with the panel's */

  void* connection_;
  void* context_;
  void* screen_;
  void* window_;
  int output_, input_;
  char name_[48];
};

}  // namespace app
}  // namespace nbt

#endif
