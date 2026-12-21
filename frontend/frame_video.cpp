// SPDX-License-Identifier: MPL-2.0
#include "nbt/frontend/frame_video.hpp"

#include <stdlib.h>
#include <string.h>

#include "nbt/app/log.hpp"
#include "nbt/frontend/pixel_convert.hpp"

namespace nbt {
namespace frontend {

namespace {

const char kVertex[] =
    "attribute vec2 a_position;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  v_uv = a_uv;\n"
    "  gl_Position = vec4(a_position, 0.0, 1.0);\n"
    "}\n";

/* One program per filter and byte order, each with only its own work: the
 * head unit's GPU runs this for every pixel of the window, every frame.
 * Sharp: each texel keeps its colour across its middle and blends only over
 * the last output pixel at its edges (bilinear on moved coordinates). */
const char kHead[] =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
    "precision highp float;\n"
    "#else\n"
    "precision mediump float;\n"
    "#endif\n"
    "varying vec2 v_uv;\n"
    "uniform sampler2D u_texture;\n";
const char kSharpUv[] =
    "uniform vec2 u_size;\n"
    "uniform vec2 u_scale;\n"
    "void main() {\n"
    "  vec2 texel = v_uv * u_size;\n"
    "  vec2 f = fract(texel) - 0.5;\n"
    "  vec2 range = 0.5 - 0.5 / u_scale;\n"
    "  vec2 uv = (floor(texel) + (f - clamp(f, -range, range)) * u_scale + 0.5) / u_size;\n";
const char kPlainUv[] =
    "void main() {\n"
    "  vec2 uv = v_uv;\n";
const char kRgb[] = "  gl_FragColor = vec4(texture2D(u_texture, uv).rgb, 1.0);\n}\n";
const char kBgr[] = "  gl_FragColor = vec4(texture2D(u_texture, uv).bgr, 1.0);\n}\n";

GLuint compile(GLenum type, const char* const* sources, GLsizei count) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, count, sources, NULL);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[256] = "";
    glGetShaderInfoLog(shader, sizeof(log), NULL, log);
    app::log_info("frame shader: %s", log);
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

}  // namespace

FrameVideo::FrameVideo()
    : texture_(0),
      buffer_(0),
      width_(0),
      height_(0),
      texture_w_(0),
      texture_h_(0),
      texture_format_(kRgb565),
      texture_filter_(-1),
      staging_(NULL)
#if NBT_VIDEO_CPU_FRAMES
      ,
      cpu_(false)
#endif
{
  memset(programs_, 0, sizeof(programs_));
}

FrameVideo::~FrameVideo() {
  free(staging_);
}

/* The program for a filter and byte order, built at its first use. */
FrameVideo::Program* FrameVideo::program(bool sharp, bool bgr) {
  Program& p = programs_[(sharp ? 2 : 0) + (bgr ? 1 : 0)];
  if (p.id || p.failed) return p.id ? &p : NULL;
  const char* vertex[] = {kVertex};
  const char* fragment[] = {kHead, sharp ? kSharpUv : kPlainUv, bgr ? kBgr : kRgb};
  const GLuint vs = compile(GL_VERTEX_SHADER, vertex, 1);
  const GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, fragment, 3) : 0;
  GLint ok = 0;
  if (vs && fs) {
    p.id = glCreateProgram();
    glAttachShader(p.id, vs);
    glAttachShader(p.id, fs);
    glBindAttribLocation(p.id, kPosition, "a_position");
    glBindAttribLocation(p.id, kUv, "a_uv");
    glLinkProgram(p.id);
    glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
  }
  if (vs) glDeleteShader(vs);
  if (fs) glDeleteShader(fs);
  if (!ok) {
    if (p.id) glDeleteProgram(p.id);
    p.id = 0;
    p.failed = true;
    return NULL;
  }
  p.size = sharp ? glGetUniformLocation(p.id, "u_size") : -1;
  p.scale = sharp ? glGetUniformLocation(p.id, "u_scale") : -1;
  p.width = p.height = 0;
  p.sx = p.sy = 0.0f;
  glUseProgram(p.id);
  glUniform1i(glGetUniformLocation(p.id, "u_texture"), 0); /* kept by the program */
  return &p;
}

