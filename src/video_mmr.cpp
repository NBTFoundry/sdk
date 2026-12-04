// SPDX-License-Identifier: MPL-2.0
#include "video_mmr.hpp"

#ifdef __QNXNTO__

#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nbt/app/log.hpp"
#include "video_renderer.hpp"

extern "C" {
typedef struct _screen_context* screen_context_t;
typedef struct _screen_window* screen_window_t;
typedef struct _screen_display* screen_display_t;
typedef struct _screen_buffer* screen_buffer_t;
typedef struct _screen_event* screen_event_t;
int screen_create_context(screen_context_t* context, int flags);
int screen_destroy_context(screen_context_t context);
int screen_get_context_property_iv(screen_context_t context, int property, int* values);
int screen_get_context_property_pv(screen_context_t context, int property, void** values);
int screen_get_display_property_iv(screen_display_t display, int property, int* values);
int screen_create_window_type(screen_window_t* window, screen_context_t context, int type);
int screen_destroy_window(screen_window_t window);
int screen_create_window_group(screen_window_t window, const char* name);
int screen_set_window_property_iv(screen_window_t window, int property, const int* value);
int screen_set_window_property_pv(screen_window_t window, int property, void** value);
int screen_set_window_property_cv(screen_window_t window, int property, int length,
                                  const char* value);
int screen_get_window_property_pv(screen_window_t window, int property, void** value);
int screen_create_window_buffers(screen_window_t window, int count);
int screen_get_buffer_property_iv(screen_buffer_t buffer, int property, int* value);
int screen_get_buffer_property_pv(screen_buffer_t buffer, int property, void** value);
int screen_post_window(screen_window_t window, screen_buffer_t buffer, int count, const int* dirty,
                       int flags);
int screen_fill(screen_context_t context, screen_buffer_t buffer, const int* attributes);
int screen_get_window_property_iv(screen_window_t window, int property, int* value);
int screen_get_window_property_cv(screen_window_t window, int property, int length, char* value);
int screen_create_event(screen_event_t* event);
int screen_destroy_event(screen_event_t event);
int screen_get_event(screen_context_t context, screen_event_t event, uint64_t timeout);
int screen_get_event_property_iv(screen_event_t event, int property, int* value);
int screen_get_event_property_pv(screen_event_t event, int property, void** value);
}

