// SPDX-License-Identifier: MPL-2.0
/* A Frame on the screen with OpenGL ES 2 (nbt/ui/gl_presenter.hpp). */
#include "nbt/ui/gl_presenter.hpp"

#include <GLES2/gl2.h>
#include <stdlib.h>
#include <string.h>

namespace nbt {
namespace ui {
namespace {

const char* const kVertex =
    "attribute vec2 a_pos;\n"
    "attribute vec2 a_uv;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  gl_Position = vec4(a_pos, 0.0, 1.0);\n"
    "  v_uv = a_uv;\n"
    "}\n";
/* A frame is B, G, R, X (or A) in memory: uploaded as RGBA, swizzled here.
 * u_alpha 0: opaque; 1: the frame's alpha. */
const char* const kFragment =
    "precision mediump float;\n"
    "uniform sampler2D u_tex;\n"
    "uniform float u_alpha;\n"
    "varying vec2 v_uv;\n"
    "void main() {\n"
    "  vec4 c = texture2D(u_tex, v_uv);\n"
    "  gl_FragColor = vec4(c.bgr, mix(1.0, c.a, u_alpha));\n"
    "}\n";

GLuint compile(GLenum type, const char* source) {
  const GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &source, NULL);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    glDeleteShader(s);
    return 0;
  }
  return s;
}

}  // namespace

GlPresenter::GlPresenter()
    : width_(0),
      height_(0),
      scratch_(NULL),
      texture_(0),
      program_(0),
      buffer_(0),
      a_pos_(-1),
      a_uv_(-1),
      u_tex_(-1),
      u_alpha_(-1),
      restore_(false) {}

GlPresenter::~GlPresenter() {
  shutdown();
}

bool GlPresenter::init(size_t width, size_t height) {
  shutdown();
  if (!width || !height || width > 4096 || height > 4096) return false;
  scratch_ = static_cast<unsigned char*>(malloc(width * height * 4));
  if (!scratch_) return false;
  width_ = width;
  height_ = height;
  const GLuint vs = compile(GL_VERTEX_SHADER, kVertex);
  const GLuint fs = compile(GL_FRAGMENT_SHADER, kFragment);
  if (!vs || !fs) {
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    shutdown();
    return false;
  }
  const GLuint program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  if (!linked) {
    glDeleteProgram(program);
    shutdown();
    return false;
  }
  program_ = program;
  a_pos_ = glGetAttribLocation(program, "a_pos");
  a_uv_ = glGetAttribLocation(program, "a_uv");
  u_tex_ = glGetUniformLocation(program, "u_tex");
  u_alpha_ = glGetUniformLocation(program, "u_alpha");
  // The whole window; the texture's first row at the top.
  const GLfloat quad[] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0, 1, 1, 1, 0};
  GLuint b = 0;
  glGenBuffers(1, &b);
  buffer_ = b;
  glBindBuffer(GL_ARRAY_BUFFER, buffer_);
  glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
  // No buffer left bound: an application's client-side arrays (a GL 1 shim's)
  // would read from it.
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  GLuint t = 0;
  glGenTextures(1, &t);
  texture_ = t;
  glBindTexture(GL_TEXTURE_2D, texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(width), static_cast<GLsizei>(height),
               0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  if (glGetError() != GL_NO_ERROR) {
    shutdown();
    return false;
  }
  return true;
}

void GlPresenter::save(Saved& s) const {
  glGetIntegerv(GL_CURRENT_PROGRAM, &s.program);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s.buffer);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &s.active);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.texture);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &s.unpack);
  glGetIntegerv(GL_VIEWPORT, s.viewport);
  glGetIntegerv(GL_SCISSOR_BOX, s.scissor_box);
  glGetIntegerv(GL_BLEND_SRC_RGB, &s.blend_func[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &s.blend_func[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &s.blend_func[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &s.blend_func[3]);
  s.attribs[0] = s.attribs[1] = 0;
  if (a_pos_ >= 0)
    glGetVertexAttribiv(static_cast<GLuint>(a_pos_), GL_VERTEX_ATTRIB_ARRAY_ENABLED, &s.attribs[0]);
  if (a_uv_ >= 0)
    glGetVertexAttribiv(static_cast<GLuint>(a_uv_), GL_VERTEX_ATTRIB_ARRAY_ENABLED, &s.attribs[1]);
  s.blend = glIsEnabled(GL_BLEND);
  s.scissor = glIsEnabled(GL_SCISSOR_TEST);
  s.depth = glIsEnabled(GL_DEPTH_TEST);
  s.cull = glIsEnabled(GL_CULL_FACE);
}

void GlPresenter::put_back(const Saved& s) const {
  if (a_pos_ >= 0 && s.attribs[0]) glEnableVertexAttribArray(static_cast<GLuint>(a_pos_));
  if (a_uv_ >= 0 && s.attribs[1]) glEnableVertexAttribArray(static_cast<GLuint>(a_uv_));
  glUseProgram(static_cast<GLuint>(s.program));
  glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(s.buffer));
  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(s.texture));
  glActiveTexture(static_cast<GLenum>(s.active));
  glPixelStorei(GL_UNPACK_ALIGNMENT, s.unpack);
  glViewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
  glScissor(s.scissor_box[0], s.scissor_box[1], s.scissor_box[2], s.scissor_box[3]);
  glBlendFuncSeparate(static_cast<GLenum>(s.blend_func[0]), static_cast<GLenum>(s.blend_func[1]),
                      static_cast<GLenum>(s.blend_func[2]), static_cast<GLenum>(s.blend_func[3]));
  if (s.blend)
    glEnable(GL_BLEND);
  else
    glDisable(GL_BLEND);
  if (s.scissor)
    glEnable(GL_SCISSOR_TEST);
  else
    glDisable(GL_SCISSOR_TEST);
  if (s.depth)
    glEnable(GL_DEPTH_TEST);
  else
    glDisable(GL_DEPTH_TEST);
  if (s.cull)
    glEnable(GL_CULL_FACE);
  else
    glDisable(GL_CULL_FACE);
}

