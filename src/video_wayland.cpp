// SPDX-License-Identifier: MPL-2.0
// The panel window of the EntryNav2: a Wayland surface under the system's
// layer manager. Not written yet: programs run there without a screen.
#include "video_panel.hpp"

#ifdef NBT_ENTRYNAV2

#include "nbt/app/log.hpp"

namespace nbt {
namespace app {

bool panel_video_open(int surface_id, VideoNative* native, EGLDisplay* dpy, EGLSurface* surf,
                      EGLContext* ctx, int* win_w, int* win_h) {
  (void)native, (void)dpy, (void)surf, (void)ctx, (void)win_w, (void)win_h;
  log_info("display: no window on surface %d: this head unit's screen is not supported yet",
           surface_id);
  return false;
}

void panel_video_close(VideoNative* native, EGLDisplay* dpy, EGLSurface* surf, EGLContext* ctx) {
  (void)native, (void)dpy, (void)surf, (void)ctx;
}

}  // namespace app
}  // namespace nbt

#endif /* NBT_ENTRYNAV2 */
