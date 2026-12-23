/* SPDX-License-Identifier: MPL-2.0 */
/* NBT_RUNNER_FAKE_GL=1: video without a window and an OpenGL ES 2.0 that
 * records what it is given, for testing the guest GL stream where there is no
 * GPU (the QNX 6.5 VM). Calls it does not record return 0. */
#include "fake_gl.h"

#include <GLES2/gl2.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static struct {
  unsigned frames, draws, vertices, shaders, shader_bytes, buffers, buffer_bytes;
  uint32_t buffer_sum;
  float last_uniform;
  GLuint next_name;
  unsigned cpu_frames;
  int32_t cpu_w, cpu_h;
  uint32_t cpu_sum; /* of the last CPU frame */
} rec;

static void report_cpu(const char* when) {
  printf("fake-video: %s: %u frames from the CPU, last %dx%d sum %08x\n", when, rec.cpu_frames, (int)rec.cpu_w,
         (int)rec.cpu_h, (unsigned)rec.cpu_sum);
  fflush(stdout);
}

static void report(const char* when) {
  printf("fake-gl: %s: %u frames, %u draws (%u vertices), %u shaders (%u bytes), %u buffers (%u bytes, sum %08x),"
         " last uniform %.3f\n",
         when, rec.frames, rec.draws, rec.vertices, rec.shaders, rec.shader_bytes, rec.buffers, rec.buffer_bytes,
         (unsigned)rec.buffer_sum, rec.last_uniform);
  fflush(stdout);
}

static int32_t video_open(int32_t surface, int32_t* w, int32_t* h) {
  (void)surface;
  *w = 800;
  *h = 480;
  return 0;
}
static void video_swap(void) {
  if (++rec.frames == 1 || rec.frames % 100 == 0) report("swap");
}
static void video_swap_interval(int32_t interval) {
  printf("fake-gl: swap interval %d\n", (int)interval);
  fflush(stdout);
}
static void video_close(void) {
  report("closed");
  if (rec.cpu_frames) report_cpu("closed");
}

/* NBT_RUNNER_FAKE_VIDEO_DUMP=<n>: frame n, every fourth pixel of every
 * fourth row, as "fake-video: dump" lines of RGB hex (tools/fake_video_dump.py
 * makes a picture of them). */
static void dump_frame(const void* pixels, int32_t width, int32_t height, int32_t stride, int32_t format) {
  static long wanted = -1;
  if (wanted < 0) {
    const char* e = getenv("NBT_RUNNER_FAKE_VIDEO_DUMP");
    wanted = e ? strtol(e, NULL, 10) : 0;
  }
  if (wanted <= 0 || rec.cpu_frames != (unsigned)wanted) return;
  printf("fake-video: dump %u %dx%d\n", rec.cpu_frames, (int)(width / 4), (int)(height / 4));
  for (int32_t y = 0; y + 3 < height; y += 4) {
    const uint8_t* row = (const uint8_t*)pixels + (size_t)y * (size_t)stride;
    printf("fake-video: dump ");
    for (int32_t x = 0; x + 3 < width; x += 4) {
      unsigned r, g, b;
      if (format == NBT_PIXELS_RGB565) {
        const unsigned v = (unsigned)row[2 * x] | (unsigned)row[2 * x + 1] << 8;
        r = (v >> 11) << 3, g = ((v >> 5) & 63) << 2, b = (v & 31) << 3;
      } else {
        r = row[4 * x + 2], g = row[4 * x + 1], b = row[4 * x];
      }
      printf("%02x%02x%02x", r, g, b);
    }
    printf("\n");
  }
  fflush(stdout);
}

/* Frames from the CPU (video_present, the original NBT's runner): counted
 * and summed, as the GL ones. */
static int32_t video_present(const void* pixels, int32_t width, int32_t height, int32_t stride, int32_t format) {
  const int32_t bpp = format == NBT_PIXELS_RGB565 ? 2 : 4;
  if (!pixels || width <= 0 || height <= 0 || width > 800 || height > 480 || stride < width * bpp ||
      (format != NBT_PIXELS_XRGB8888 && format != NBT_PIXELS_RGB565))
    return -NBT_EINVAL;
  uint32_t sum = 0;
  for (int32_t y = 0; y < height; ++y) {
    const uint8_t* row = (const uint8_t*)pixels + (size_t)y * (size_t)stride;
    for (int32_t i = 0; i < width * bpp; ++i) sum = sum * 31 + row[i];
  }
  rec.cpu_w = width;
  rec.cpu_h = height;
  rec.cpu_sum = sum;
  if (++rec.cpu_frames == 1 || rec.cpu_frames % 100 == 0) report_cpu("present");
  dump_frame(pixels, width, height, stride, format);
  return 0;
}

