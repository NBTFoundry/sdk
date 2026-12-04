// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_RENDERER_HPP
#define NBT_APP_SRC_VIDEO_RENDERER_HPP
/* The car's mm-renderer for the video pipeline (video_mmr.cpp). iDrive starts
 * it only with CarPlay: on a car without CarPlay, or one whose CarPlay was
 * switched off by a software update, nothing answers and the picture stays
 * black. Then the SDK starts the car's own, with its factory environment, and
 * stops it when the process that started it exits (a later process adopts one
 * an earlier one left: the pid is noted in /dev/shmem, cleared at boot).
 * NBT_VIDEO_RENDERER=0: never start one. */
#include <stddef.h>

namespace nbt {
namespace app {

/* Whether to start one now: never while one runs or after this process tried;
 * at once without CarPlay coded (`coded`: carplay.ini exists); with it only
 * once the head unit has been up `boot_s` seconds (iDrive starts its own with
 * CarPlay at boot). */
bool renderer_should_start(bool coded, bool running, bool tried, unsigned uptime_s,
                           unsigned boot_s);

/* Whether an executable path (/proc/<pid>/exefile, a trailing newline
 * allowed) is mm-renderer's. */
bool renderer_path_is(const char* exe, size_t size);

/* Head unit: starts one when none answers and renderer_should_start() says
 * so. Nothing on a desktop. */
void renderer_ensure();

}  // namespace app
}  // namespace nbt

#endif