bool FrameVideo::init() {
#if !NBT_VIDEO_GL
  return init_cpu();  // nothing draws with GL there
#else
  staging_ = static_cast<unsigned char*>(malloc(kMaxWidth * kMaxHeight * 4));
  if (!staging_ || !program(false, false)) return false;
  glGenTextures(1, &texture_);
  glGenBuffers(1, &buffer_);
  /* Two triangles over the target rectangle (bottom left, bottom right, top
   * left, top right), one strip per rotation: the frame upright (row 0 at
   * the top), then turned a quarter counter-clockwise (row 0 on the left),
   * a half, three quarters (row 0 on the right). */
  static const GLfloat kQuad[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0,
                                  -1, -1, 0, 0, 1, -1, 0, 1, -1, 1, 1, 0, 1, 1, 1, 1,
                                  -1, -1, 1, 0, 1, -1, 0, 0, -1, 1, 1, 1, 1, 1, 0, 1,
                                  -1, -1, 1, 1, 1, -1, 1, 0, -1, 1, 0, 1, 1, 1, 0, 0};
  glBindBuffer(GL_ARRAY_BUFFER, buffer_);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  return true;
#endif
}

bool FrameVideo::init_cpu() {
#if NBT_VIDEO_CPU_FRAMES
  shutdown();
  staging_ = static_cast<unsigned char*>(malloc(kMaxWidth * kMaxHeight * 4));
  cpu_ = staging_ != NULL;
  return cpu_;
#else
  return false;
#endif
}

bool FrameVideo::cpu_frame(const void** pixels, int* width, int* height, size_t* pitch,
                           app::PixelLayout* layout) const {
#if NBT_VIDEO_CPU_FRAMES
  if (!cpu_ || !staging_ || !width_ || !height_) return false;
  const bool wide = texture_format_ == kXrgb8888;
  *pixels = staging_;
  *width = width_;
  *height = height_;
  *pitch = static_cast<size_t>(width_) * (wide ? 4 : 2);
  *layout = wide ? app::kPixelsXrgb8888 : app::kPixelsRgb565;
  return true;
#else
  (void)pixels, (void)width, (void)height, (void)pitch, (void)layout;
  return false;
#endif
}

#if NBT_VIDEO_CPU_FRAMES
/* init_cpu(): the frame into staging_, rows packed, 0RGB1555 as RGB565. */
bool FrameVideo::keep(const void* pixels, int width, int height, size_t pitch, PixelFormat format) {
  const size_t bpp = format == kXrgb8888 ? 4 : 2;
  const size_t row = static_cast<size_t>(width) * bpp;
  if (!staging_ || !pixels || width <= 0 || height <= 0 || width > kMaxWidth || height > kMaxHeight ||
      pitch < row) {
    return false;
  }
  const unsigned char* src = static_cast<const unsigned char*>(pixels);
  for (int y = 0; y < height; ++y) {
    if (format == k0rgb1555) {
      rgb1555_to_565(reinterpret_cast<const uint16_t*>(src + y * pitch),
                     reinterpret_cast<uint16_t*>(staging_ + y * row), static_cast<size_t>(width));
    } else {
      memcpy(staging_ + y * row, src + y * pitch, row);
    }
  }
  width_ = width;
  height_ = height;
  texture_format_ = format == kXrgb8888 ? kXrgb8888 : kRgb565;
  return true;
}
#endif

void FrameVideo::shutdown() {
  if (texture_) glDeleteTextures(1, &texture_);
  if (buffer_) glDeleteBuffers(1, &buffer_);
  for (size_t i = 0; i < sizeof(programs_) / sizeof(programs_[0]); ++i) {
    if (programs_[i].id) glDeleteProgram(programs_[i].id);
  }
  memset(programs_, 0, sizeof(programs_));
  texture_ = buffer_ = 0;
  texture_filter_ = -1;
  width_ = height_ = texture_w_ = texture_h_ = 0;
  free(staging_);
  staging_ = NULL;
#if NBT_VIDEO_CPU_FRAMES
  cpu_ = false;
#endif
}

bool FrameVideo::upload(const void* pixels, int width, int height, size_t pitch,
                        PixelFormat format) {
#if NBT_VIDEO_CPU_FRAMES
  if (cpu_) return keep(pixels, width, height, pitch, format);
#endif
  if (!texture_ || !pixels || width <= 0 || height <= 0 || width > kMaxWidth ||
      height > kMaxHeight) {
    return false;
  }
  const size_t bpp = format == kXrgb8888 ? 4 : 2;
  const size_t row = static_cast<size_t>(width) * bpp;
  if (pitch < row) return false;
  const unsigned char* src = static_cast<const unsigned char*>(pixels);
  const void* data = pixels;
  if (format == k0rgb1555) { /* to RGB565 */
    uint16_t* out = reinterpret_cast<uint16_t*>(staging_);
    for (int y = 0; y < height; ++y, out += width) {
      rgb1555_to_565(reinterpret_cast<const uint16_t*>(src + y * pitch), out,
                     static_cast<size_t>(width));
    }
    data = staging_;
  } else if (pitch != row) { /* GLES2 has no row length: pack the rows */
    for (int y = 0; y < height; ++y) memcpy(staging_ + y * row, src + y * pitch, row);
    data = staging_;
  }
  const bool wide = format == kXrgb8888;
  glBindTexture(GL_TEXTURE_2D, texture_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, wide ? 4 : 2);
  const PixelFormat stored = wide ? kXrgb8888 : kRgb565;
  if (width != texture_w_ || height != texture_h_ || stored != texture_format_) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, wide ? GL_RGBA : GL_RGB, width, height, 0,
                 wide ? GL_RGBA : GL_RGB, wide ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT_5_6_5, data);
    texture_w_ = width;
    texture_h_ = height;
    texture_format_ = stored;
    texture_filter_ = -1;
  } else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, wide ? GL_RGBA : GL_RGB,
                    wide ? GL_UNSIGNED_BYTE : GL_UNSIGNED_SHORT_5_6_5, data);
  }
  width_ = width;
  height_ = height;
  return true;
}

