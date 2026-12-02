// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_MMR_HPP
#define NBT_APP_SRC_VIDEO_MMR_HPP

/* The head unit's video pipeline (docs/video.md): an mm-renderer context of
 * this process, its screen writer on a LayerManager surface and its push
 * input on an mdev name of this process, built as iDrive's CarPlay builds its
 * own (NBT Manager's docs/head-unit-interfaces.md, "Video decoding"). Head
 * unit only; the client libraries are the car's, opened at run time. */

#include <pthread.h>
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
  /* Logs mm-renderer's events since the last call (its state, speed and
   * errors, as numbers), each change once, and the windows that join the
   * group. Not while open() or close() runs. */
  void log_events();

 private:
  MmrPipeline(const MmrPipeline&);
  MmrPipeline& operator=(const MmrPipeline&);
  /* Fills a size of 0 with the panel's; `dest` where the picture goes. */
  bool parent_window(VideoPlacement& where, const VideoStream& stream, int dest[4]);
  void window_events(); /* under events_ */

  void* connection_;
  void* context_;
  void* screen_;
  void* window_;
  void* child_; /* the screen writer's window, as this context sees it */
  void* event_;
  int output_, input_;
  int last_event_[3];
  pthread_mutex_t events_; /* log_events() from the sending thread, close() */
  char name_[48];
};

}  // namespace app
}  // namespace nbt

#endif