static GLuint GL_APIENTRY f_create(void) { return ++rec.next_name; }
static GLuint GL_APIENTRY f_create_shader(GLenum t) { (void)t; return ++rec.next_name; }
static void GL_APIENTRY f_gen(GLsizei n, GLuint* out) {
  for (GLsizei i = 0; i < n; ++i) out[i] = ++rec.next_name;
}
static void GL_APIENTRY f_shader_source(GLuint s, GLsizei count, const GLchar* const* str, const GLint* len) {
  (void)s;
  ++rec.shaders;
  for (GLsizei i = 0; i < count; ++i) rec.shader_bytes += len && len[i] >= 0 ? (unsigned)len[i] : strlen(str[i]);
}
static void GL_APIENTRY f_buffer_data(GLenum t, GLsizeiptr size, const void* data, GLenum usage) {
  (void)t, (void)usage;
  ++rec.buffers;
  rec.buffer_bytes += (unsigned)size;
  for (GLsizeiptr i = 0; data && i < size; ++i) rec.buffer_sum = rec.buffer_sum * 31 + ((const uint8_t*)data)[i];
}
static NBT_HOST_CALL void GL_APIENTRY f_uniform1f(GLint loc, GLfloat v) { (void)loc; rec.last_uniform = v; }
static void GL_APIENTRY f_draw_arrays(GLenum m, GLint first, GLsizei count) {
  (void)m, (void)first;
  ++rec.draws;
  rec.vertices += (unsigned)count;
}
static void GL_APIENTRY f_get_iv(GLenum pname, GLint* out) {
  if (pname == GL_COMPILE_STATUS || pname == GL_LINK_STATUS) *out = GL_TRUE;
  else *out = 0;
}
static void GL_APIENTRY f_get_shader_iv(GLuint s, GLenum pname, GLint* out) { (void)s; f_get_iv(pname, out); }
static const GLubyte* GL_APIENTRY f_get_string(GLenum name) {
  return (const GLubyte*)(name == GL_VERSION ? "OpenGL ES 2.0 (fake)" : "fake");
}
static GLint GL_APIENTRY f_location(GLuint p, const GLchar* name) { (void)p; return (GLint)strlen(name); }
static GLenum GL_APIENTRY f_get_error(void) { return GL_NO_ERROR; }
static int f_any(void) { return 0; }

static void* gl_proc(const char* name) {
  static const struct {
    const char* name;
    void* fn;
  } table[] = {
      {"glCreateProgram", (void*)f_create},     {"glCreateShader", (void*)f_create_shader},
      {"glGenBuffers", (void*)f_gen},           {"glGenTextures", (void*)f_gen},
      {"glShaderSource", (void*)f_shader_source}, {"glBufferData", (void*)f_buffer_data},
      {"glUniform1f", (void*)f_uniform1f},      {"glDrawArrays", (void*)f_draw_arrays},
      {"glGetShaderiv", (void*)f_get_shader_iv}, {"glGetProgramiv", (void*)f_get_shader_iv},
      {"glGetString", (void*)f_get_string},     {"glGetUniformLocation", (void*)f_location},
      {"glGetAttribLocation", (void*)f_location}, {"glGetError", (void*)f_get_error},
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
    if (strcmp(table[i].name, name) == 0) return table[i].fn;
  return strncmp(name, "gl", 2) == 0 ? (void*)f_any : NULL;
}

void runner_fake_gl(nbt_host_v1* host) {
  host->video_open = video_open;
  host->video_swap = video_swap;
  host->video_swap_interval = video_swap_interval;
  host->video_close = video_close;
  if (host->video_present) host->video_present = video_present;
  host->gl_proc = gl_proc;
}

/* --- audio: a thread that pulls fragments at the device's pace --- */

static struct {
  nbt_audio_render_fn render;
  void* context;
  volatile int running;
  pthread_t thread;
  unsigned long long frames, nonzero;
} snd;

static void* audio_thread(void* arg) {
  (void)arg;
  int16_t buf[2 * 512];
  const struct timespec period = {0, 10666666}; /* 512 frames at 48 kHz */
  while (snd.running) {
    snd.render(snd.context, buf, 512);
    snd.frames += 512;
    for (int i = 0; i < 1024; ++i)
      if (buf[i]) ++snd.nonzero;
    nanosleep(&period, NULL);
  }
  return NULL;
}

static int32_t audio_open(int32_t rate, nbt_audio_render_fn render, void* context, int32_t route, int32_t* out_rate,
                          int32_t* frag) {
  (void)rate, (void)route;
  if (snd.running) return -NBT_EAGAIN;
  snd.render = render;
  snd.context = context;
  snd.frames = snd.nonzero = 0;
  snd.running = 1;
  if (pthread_create(&snd.thread, NULL, audio_thread, NULL) != 0) {
    snd.running = 0;
    return -NBT_EAGAIN;
  }
  *out_rate = 48000;
  *frag = 512;
  return 0;
}

static void audio_close(void) {
  if (!snd.running) return;
  snd.running = 0;
  pthread_join(snd.thread, NULL);
  printf("fake-audio: %llu frames pulled, %llu non-silent samples\n", snd.frames, snd.nonzero);
  fflush(stdout);
}

static void audio_set_route(int32_t wanted) { (void)wanted; }

void runner_fake_audio(nbt_host_v1* host) {
  host->audio_open = audio_open;
  host->audio_close = audio_close;
  host->audio_set_route = audio_set_route;
}
