// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_FRONTEND_OVERLAY_HPP
#define NBT_FRONTEND_OVERLAY_HPP

#include <GLES2/gl2.h>
#include <stddef.h>
#include <stdint.h>

#include "nbt/app/video.hpp"

namespace nbt {
namespace frontend {

/* Text (printable ASCII, an 8x8 bitmap font scaled up) and filled boxes
 * drawn over whatever the window holds: an emulator's frame or an
 * application's own OpenGL ES 2 renderer. Its program, texture and buffer are
 * its own; begin() saves the state it changes and end() restores it (program,
 * array buffer, texture 0, blending, depth, scissor and culling, viewport, and
 * whether attributes 0-2 are enabled; their pointers are left as it set them).
 * Both happen only in a frame that draws something. Colours are 0xRRGGBBAA.
 *
 * On a picture drawn by the CPU (a window shown by present_pixels() alone:
 * the original NBT) begin_pixels() takes begin()'s place: box() and text()
 * then blend into those pixels, without GL and without init(). On the
 * original NBT's builds (NBT_VIDEO_GL 0) init() fails without a GL call. */
class Overlay {
 public:
  enum { kGlyph = 8, kMaxQuads = 2048 };

  Overlay();
  ~Overlay();
  bool init();
  void shutdown();
  bool ready() const { return program_ != 0; }

  /* false: for a caller that sets all its state before each of its draws.
   * The state is then neither read nor put back (attributes 0-2 end disabled,
   * no array buffer bound, blending on); reading it costs a guest a round
   * trip per value. */
  void set_restore(bool restore) { restore_ = restore; }

  void begin(int window_w, int window_h);
  /* `width` x `height` pixels, B, G, R, X in memory (XRGB8888, as
   * present_pixels() takes them), rows `pitch` bytes apart, drawn into until
   * end(). Nothing where NBT_VIDEO_CPU_FRAMES is 0 (NBT Evo). */
  void begin_pixels(void* pixels, int width, int height, size_t pitch);
  void box(int x, int y, int w, int h, uint32_t rgba);
  /* At (x, y) the top left corner; `scale` pixels per font pixel. */
  void text(int x, int y, int scale, const char* text, uint32_t rgba);
  void end();

  static int text_width(const char* text, int scale);
  /* A scale for text on a window this high: about 30 lines of text. */
  static int scale_for(int window_h);

 private:
  Overlay(const Overlay&);
  Overlay& operator=(const Overlay&);

  void quad(float x0, float y0, float x1, float y1, int glyph, uint32_t rgba);
  void cpu_box(int x, int y, int w, int h, uint32_t rgba);
  void flush();
  void enter();

  GLuint program_, texture_, buffer_;
  GLint position_, uv_, color_, sampler_, window_;
  float* vertices_;
  size_t quads_;
  int window_w_, window_h_;
  /* The state begin() changed, for end(). */
  GLint saved_program_, saved_buffer_, saved_texture_, saved_active_, saved_viewport_[4];
  GLint saved_src_rgb_, saved_dst_rgb_, saved_src_alpha_, saved_dst_alpha_;
  GLboolean saved_blend_, saved_depth_, saved_scissor_, saved_cull_;
  GLint saved_enabled_[3];
  bool begun_, entered_, restore_;
#if NBT_VIDEO_CPU_FRAMES
  unsigned char* cpu_pixels_; /* begin_pixels(), until end() */
  size_t cpu_pitch_;
#endif
};

}  // namespace frontend
}  // namespace nbt

#endif /* NBT_FRONTEND_OVERLAY_HPP */
