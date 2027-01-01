// SPDX-License-Identifier: MPL-2.0
// An application's pictures on the original NBT. Where the window cannot be
// locked (L15184A: its GLES 2 configs are not lockable), they go through a
// texture and the unit's own ContentShader binaries, read in place, as NBT
// Manager's menu does (its src/gui/screen_gles.cpp). First version:
// freedoom91-web in https://github.com/NBTFoundry/manager/issues/21
// The context is current on the thread that called open(): present() there too.
#include "video_kd_pixels.hpp"

#include <dlfcn.h>
#include <new>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "video_kd_rgba.hpp"

namespace nbt {
namespace app {
namespace {

const unsigned kShaderCompiler = 0x8DFA;
const unsigned kVertexShader = 0x8B31, kFragmentShader = 0x8B30, kNvPlatformBinary = 0x890B,
               kCompileStatus = 0x8B81, kLinkStatus = 0x8B82, kTexture2d = 0x0DE1, kRgba = 0x1908,
               kUnsignedByte = 0x1401, kFloat = 0x1406, kTriangleStrip = 0x0005,
               kColorBuffer = 0x4000, kRgb = 0x1907, kUnsignedShort565 = 0x8363;

const float kIdentity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
// The firmware vertex shader flips texture Y. The frame's first row goes on top.
const float kPosition[][2] = {{-1, 1}, {-1, -1}, {1, 1}, {1, -1}};
const float kTexcoord[][2] = {{0, 1}, {0, 0}, {1, 1}, {1, 0}};

uint64_t now_us() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint64_t>(t.tv_sec) * 1000000u + static_cast<uint64_t>(t.tv_nsec) / 1000u;
}

template <typename Symbol>
bool resolve(Symbol& symbol, const kd::Api& api, const char* name) {
  void* address = dlsym(api.gles, name);
  if (!address && api.eglGetProcAddress) {
    address = api.eglGetProcAddress(name);
  }
  static_assert(sizeof(address) == sizeof(symbol), "GLES symbol size");
  memcpy(&symbol, &address, sizeof(symbol));
  return symbol != NULL;
}

}  // namespace

class KdPixels::Upload {
 public:
  explicit Upload(const kd::Api& api)
      : gl_(), api_(api), position_(0), texcoord_(0), width_(0), height_(0), source_(kd::kXrgb8888), is565_(false), drawn_(false) {}
  bool open(const char* dir, char* why, size_t size);
  bool draw(const void* pixels, kd::Source source, int w, int h, size_t pitch, int target_w,
            int target_h, uint64_t (&at)[KdTimes::kSteps + 1], char* why, size_t size);

