// SPDX-License-Identifier: MPL-2.0
/* A Frame on the screen with OpenGL ES 2: a texture the frame's changed
 * areas go to (only those: the upload is what costs on the head unit), drawn
 * as one quad over the window, opaque or blended over the application's own
 * picture. Used by ui::Window; an application with its own GL loop uses it
 * directly. The window's context must be current. No LVGL. */
#ifndef NBT_UI_GL_PRESENTER_HPP
#define NBT_UI_GL_PRESENTER_HPP

#include <stddef.h>

#include "nbt/ui/frame.hpp"

namespace nbt {
namespace ui {

class GlPresenter {
 public:
  GlPresenter();
  ~GlPresenter();

  /* The texture, `width` x `height`, and the shader; false on a GL error. */
  bool init(size_t width, size_t height);
  void shutdown();
  bool ready() const { return program_ != 0; }

  /* `area` of `frame` (as big as the texture) into the texture. */
  void upload(const Frame& frame, const Area& area);
  /* The whole frame. */
  void upload(const Frame& frame);
  /* The texture over the viewport. `blend`: by its alpha (ARGB8888, a page
   * over the application's picture), else opaque. `areas` (frame pixels):
   * only those parts of it, the rest left as it is (a notice over a game:
   * no blending over the whole screen); NULL: all of it. */
  void draw(int viewport_width, int viewport_height, bool blend = false, const Area* areas = NULL,
            size_t count = 0);
  /* upload() and draw() put back the GL state they change: for an
   * application whose own GL code counts on its state staying as it set it
   * (a GL 1 shim's). A few state reads each time (in a guest, a round trip
   * each). Off by default. */
  void set_restore(bool on) { restore_ = on; }

 private:
  struct Saved {
    int program, buffer, active, texture, unpack;
    int viewport[4], scissor_box[4], blend_func[4], attribs[2];
    unsigned char blend, scissor, depth, cull;
  };
  void save(Saved& s) const;
  void put_back(const Saved& s) const;

  GlPresenter(const GlPresenter&);
  GlPresenter& operator=(const GlPresenter&);

  size_t width_, height_;
  unsigned char* scratch_;
  unsigned texture_, program_, buffer_;
  int a_pos_, a_uv_, u_tex_, u_alpha_;
  bool restore_;
};

}  // namespace ui
}  // namespace nbt

#endif  // NBT_UI_GL_PRESENTER_HPP