void FrameVideo::place(int window_w, int window_h, int w, int h, const FrameOptions& options,
                       int* out_x, int* out_y, int* out_w, int* out_h) {
  if (options.rotation & 1u) { /* on its side: the frame's height across */
    const int turned = w;
    w = h;
    h = turned;
  }
  int rw = window_w, rh = window_h;
  if (w > 0 && h > 0 && options.aspect != kAspectStretch) {
    const int k = window_w / w < window_h / h ? window_w / w : window_h / h;
    if (options.aspect == kAspectInteger && k >= 1) {
      rw = w * k;
      rh = h * k;
    } else {
      const double aspect =
          options.display_aspect > 0.0f ? options.display_aspect : static_cast<double>(w) / h;
      if (static_cast<double>(window_w) / window_h > aspect) {
        rw = static_cast<int>(window_h * aspect + 0.5);
      } else {
        rh = static_cast<int>(window_w / aspect + 0.5);
      }
    }
  }
  *out_x = (window_w - rw) / 2;
  *out_y = (window_h - rh) / 2;
  *out_w = rw;
  *out_h = rh;
}

void FrameVideo::draw(int window_w, int window_h, const FrameOptions& options, int* x, int* y,
                      int* w, int* h) {
  int rx = 0, ry = 0, rw = 0, rh = 0;
#if NBT_VIDEO_CPU_FRAMES
  if (cpu_) {  // no GL: only where it would go
    if (width_ && height_) place(window_w, window_h, width_, height_, options, &rx, &ry, &rw, &rh);
    if (x) *x = rx;
    if (y) *y = ry;
    if (w) *w = rw;
    if (h) *h = rh;
    return;
  }
#endif
  glViewport(0, 0, window_w, window_h);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  const bool sharp = options.filter == kFilterSharp;
  Program* p = texture_ && width_ && height_ ? program(sharp, texture_format_ == kXrgb8888) : NULL;
  if (!p && sharp && texture_ && width_) p = program(false, texture_format_ == kXrgb8888);
  if (p) {
    place(window_w, window_h, width_, height_, options, &rx, &ry, &rw, &rh);
    glViewport(rx, ry, rw, rh);
    glUseProgram(p->id);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    const GLint filter = options.filter == kFilterNearest ? GL_NEAREST : GL_LINEAR;
    if (filter != texture_filter_) { /* kept by the texture */
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
      texture_filter_ = filter;
    }
    if (p->size >= 0) {
      /* Output pixels per texel along the texture's axes: turned on its side,
       * its rows run across the screen's height. Sent when they change. */
      const unsigned side = options.rotation & 1u;
      const int across = side ? rh : rw, down = side ? rw : rh;
      GLfloat sx = static_cast<GLfloat>(across) / width_, sy = static_cast<GLfloat>(down) / height_;
      sx = sx > 1.0f ? sx : 1.0f;
      sy = sy > 1.0f ? sy : 1.0f;
      if (p->width != width_ || p->height != height_) {
        glUniform2f(p->size, static_cast<GLfloat>(width_), static_cast<GLfloat>(height_));
        p->width = width_;
        p->height = height_;
      }
      if (p->sx != sx || p->sy != sy) {
        glUniform2f(p->scale, sx, sy);
        p->sx = sx;
        p->sy = sy;
      }
    }
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glEnableVertexAttribArray(kPosition);
    glEnableVertexAttribArray(kUv);
    glVertexAttribPointer(kPosition, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), 0);
    glVertexAttribPointer(kUv, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          reinterpret_cast<const void*>(2 * sizeof(GLfloat)));
    glDrawArrays(GL_TRIANGLE_STRIP, static_cast<GLint>((options.rotation & 3u) * 4), 4);
    glDisableVertexAttribArray(kPosition);
    glDisableVertexAttribArray(kUv);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glViewport(0, 0, window_w, window_h);
  }
  if (x) *x = rx;
  if (y) *y = ry;
  if (w) *w = rw;
  if (h) *h = rh;
}

}  // namespace frontend
}  // namespace nbt
