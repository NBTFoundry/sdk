// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_PANEL_HPP
#define NBT_APP_SRC_VIDEO_PANEL_HPP

#include "nbt/app/video.hpp"

/* Which window VideoEgl opens: the desktop's (X11), or on a head unit with
 * OpenGL ES 2 the panel's (NBT Evo: video_qnx.cpp; EntryNav2:
 * video_wayland.cpp). The original NBT has neither (video_kd.cpp). */
#if !defined(__QNXNTO__) && !defined(NBT_ENTRYNAV2)
#define NBT_VIDEO_DESKTOP 1
#else
#define NBT_VIDEO_DESKTOP 0
#endif

namespace nbt {
namespace app {

#if !NBT_VIDEO_DESKTOP && !defined(__X86__)
/* Opens the panel window and an ES2 context made current. */
bool panel_video_open(int surface_id, VideoNative* native, EGLDisplay* dpy, EGLSurface* surf,
                      EGLContext* ctx, int* win_w, int* win_h);
void panel_video_close(VideoNative* native, EGLDisplay* dpy, EGLSurface* surf, EGLContext* ctx);
#endif
#ifdef NBT_ENTRYNAV2
/* After each frame: takes what the compositor has sent, or it cuts off a
 * program that never reads. */
void panel_video_swapped(VideoNative* native);
#endif

}  // namespace app
}  // namespace nbt

#endif /* NBT_APP_SRC_VIDEO_PANEL_HPP */