void GlPresenter::upload(const Frame& frame, const Area& a) {
  if (!texture_ || !frame.valid() || frame.width != width_ || frame.height != height_ ||
      a.empty() || a.x >= width_ || a.y >= height_) {
    return;
  }
  Saved saved;
  if (restore_) {
    save(saved);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  }
  const size_t w = a.x + a.width <= width_ ? a.width : width_ - a.x;
  const size_t h = a.y + a.height <= height_ ? a.height : height_ - a.y;
  const unsigned char* src = frame.pixels + a.y * frame.stride + a.x * 4;
  glBindTexture(GL_TEXTURE_2D, texture_);
  if (w == width_ && frame.stride == width_ * 4) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, static_cast<GLint>(a.y), static_cast<GLsizei>(w),
                    static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, src);
  } else {
    // OpenGL ES 2 has no row length: the area's rows, packed.
    for (size_t r = 0; r < h; ++r) memcpy(scratch_ + r * w * 4, src + r * frame.stride, w * 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(a.x), static_cast<GLint>(a.y),
                    static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE,
                    scratch_);
  }
  if (restore_) put_back(saved);
}

void GlPresenter::upload(const Frame& frame) {
  const Area all = {0, 0, frame.width, frame.height};
  upload(frame, all);
}

void GlPresenter::draw(int viewport_width, int viewport_height, bool blend, const Area* areas,
                       size_t count) {
  if (!program_) return;
  Saved saved;
  if (restore_) {
    save(saved);
    glDisable(GL_CULL_FACE);
  }
  glViewport(0, 0, viewport_width, viewport_height);
  glDisable(GL_DEPTH_TEST);
  if (blend) {
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  } else {
    glDisable(GL_BLEND);
  }
  glUseProgram(program_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture_);
  glUniform1i(u_tex_, 0);
  glUniform1f(u_alpha_, blend ? 1.0f : 0.0f);
  glBindBuffer(GL_ARRAY_BUFFER, buffer_);
  glEnableVertexAttribArray(static_cast<GLuint>(a_pos_));
  glEnableVertexAttribArray(static_cast<GLuint>(a_uv_));
  glVertexAttribPointer(static_cast<GLuint>(a_pos_), 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), 0);
  glVertexAttribPointer(static_cast<GLuint>(a_uv_), 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                        reinterpret_cast<const void*>(2 * sizeof(GLfloat)));
  if (areas) {
    // Each area scaled to the viewport, rounded outwards; GL counts rows
    // from the bottom.
    glEnable(GL_SCISSOR_TEST);
    for (size_t i = 0; i < count && width_ && height_; ++i) {
      const Area& a = areas[i];
      const size_t vw = static_cast<size_t>(viewport_width),
                   vh = static_cast<size_t>(viewport_height);
      const size_t x0 = a.x * vw / width_, y0 = a.y * vh / height_;
      const size_t x1 = ((a.x + a.width) * vw + width_ - 1) / width_;
      const size_t y1 = ((a.y + a.height) * vh + height_ - 1) / height_;
      if (x1 <= x0 || y1 <= y0 || y1 > vh) continue;
      glScissor(static_cast<GLint>(x0), static_cast<GLint>(vh - y1), static_cast<GLsizei>(x1 - x0),
                static_cast<GLsizei>(y1 - y0));
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glDisable(GL_SCISSOR_TEST);
  } else {
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glDisableVertexAttribArray(static_cast<GLuint>(a_pos_));
  glDisableVertexAttribArray(static_cast<GLuint>(a_uv_));
  if (blend) glDisable(GL_BLEND);
  if (restore_) {
    put_back(saved);
  } else {
    glBindBuffer(GL_ARRAY_BUFFER, 0);
  }
}

void GlPresenter::shutdown() {
  if (texture_) {
    GLuint t = texture_;
    glDeleteTextures(1, &t);
  }
  if (buffer_) {
    GLuint b = buffer_;
    glDeleteBuffers(1, &b);
  }
  if (program_) glDeleteProgram(program_);
  texture_ = buffer_ = program_ = 0;
  free(scratch_);
  scratch_ = NULL;
  width_ = height_ = 0;
}

}  // namespace ui
}  // namespace nbt
