// SPDX-License-Identifier: MPL-2.0
/* A separate fake stack for the SDK pixel tests. Keep probe and Manager tests on
 * the original one. The fake has no shader compiler and no glGetShaderiv. */
#include "fake_kd.c"

static unsigned error, attached;
static int tw, th, vx, vy, vw, vh, draws;
static const float *position, *uv;

int fake_gl_viewport(int x, int y, int w, int h) {
  return x == vx && y == vy && w == vw && h == vh;
}
int fake_gl_draws(void) {
  return draws;
}

unsigned glGetError(void) {
  unsigned e = error;
  error = 0;
  return e;
}

unsigned glCreateShader(unsigned type) {
  return type == 0x8B31 ? 1 : type == 0x8B30 ? 2 : 0;
}
void glShaderBinary(int n, const unsigned* ids, unsigned fmt, const void* data, int bytes) {
  const char* want = ids[0] == 1 ? "vertex" : "fragment";
  hang("shader");
  if (!current || n != 1 || fmt != 0x890B || bytes != (int)strlen(want) ||
      memcmp(want, data, strlen(want)) || named("NBT_FAKE_KD_FAIL", "shader"))
    error = 0x501;
}
unsigned glCreateProgram(void) {
  attached = 0;
  tw = th = 0;
  position = uv = NULL;
  return 3;
}
void glAttachShader(unsigned program, unsigned shader) {
  attached |= shader;
}
void glLinkProgram(unsigned program) {
  if (program != 3 || attached != 3) error = 0x502;
}
void glGetProgramiv(unsigned program, unsigned name, int* value) {
  *value = name == 0x8B82 && !named("NBT_FAKE_KD_FAIL", "link");
}
void glUseProgram(unsigned program) {}
int glGetAttribLocation(unsigned program, const char* name) {
  return !strcmp(name, "a_Position") ? 0 : !strcmp(name, "a_TextureCoordinate") ? 1 : -1;
}
int glGetUniformLocation(unsigned program, const char* name) {
  return !strcmp(name, "u_MVPMatrix")    ? 0
         : !strcmp(name, "tex0")         ? 1
         : !strcmp(name, "u_ConstAlpha") ? 2
                                         : -1;
}
void glUniform1i(int loc, int value) {}
void glUniform1f(int loc, float value) {}
void glUniformMatrix4fv(int loc, int count, unsigned char transpose, const float* value) {}
void glGenTextures(int n, unsigned* ids) {
  *ids = 4;
}
void glBindTexture(unsigned target, unsigned id) {}
void glTexParameteri(unsigned target, unsigned name, int value) {}
/* RGBA8888, or RGB565 as GLES 2 takes it (NBT_FAKE_KD_FAIL=565: refused). */
static int t565, uploads565;
int fake_gl_uploads565(void) {
  return uploads565;
}
void glTexImage2D(unsigned target, int level, int internal, int w, int h, int border, unsigned fmt,
                  unsigned type, const void* data) {
  const int as565 = internal == 0x1907 && fmt == 0x1907 && type == 0x8363;
  if (!current || (!as565 && (internal != 0x1908 || fmt != 0x1908 || type != 0x1401)) ||
      (as565 && named("NBT_FAKE_KD_FAIL", "565")) || named("NBT_FAKE_KD_FAIL", "texture")) {
    error = 0x505;
    return;
  }
  t565 = as565;
  tw = w;
  th = h;
}
/* Expose the unscaled RGBA upload through fake_kd_pixel. No rasterization. */
void glTexSubImage2D(unsigned target, int level, int x, int y, int w, int h, unsigned fmt,
                     unsigned type, const void* data) {
  if (!current || surface.bytes != 4 || x || y || !data || w <= 0 || h <= 0 || w != tw || h != th ||
      w > surface.width || h > surface.height || fmt != (t565 ? 0x1907 : 0x1908) ||
      type != (t565 ? 0x8363 : 0x1401) || (t565 && (uintptr_t)data % 2) ||
      named("NBT_FAKE_KD_FAIL", "upload")) {
    error = 0x501;
    return;
  }
  const char* slow = getenv("NBT_FAKE_GL_SLOW_UPLOAD_MS");
  if (slow) usleep((unsigned)atoi(slow) * 1000u);
  uploads565 += t565;
  for (int i = 0; t565 && i < h; ++i) {
    const unsigned short* row =
        (const unsigned short*)((const char*)data + i * ((w * 2 + 3) & ~3));
    for (int k = 0; k < w; ++k) {
      const unsigned v = row[k], rgba = 0xff000000u | (v & 31) * 255 / 31 << 16 |
                                        (v >> 5 & 63) * 255 / 63 << 8 | (v >> 11) * 255 / 31;
      memcpy(surface.pixels + (i * surface.width + k) * 4, &rgba, 4);
    }
  }
  for (int i = 0; !t565 && i < h; ++i)
    memcpy(surface.pixels + i * surface.width * 4, (const char*)data + i * w * 4, w * 4);
}
void glViewport(int x, int y, int w, int h) {
  vx = x;
  vy = y;
  vw = w;
  vh = h;
}
void glEnableVertexAttribArray(unsigned index) {}
void glVertexAttribPointer(unsigned i, int n, unsigned type, unsigned char norm, int stride,
                           const void* ptr) {
  if (i == 0) position = ptr;
  if (i == 1) uv = ptr;
}
void glDrawArrays(unsigned mode, int first, int n) {
  hang("draw");
  if (!current || mode != 5 || first || n != 4 || !position || !uv ||
      named("NBT_FAKE_KD_FAIL", "draw")) {
    error = 0x502;
    return;
  }
  /* The unit's vertex shader flips Y. */
  for (int i = 0; i < 8; ++i)
    if (position[i] != 2 * uv[i] - 1) error = 0x501;
  ++draws;
}