namespace nbt {
namespace app {
namespace {

/* Screen's standard numbers (NBT Manager's docs/head-unit-interfaces.md). */
enum {
  kScreenAppContext = 0,
  kScreenAppWindow = 0,
  kEventNone = 0,
  kEventCreate = 1,
  kEventClose = 3,
  kBlitEnd = 0,
  kBlitDestinationX = 5,
  kBlitDestinationY = 6,
  kBlitDestinationWidth = 7,
  kBlitDestinationHeight = 8,
  kBlitColor = 12,
  kPropBufferSize = 5,
  kPropDisplay = 11,
  kPropFormat = 14,
  kPropIdString = 20,
  kPropPointer = 34,
  kPropRenderBuffers = 37,
  kPropSize = 40,
  kPropSourceSize = 42,
  kPropType = 47,
  kPropUsage = 48,
  kPropVisible = 51,
  kPropWindow = 52,
  kPropZorder = 54,
  kPropDisplayCount = 59,
  kPropDisplays = 60,
  kFormatRgba8888 = 8,
  kUsageVideo = 1 << 3,
};

/* mm-renderer's client API (QNX's mm/renderer.h), the car's own libraries. */
struct MmrApi {
  void* (*connect)(const char*);
  void (*disconnect)(void*);
  void* (*context_create)(void*, const char*, uint32_t, mode_t);
  int (*context_destroy)(void*);
  int (*context_parameters)(void*, void*);
  int (*output_attach)(void*, const char*, const char*);
  int (*output_detach)(void*, unsigned);
  int (*output_parameters)(void*, unsigned, void*);
  int (*input_attach)(void*, const char*, const char*);
  int (*input_detach)(void*);
  int (*input_parameters)(void*, void*);
  int (*play)(void*);
  int (*stop)(void*);
  int (*speed_set)(void*, unsigned);
  const uint32_t* (*error_info)(void*); /* its first field: the error code */
  const int* (*event_get)(void*);       /* its first fields: type, state, speed */
  void* (*dict_new)();
  void* (*dict_set)(void*, const char*, const char*);
  bool ready;
};

MmrApi g_mmr;
pthread_once_t g_mmr_once = PTHREAD_ONCE_INIT;

void* open_first(const char* const* paths, int flags) {
  for (; *paths; ++paths) {
    void* lib = dlopen(*paths, flags);
    if (lib) return lib;
  }
  return NULL;
}

template <typename T>
bool find(void* lib, const char* name, T* out) {
  *out = reinterpret_cast<T>(dlsym(lib, name));
  return *out != NULL;
}

void load_mmr() {
  /* The dictionary library first and global: the client resolves it. */
  static const char* const kStrm[] = {"/opt/conn/lib/carplay/libstrm.so.1",
                                      "/opt/mm/lib/libstrm.so.1", "libstrm.so.1", NULL};
  static const char* const kClient[] = {"/opt/conn/lib/carplay/libmmrndclient.so.1",
                                        "libmmrndclient.so.1", NULL};
  void* strm = open_first(kStrm, RTLD_NOW | RTLD_GLOBAL);
  void* client = strm ? open_first(kClient, RTLD_NOW) : NULL;
  if (!client) {
    log_info("video: no mm-renderer client library (%s)", dlerror());
    return;
  }
  MmrApi& a = g_mmr;
  a.ready = find(client, "mmr_connect", &a.connect) && find(client, "mmr_disconnect", &a.disconnect) &&
            find(client, "mmr_context_create", &a.context_create) &&
            find(client, "mmr_context_destroy", &a.context_destroy) &&
            find(client, "mmr_context_parameters", &a.context_parameters) &&
            find(client, "mmr_output_attach", &a.output_attach) &&
            find(client, "mmr_output_detach", &a.output_detach) &&
            find(client, "mmr_output_parameters", &a.output_parameters) &&
            find(client, "mmr_input_attach", &a.input_attach) &&
            find(client, "mmr_input_detach", &a.input_detach) &&
            find(client, "mmr_input_parameters", &a.input_parameters) &&
            find(client, "mmr_play", &a.play) && find(client, "mmr_stop", &a.stop) &&
            find(client, "mmr_error_info", &a.error_info) &&
            find(strm, "strm_dict_new", &a.dict_new) && find(strm, "strm_dict_set", &a.dict_set);
  a.ready = a.ready && find(client, "mmr_speed_set", &a.speed_set);
  (void)find(client, "mmr_event_get", &a.event_get); /* diagnostics only */
  if (!a.ready) log_info("video: the mm-renderer client lacks a function");
}

/* A dictionary of `pairs` (key, value, ..., NULL); the call it goes to owns it. */
void* dict(const char* const* pairs) {
  void* d = g_mmr.dict_new();
  for (; d && pairs[0] && pairs[1]; pairs += 2) d = g_mmr.dict_set(d, pairs[0], pairs[1]);
  return d;
}

unsigned g_sequence = 0;

}  // namespace

MmrPipeline::MmrPipeline()
    : connection_(NULL),
      context_(NULL),
      screen_(NULL),
      window_(NULL),
      child_(NULL),
      event_(NULL),
      output_(-1),
      input_(-1) {
  name_[0] = 0;
  memset(last_event_, 0, sizeof(last_event_));
  pthread_mutex_init(&events_, NULL);
}

MmrPipeline::~MmrPipeline() {
  close();
  pthread_mutex_destroy(&events_);
}

/* The window the screen writer's window joins (its group), on the surface,
 * made as iDrive's CarPlay and NBT-AAD make theirs: a video window, one
 * buffer filled with (almost transparent) black, posted once; for a fitted
 * picture, opaque black beside it. Its visibility and order are
 * LayerManager's, as for any window on a surface: it shows the surface when
 * the manager places it. */
bool MmrPipeline::parent_window(VideoPlacement& where, const VideoStream& stream, int dest[4]) {
  screen_context_t ctx = NULL;
  screen_window_t win = NULL;
  screen_event_t event = NULL;
  if (screen_create_context(&ctx, kScreenAppContext) != 0) return false;
  screen_ = ctx;
  if (screen_create_event(&event) == 0) event_ = event; /* window_events() */
  if (screen_create_window_type(&win, ctx, kScreenAppWindow) != 0) return false;
  window_ = win;
  int count = 0;
  screen_display_t displays[4];
  if (screen_get_context_property_iv(ctx, kPropDisplayCount, &count) == 0 && count > 0 &&
      count <= 4 &&
      screen_get_context_property_pv(ctx, kPropDisplays, reinterpret_cast<void**>(displays)) == 0) {
    /* The screen writer reads the display from the group's window. */
    screen_set_window_property_pv(win, kPropDisplay, reinterpret_cast<void**>(&displays[0]));
    int panel[2] = {0, 0};
    if ((!where.width || !where.height) &&
        screen_get_display_property_iv(displays[0], kPropSize, panel) == 0) {
      where.width = panel[0]; /* the whole panel */
      where.height = panel[1];
    }
  }
  if (where.width <= 0 || where.height <= 0 || where.width > 4096 || where.height > 4096) {
    return false;
  }
  char id[16];
  snprintf(id, sizeof(id), "%d", where.surface);
  const int usage = kUsageVideo, format = kFormatRgba8888;
  const int size[2] = {where.width, where.height};
  if (screen_create_window_group(win, name_) != 0 ||
      screen_set_window_property_iv(win, kPropUsage, &usage) != 0 ||
      screen_set_window_property_cv(win, kPropIdString, static_cast<int>(strlen(id)), id) != 0 ||
      screen_set_window_property_iv(win, kPropFormat, &format) != 0 ||
      screen_set_window_property_iv(win, kPropBufferSize, size) != 0 ||
      screen_set_window_property_iv(win, kPropSize, size) != 0 ||
      screen_set_window_property_iv(win, kPropSourceSize, size) != 0 ||
      screen_create_window_buffers(win, 1) != 0) {
    return false;
  }
  screen_buffer_t buffer = NULL;
  if (screen_get_window_property_pv(win, kPropRenderBuffers, reinterpret_cast<void**>(&buffer)) !=
      0) {
    return false;
  }
  /* A video buffer may have no CPU mapping: the blitter fills it. */
  video_destination(where.width, where.height, stream.width, stream.height, where.fit, dest);
  const bool bars = where.fit == kVideoFit && (dest[2] < where.width || dest[3] < where.height);
  const int black[] = {kBlitColor, static_cast<int>(0xff000000u), kBlitEnd};
  const int clear[] = {kBlitDestinationX, dest[0], kBlitDestinationY, dest[1],
                       kBlitDestinationWidth, bars ? dest[2] : where.width,
                       kBlitDestinationHeight, bars ? dest[3] : where.height,
                       kBlitColor, 0x01000000, kBlitEnd};
  const int dirty[4] = {0, 0, where.width, where.height};
  return (!bars || screen_fill(ctx, buffer, black) == 0) && screen_fill(ctx, buffer, clear) == 0 &&
         screen_post_window(win, buffer, 1, dirty, 0) == 0;
}

/* The windows that join the group: the screen writer's, once the output is
 * attached. Logged with what Screen says of them; the handle Screen gives
 * this context is released at close (or when it closes). */
void MmrPipeline::window_events() {
  screen_context_t ctx = static_cast<screen_context_t>(screen_);
  screen_event_t event = static_cast<screen_event_t>(event_);
  for (int n = 0; ctx && event && n < 16; ++n) {
    int type = kEventNone;
    if (screen_get_event(ctx, event, 0) != 0 ||
        screen_get_event_property_iv(event, kPropType, &type) != 0 || type == kEventNone) {
      return;
    }
    void* w = NULL;
    if ((type != kEventCreate && type != kEventClose) ||
        screen_get_event_property_pv(event, kPropWindow, &w) != 0 || !w || w == window_) {
      continue;
    }
    screen_window_t child = static_cast<screen_window_t>(w);
    if (type == kEventClose) {
      log_info("video: the screen writer's window closed");
      if (w == child_) child_ = NULL;
      screen_destroy_window(child);
      continue;
    }
    char id[32] = "";
    int visible = -1, zorder = 0, size[2] = {0, 0};
    (void)screen_get_window_property_cv(child, kPropIdString, sizeof(id) - 1, id);
    (void)screen_get_window_property_iv(child, kPropVisible, &visible);
    (void)screen_get_window_property_iv(child, kPropZorder, &zorder);
    (void)screen_get_window_property_iv(child, kPropSize, size);
    log_info("video: the screen writer's window joined (id '%s', %dx%d, visible %d, order %d)", id,
             size[0], size[1], visible, zorder);
    if (child_ && child_ != w) screen_destroy_window(static_cast<screen_window_t>(child_));
    child_ = w;
  }
}

bool MmrPipeline::open(const char* mdev_path, const VideoStream& stream,
                       const VideoPlacement& placement, unsigned queue_capacity) {
  VideoPlacement where = placement;
  close();
  pthread_once(&g_mmr_once, load_mmr);
  if (!g_mmr.ready) return false;
  snprintf(name_, sizeof(name_), "nbt-video-%d-%u", static_cast<int>(getpid()), ++g_sequence);
  connection_ = g_mmr.connect(NULL);
  if (!connection_) {
    log_info("video: mm-renderer does not answer");
    renderer_ensure(); /* the car's own, when iDrive started none (video_renderer.hpp) */
    return false;
  }
  context_ = g_mmr.context_create(connection_, name_, 0, S_IRUSR | S_IWUSR);
  int dest[4] = {0, 0, 0, 0};
  /* The application's own window group (VideoPlacement::group), or ours. */
  const char* group = where.group ? where.group : name_;
  if (where.group) {
    video_destination(where.width, where.height, stream.width, stream.height, where.fit, dest);
  }
  if (!context_ || (!where.group && !parent_window(where, stream, dest))) {
    log_info("video: no %s", context_ ? "window for the screen writer" : "mm-renderer context");
    close();
    return false;
  }
  /* Live video: no prefetch, the decoder's low-latency mode, the screen
   * writer showing each picture as it comes (no cadence, no media clock). */
  static const char* const kContext[] = {"prefetch_mode", "-1", "VideoDecoderLowLatencyMode", "1",
                                         "ColorSpaceMode", "1", NULL};
  static const char* const kDecoder[] = {"VideoDecoderLowLatencyMode", "1", "ColorSpaceMode", "1",
                                         NULL};
  /* POST_BUFFER_NOSYNC ("post buffers as they come"), as CarPlay and
   * NBT-AAD give it: without it the writer kept the decoder's first
   * pictures, which stopped after 12 (car, video-probe 0.0.5 and 0.0.6). */
  static const char* const kWriter[] = {"mmf.SCREEN_WRITER_DISABLE_CADENCE", "1",
                                        "mmf.SCREEN_WRITER_DISABLE_MEDIACLOCK", "1",
                                        "mmf.SCREEN_WRITER_POST_BUFFER_NOSYNC", "1", NULL};
  char out_url[192], in_url[256];
  snprintf(out_url, sizeof(out_url),
           "screen:/any?winid=%d&nodstviewport=0&dstx=%d&dsty=%d&dstw=%d&dsth=%d&wingrp=%s",
           where.surface, dest[0], dest[1], dest[2], dest[3], group);
  log_info("video: pictures at %d,%d, %dx%d in the %dx%d window", dest[0], dest[1], dest[2],
           dest[3], where.width, where.height);
  snprintf(in_url, sizeof(in_url),
           "mdevpush:%s?fourcc=H264&queue_capacity=%u&video.frame_rate=%d&video.depth=16"
           "&video.width=%d&video.height=%d",
           mdev_path, queue_capacity, stream.fps, stream.width, stream.height);
  bool ok = g_mmr.context_parameters(context_, dict(kContext)) == 0;
  output_ = ok ? g_mmr.output_attach(context_, out_url, "video") : -1;
  ok = output_ >= 0 &&
       g_mmr.output_parameters(context_, static_cast<unsigned>(output_), dict(kWriter)) == 0;
  /* Normal speed before the input: the track engine takes the context's
   * speed when the input is attached, and at 0 the streamer stays in its
   * buffering state, taking records until its queue is full and never
   * playing them (car, video-probe 0.0.1, 2 Dec). */
  const int seeded = ok ? g_mmr.speed_set(context_, 1000) : -1;
  if (ok && seeded != 0) log_info("video: speed before the input: %d", seeded);
  /* The decoder's parameters also before the input: the track engine takes
   * the input parameters it finds when the input is attached, and the
   * decoder opens with those; given only after, it opened without its
   * low-latency mode (car, video-probe 0.0.4: "VideoDecoderLowLatencyMode:
   * disabled", 16 pictures held, the screen writer's queue never filled). */
  if (ok && g_mmr.input_parameters(context_, dict(kDecoder)) != 0) {
    log_info("video: decoder parameters before the input refused");
  }
  input_ = ok ? g_mmr.input_attach(context_, in_url, "track") : -1;
  /* Again once the input is there: the decoder opens with what the track
   * engine has then; given only before, it opened without its low-latency
   * mode (car, video-probe 0.0.2: "VideoDecoderLowLatencyMode: disabled"),
   * held 16 pictures and starved the screen writer's queue. */
  ok = input_ >= 0 && g_mmr.context_parameters(context_, dict(kContext)) == 0 &&
       g_mmr.input_parameters(context_, dict(kDecoder)) == 0;
  if (ok) (void)g_mmr.speed_set(context_, 1000);
  ok = ok && g_mmr.play(context_) == 0;
  if (ok) (void)g_mmr.speed_set(context_, 1000); /* and after, as CarPlay */
  if (!ok) {
    const uint32_t* error = g_mmr.error_info(context_);
    log_info("video: mm-renderer refused the pipeline (output %d, input %d, error %u)", output_,
             input_, error ? static_cast<unsigned>(*error) : 0u);
    close();
    return false;
  }
  return true;
}

void MmrPipeline::log_events() {
  pthread_mutex_lock(&events_);
  window_events();
  for (int n = 0; context_ && g_mmr.event_get && n < 16; ++n) {
    const int* event = g_mmr.event_get(context_);
    if (!event || event[0] == 0) break; /* none waiting */
    if (memcmp(event, last_event_, sizeof(last_event_)) == 0) continue;
    memcpy(last_event_, event, sizeof(last_event_));
    log_info("video: mm-renderer event %d, state %d, speed %d", event[0], event[1], event[2]);
  }
  pthread_mutex_unlock(&events_);
}

void MmrPipeline::close() {
  pthread_mutex_lock(&events_);
  if (context_) {
    (void)g_mmr.stop(context_);
    if (input_ >= 0) (void)g_mmr.input_detach(context_);
    if (output_ >= 0) (void)g_mmr.output_detach(context_, static_cast<unsigned>(output_));
    (void)g_mmr.context_destroy(context_);
  }
  if (connection_) g_mmr.disconnect(connection_);
  if (child_) screen_destroy_window(static_cast<screen_window_t>(child_));
  if (event_) screen_destroy_event(static_cast<screen_event_t>(event_));
  if (window_) screen_destroy_window(static_cast<screen_window_t>(window_));
  if (screen_) screen_destroy_context(static_cast<screen_context_t>(screen_));
  connection_ = context_ = screen_ = window_ = child_ = event_ = NULL;
  output_ = input_ = -1;
  pthread_mutex_unlock(&events_);
}

}  // namespace app
}  // namespace nbt

#else

namespace nbt {
namespace app {

MmrPipeline::MmrPipeline()
    : connection_(NULL),
      context_(NULL),
      screen_(NULL),
      window_(NULL),
      child_(NULL),
      event_(NULL),
      output_(-1),
      input_(-1) {
  name_[0] = 0;
}
MmrPipeline::~MmrPipeline() {}
void MmrPipeline::log_events() {}
bool MmrPipeline::open(const char*, const VideoStream&, const VideoPlacement&, unsigned) {
  return false;
}
void MmrPipeline::close() {}

}  // namespace app
}  // namespace nbt

#endif
