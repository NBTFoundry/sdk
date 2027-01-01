// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SRC_VIDEO_KD_PIXELS_HPP
#define NBT_APP_SRC_VIDEO_KD_PIXELS_HPP

#include <memory>

#include "nbt/app/video_kd.hpp"
#include "video_kd_times.hpp"

namespace nbt {
namespace app {

// The CPU pixel interface on the original NBT. Keep GLES private to the
// presenter: no guest GL entry points and no changes to KdWindow's probe API.
class KdPixels {
 public:
  KdPixels();
  ~KdPixels();

  // shader_dir is for the host test. Production always uses the firmware.
  bool open(const KdWindowConfig& config, char* why, size_t size, const char* shader_dir = NULL);
  bool present(const void* pixels, kd::Source source, int width, int height, size_t pitch,
               char* why, size_t size);
  void close();
  bool uses_gles() const { return upload_.get() != NULL; }
  int width() const { return window_.width(); }
  int height() const { return window_.height(); }
  // Every 10 s while pictures are late, after present(): where their time goes (GLES only)
  // and what they are.
  const char* late() const { return late_; }
  void report_every(unsigned ms) { times_.every(ms); }
  void describe(char* out, size_t size) const { window_.describe(out, size); }

 private:
  KdPixels(const KdPixels&);
  KdPixels& operator=(const KdPixels&);

  class Upload;
  KdWindow window_;
  std::unique_ptr<Upload> upload_;
  KdDeadline* deadline_;
  unsigned call_ms_;
  KdTimes times_;
  char late_[256];
};
}  // namespace app
}  // namespace nbt
#endif
