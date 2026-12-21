// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_FRONTEND_FRAME_VIDEO_HPP
#define NBT_FRONTEND_FRAME_VIDEO_HPP

#include <GLES2/gl2.h>
#include <stddef.h>
#include <stdint.h>

#include "nbt/app/video.hpp"

namespace nbt {
namespace frontend {

enum PixelFormat { kRgb565, kXrgb8888, k0rgb1555 };

/* How a frame fills the window: at its display aspect (4:3 for most
 * consoles), at an integer scale with square pixels, or stretched. */
enum Aspect { kAspectDisplay, kAspectInteger, kAspectStretch };
/* Sharp: crisp pixels with smoothed edges at any scale; smooth: bilinear;
 * nearest: plain point sampling. */
enum Filter { kFilterSharp, kFilterSmooth, kFilterNearest };

struct FrameOptions {
  Aspect aspect;
  Filter filter;
  float display_aspect; /* width / height when shown (turned); 0: the frame's own */
  /* Quarter turns counter-clockwise, 0 to 3 (libretro's SET_ROTATION: an
   * arcade game made for a vertical screen); the frame's row 0 is then on
   * the left for 1, at the bottom for 2, on the right for 3. */
  unsigned rotation;
};

/* A software-rendered frame (an emulator's) drawn on the current OpenGL ES 2
 * context: uploaded as a texture, then scaled into the window on black. On a
 * window shown by present_pixels() alone (VideoEgl::cpu_only(): the original
 * NBT) it only keeps the frame for the CPU (init_cpu(), cpu_frame()): the
 * application shows it with ui::Window::present_over(), placed by place(),
 * each pixel the nearest of the frame's (the filters are GL's). */
class FrameVideo {
 public:
  enum { kMaxWidth = 1024, kMaxHeight = 1024 };

  FrameVideo();
  ~FrameVideo();
  /* With the context current. On the original NBT's builds (NBT_VIDEO_GL
   * 0) init_cpu(). */
  bool init();
  /* Without GL: upload() keeps a copy of each frame (0RGB1555 as RGB565), for
   * cpu_frame(); draw() draws nothing, it only gives the rectangle. Where
   * NBT_VIDEO_CPU_FRAMES is 0 (NBT Evo) it fails. */
  bool init_cpu();
  void shutdown();
#if NBT_VIDEO_CPU_FRAMES
  bool ready() const { return cpu_ ? staging_ != NULL : texture_ != 0; }
#else
  bool ready() const { return texture_ != 0; }
#endif
  /* init_cpu()'s last frame: its pixels, size, row pitch and layout; false
   * before the first, or without init_cpu(). */
  bool cpu_frame(const void** pixels, int* width, int* height, size_t* pitch,
                 app::PixelLayout* layout) const;

  /* A frame of `width` x `height` pixels, `pitch` bytes per row; false when
   * it is larger than kMaxWidth x kMaxHeight. */
  bool upload(const void* pixels, int width, int height, size_t pitch, PixelFormat format);
  /* Clears the window and draws the last frame; the rectangle it took. */
  void draw(int window_w, int window_h, const FrameOptions& options, int* x = 0, int* y = 0,
            int* w = 0, int* h = 0);
  int width() const { return width_; }
  int height() const { return height_; }

  /* Where a frame of w x h goes in a window of window_w x window_h. */
  static void place(int window_w, int window_h, int w, int h, const FrameOptions& options,
                    int* out_x, int* out_y, int* out_w, int* out_h);

 private:
  FrameVideo(const FrameVideo&);
  FrameVideo& operator=(const FrameVideo&);

  enum { kPosition = 0, kUv = 1 }; /* attribute locations, in every program */
  struct Program {
    GLuint id;
    bool failed;
    GLint size, scale;  /* uniforms of the sharp filter; -1 without it */
    int width, height;  /* what they hold */
    GLfloat sx, sy;
  };
  Program* program(bool sharp, bool bgr);
  bool keep(const void* pixels, int width, int height, size_t pitch, PixelFormat format);

  Program programs_[4]; /* by filter (plain, sharp) and byte order (RGB, BGR) */
  GLuint texture_, buffer_;
  int width_, height_, texture_w_, texture_h_;
  PixelFormat texture_format_;
  GLint texture_filter_; /* the texture's filter, -1 not set yet */
  unsigned char* staging_; /* rows packed tightly for upload */
#if NBT_VIDEO_CPU_FRAMES
  bool cpu_;           /* init_cpu(): staging_ holds the last frame, texture_format_ its layout */
#endif
};

}  // namespace frontend
}  // namespace nbt

#endif /* NBT_FRONTEND_FRAME_VIDEO_HPP */