 private:
  struct Gl {
    unsigned (*GetError)();
    void (*GetIntegerv)(unsigned, int*);
    unsigned (*CreateShader)(unsigned);
    void (*ShaderBinary)(int, const unsigned*, unsigned, const void*, int);
    void (*GetShaderiv)(unsigned, unsigned, int*);
    unsigned (*CreateProgram)();
    void (*AttachShader)(unsigned, unsigned);
    void (*LinkProgram)(unsigned);
    void (*GetProgramiv)(unsigned, unsigned, int*);
    void (*UseProgram)(unsigned);
    int (*GetAttribLocation)(unsigned, const char*);
    int (*GetUniformLocation)(unsigned, const char*);
    void (*Uniform1i)(int, int);
    void (*Uniform1f)(int, float);
    void (*UniformMatrix4fv)(int, int, unsigned char, const float*);
    void (*GenTextures)(int, unsigned*);
    void (*BindTexture)(unsigned, unsigned);
    void (*TexParameteri)(unsigned, unsigned, int);
    void (*TexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
    void (*TexSubImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
    void (*EnableVertexAttribArray)(unsigned);
    void (*VertexAttribPointer)(unsigned, int, unsigned, unsigned char, int, const void*);
    void (*Viewport)(int, int, int, int);
    void (*DrawArrays)(unsigned, int, int);
  } gl_;

  bool load(const kd::Api& api, char* why, size_t size);
  unsigned shader(unsigned type, const char* dir, const char* stage, char* why, size_t size);
  bool configure(unsigned program, char* why, size_t size);
  bool checked(const char* step, char* why, size_t size) const;
  bool resize(kd::Source source, int w, int h, char* why, size_t size);
  const void* texels(const void* pixels, kd::Source source, int w, int h, size_t pitch);
  const kd::Api& api_;
  unsigned position_, texcoord_;
  int width_, height_;
  kd::Source source_;
  bool is565_;  // the texture takes RGB565 as it is
  bool drawn_;
  std::unique_ptr<uint32_t[]> copy_;
};

bool KdPixels::Upload::load(const kd::Api& api, char* why, size_t size) {
  if (!api.gles) {
    snprintf(why, size, "no GLES library");
    return false;
  }
#define NBT_PIXEL_GL(name)                            \
  if (!resolve(gl_.name, api, "gl" #name)) {          \
    snprintf(why, size, "GLES pixel needs gl" #name); \
    return false;                                     \
  }
  NBT_PIXEL_GL(GetError)
  NBT_PIXEL_GL(GetIntegerv)
  NBT_PIXEL_GL(CreateShader)
  NBT_PIXEL_GL(ShaderBinary)
  NBT_PIXEL_GL(CreateProgram)
  NBT_PIXEL_GL(AttachShader)
  NBT_PIXEL_GL(LinkProgram)
  NBT_PIXEL_GL(GetProgramiv)
  NBT_PIXEL_GL(UseProgram)
  NBT_PIXEL_GL(GetAttribLocation)
  NBT_PIXEL_GL(GetUniformLocation)
  NBT_PIXEL_GL(Uniform1i)
  NBT_PIXEL_GL(Uniform1f)
  NBT_PIXEL_GL(UniformMatrix4fv)
  NBT_PIXEL_GL(GenTextures)
  NBT_PIXEL_GL(BindTexture)
  NBT_PIXEL_GL(TexParameteri)
  NBT_PIXEL_GL(TexImage2D)
  NBT_PIXEL_GL(TexSubImage2D)
  NBT_PIXEL_GL(EnableVertexAttribArray)
  NBT_PIXEL_GL(VertexAttribPointer)
  NBT_PIXEL_GL(Viewport)
  NBT_PIXEL_GL(DrawArrays)
  if (!checked("entering GLES pixel setup", why, size)) {
    return false;
  }
  int compiler = -1;
  gl_.GetIntegerv(kShaderCompiler, &compiler);
  if (!checked("querying GL_SHADER_COMPILER", why, size)) {
    return false;
  }

  // ES 2.0 section 6.1.8: asking for COMPILE_STATUS without a compiler
  // generates INVALID_OPERATION, even after a successful binary load.
  if (compiler == 1) {
    NBT_PIXEL_GL(GetShaderiv)
  } else if (compiler != 0) {
    snprintf(why, size, "unexpected GL_SHADER_COMPILER %d", compiler);
    return false;
  }
#undef NBT_PIXEL_GL
  return true;
}

unsigned KdPixels::Upload::shader(unsigned type, const char* dir, const char* stage, char* why,
                                  size_t size) {
  char path[512];
  const int n = snprintf(path, sizeof(path), "%s/ContentShader_%s.shd", dir, stage);
  if (n < 0 || static_cast<size_t>(n) >= sizeof(path)) {
    snprintf(why, size, "GLES %s shader path too long", stage);
    return 0;
  }
  const size_t limit = 16 * 1024;
  std::unique_ptr<unsigned char[]> binary(new (std::nothrow) unsigned char[limit]);
  if (!binary) {
    snprintf(why, size, "no memory for GLES shader");
    return 0;
  }
  FILE* file = fopen(path, "rb");
  if (!file) {
    snprintf(why, size, "firmware GLES %s shader unavailable", stage);
    return 0;
  }
  const size_t bytes = fread(binary.get(), 1, limit, file);
  const bool ok = bytes && bytes < limit && feof(file) && !ferror(file);
  if (fclose(file) || !ok) {
    snprintf(why, size, "could not read firmware GLES %s shader", stage);
    return 0;
  }
  const unsigned id = gl_.CreateShader(type);
  if (!id || gl_.GetError()) {
    snprintf(why, size, "could not create GLES %s shader", stage);
    return 0;
  }
  gl_.ShaderBinary(1, &id, kNvPlatformBinary, binary.get(), static_cast<int>(bytes));
  unsigned error = gl_.GetError();
  int ready = 1;
  if (!error && gl_.GetShaderiv) {
    gl_.GetShaderiv(id, kCompileStatus, &ready);
    error = gl_.GetError();
  }
  if (error || ready != 1) {
    snprintf(why, size, "GLES %s binary refused (GL error 0x%x)", stage, error);
    return 0;
  }
  return id;
}

bool KdPixels::Upload::configure(unsigned program, char* why, size_t size) {
  const int position = gl_.GetAttribLocation(program, "a_Position");
  const int texcoord = gl_.GetAttribLocation(program, "a_TextureCoordinate");
  const int matrix = gl_.GetUniformLocation(program, "u_MVPMatrix");
  const int texture = gl_.GetUniformLocation(program, "tex0");
  const int alpha = gl_.GetUniformLocation(program, "u_ConstAlpha");
  if (position < 0 || texcoord < 0 || matrix < 0 || texture < 0 || alpha < 0) {
    snprintf(why, size, "GLES pixel shader interface differs on this unit");
    return false;
  }
  position_ = static_cast<unsigned>(position);
  texcoord_ = static_cast<unsigned>(texcoord);
  gl_.UseProgram(program);
  gl_.UniformMatrix4fv(matrix, 1, 0, kIdentity);
  gl_.Uniform1i(texture, 0);
  gl_.Uniform1f(alpha, 1);
  unsigned object = 0;
  gl_.GenTextures(1, &object);
  if (!object) {
    snprintf(why, size, "no GLES pixel texture");
    return false;
  }
  gl_.BindTexture(kTexture2d, object);
  gl_.TexParameteri(kTexture2d, 0x2800, 0x2600);  // magnification: nearest
  gl_.TexParameteri(kTexture2d, 0x2801, 0x2600);  // minification: nearest
  gl_.TexParameteri(kTexture2d, 0x2802, 0x812F);  // wrap S: clamp to edge
  gl_.TexParameteri(kTexture2d, 0x2803, 0x812F);  // wrap T: clamp to edge
  return checked("setting up the GLES pixel texture", why, size);
}

bool KdPixels::Upload::checked(const char* step, char* why, size_t size) const {
  const unsigned error = gl_.GetError();
  if (error) {
    snprintf(why, size, "%s (GL error 0x%x)", step, error);
    return false;
  }
  return true;
}

bool KdPixels::Upload::open(const char* dir, char* why, size_t size) {
  if (!load(api_, why, size)) return false;
  const unsigned vertex = shader(kVertexShader, dir, "vertex", why, size);
  if (!vertex) return false;
  const unsigned fragment = shader(kFragmentShader, dir, "fragment", why, size);
  if (!fragment) return false;
  const unsigned program = gl_.CreateProgram();
  if (!program || gl_.GetError()) {
    snprintf(why, size, "could not create GLES program");
    return false;
  }
  gl_.AttachShader(program, vertex);
  gl_.AttachShader(program, fragment);
  if (!checked("attaching GLES shaders", why, size)) return false;
  gl_.LinkProgram(program);
  if (!checked("linking GLES program", why, size)) return false;
  int linked = 0;
  gl_.GetProgramiv(program, kLinkStatus, &linked);
  if (!checked("querying GL_LINK_STATUS", why, size)) return false;
  if (linked != 1) {
    snprintf(why, size, "could not link GLES program (GL_LINK_STATUS %d)", linked);
    return false;
  }
  return configure(program, why, size);
}

// The texture and the copy of a picture of this kind and size.
bool KdPixels::Upload::resize(kd::Source source, int w, int h, char* why, size_t size) {
  // Invalidate both dimensions before resizing. A failed upload must
  // never pair a new buffer with the previous dimensions on a retry.
  width_ = height_ = 0;
  copy_.reset(new (std::nothrow) uint32_t[static_cast<size_t>(w) * h]);
  if (!copy_) {
    snprintf(why, size, "no memory for GLES texture");
    return false;
  }
  is565_ = source == kd::kRgb565;
  if (is565_) {
    gl_.TexImage2D(kTexture2d, 0, kRgb, w, h, 0, kRgb, kUnsignedShort565, NULL);
    is565_ = gl_.GetError() == 0;  // refused: converted, as XRGB8888 is
  }
  if (!is565_) gl_.TexImage2D(kTexture2d, 0, kRgba, w, h, 0, kRgba, kUnsignedByte, NULL);
  if (!checked("allocating GLES texture", why, size)) return false;
  width_ = w;
  height_ = h;
  source_ = source;
  return true;
}

// The picture as the texture takes it: RGB565 rows as they are, each at a multiple of 4 bytes
// (GLES's own rule), or R, G, B, 255 without padding.
const void* KdPixels::Upload::texels(const void* pixels, kd::Source source, int w, int h,
                                     size_t pitch) {
  if (!is565_) {
    to_rgba(copy_.get(), pixels, source, w, h, pitch);
    return copy_.get();
  }
  const size_t bytes = static_cast<size_t>(w) * 2, row = (bytes + 3) & ~static_cast<size_t>(3);
  if (pitch == row && reinterpret_cast<uintptr_t>(pixels) % 4 == 0) return pixels;
  unsigned char* out = reinterpret_cast<unsigned char*>(copy_.get());
  const unsigned char* in = static_cast<const unsigned char*>(pixels);
  for (int y = 0; y < h; ++y, in += pitch, out += row) memcpy(out, in, bytes);
  return copy_.get();
}

bool KdPixels::Upload::draw(const void* pixels, kd::Source source, int w, int h, size_t pitch,
                            int target_w, int target_h, uint64_t (&at)[KdTimes::kSteps + 1],
                            char* why, size_t size) {
  at[0] = now_us();
  if ((width_ != w || height_ != h || source_ != source) && !resize(source, w, h, why, size)) {
    return false;
  }
  const void* from = texels(pixels, source, w, h, pitch);
  at[KdTimes::kConvert + 1] = now_us();
  gl_.TexSubImage2D(kTexture2d, 0, 0, 0, w, h, is565_ ? kRgb : kRgba,
                    is565_ ? kUnsignedShort565 : kUnsignedByte, from);
  if (!checked("uploading GLES pixels", why, size)) return false;
  at[KdTimes::kUpload + 1] = now_us();
  const int scale = target_w / w < target_h / h ? target_w / w : target_h / h;
  api_.glClearColor(0, 0, 0, 1);
  api_.glClear(kColorBuffer);
  // An odd extra row belongs at the bottom, as in kd::blit.
  gl_.Viewport((target_w - w * scale) / 2, (target_h - h * scale + 1) / 2, w * scale, h * scale);
  gl_.EnableVertexAttribArray(position_);
  gl_.EnableVertexAttribArray(texcoord_);
  gl_.VertexAttribPointer(position_, 2, kFloat, 0, 0, kPosition);
  gl_.VertexAttribPointer(texcoord_, 2, kFloat, 0, 0, kTexcoord);
  gl_.DrawArrays(kTriangleStrip, 0, 4);
  if (!drawn_) api_.glFinish();
  if (!checked("drawing GLES pixels", why, size)) return false;
  at[KdTimes::kDraw + 1] = now_us();
  drawn_ = true;
  return true;
}

KdPixels::KdPixels() : deadline_(NULL), call_ms_(0), late_() {}
KdPixels::~KdPixels() {
  close();
}

void KdPixels::close() {
  upload_.reset();
  window_.close();
  deadline_ = NULL;
}

bool KdPixels::open(const KdWindowConfig& config, char* why, size_t size, const char* shader_dir) {
  close();
  if (window_.open(config, why, size)) return true;
  // Only retry when no safe locking path exists, before any window was
  // created. Keep the guard against an EGL config with no client API.
  if (!window_.lock_unavailable() || config.config_id != 0) return false;
  if (size) why[0] = 0;
  if (!window_.open(config, why, size, KdWindow::kGles2)) return false;
  deadline_ = config.deadline;
  call_ms_ = config.call_ms ? config.call_ms : 2000;
  upload_.reset(new (std::nothrow) Upload(window_.api()));
  if (!upload_) {
    snprintf(why, size, "no memory for GLES presenter");
    close();
    return false;
  }
  if (deadline_) deadline_->arm("loading the GLES pixel shaders", call_ms_);
  const bool ok =
      upload_->open(shader_dir ? shader_dir : "/opt/hmi/data/ro/common/shader", why, size);
  if (deadline_) deadline_->disarm();
  if (!ok) close();
  return ok;
}

bool KdPixels::present(const void* pixels, kd::Source source, int w, int h, size_t pitch, char* why,
                       size_t size) {
  if (!upload_) return window_.present(pixels, source, w, h, pitch, why, size);
  // Bound the conversion buffer and the last addressed source row even
  // for callers outside the runner's checked guest arena.
  if (!pixels || w <= 0 || h <= 0 || w > width() || h > height() || w > 4096 || h > 4096 ||
      (source != kd::kXrgb8888 && source != kd::kRgb565) ||
      pitch < static_cast<size_t>(w) * (source == kd::kXrgb8888 ? 4 : 2) ||
      pitch > static_cast<size_t>(-1) / static_cast<size_t>(h)) {
    snprintf(why, size, "invalid GLES frame %dx%d for window %dx%d", w, h, width(), height());
    return false;
  }
  if (deadline_) deadline_->arm("drawing a GLES pixel frame", call_ms_);
  uint64_t at[KdTimes::kSteps + 1];
  const bool ok = upload_->draw(pixels, source, w, h, pitch, width(), height(), at, why, size);
  if (deadline_) deadline_->disarm();
  if (!ok || !window_.swap_gles(why, size)) return false;
  at[KdTimes::kSwap + 1] = now_us();
  if (!times_.add(at, late_, sizeof(late_))) {
    late_[0] = 0;
  } else {
    const size_t used = strlen(late_);
    snprintf(late_ + used, sizeof(late_) - used, "; %dx%d %s, %u bytes a row", w, h,
             source == kd::kXrgb8888 ? "XRGB8888" : "RGB565", static_cast<unsigned>(pitch));
  }
  return true;
}

}  // namespace app
}  // namespace nbt
