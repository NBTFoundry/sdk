// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_VIDEO_DECODER_HPP
#define NBT_APP_VIDEO_DECODER_HPP

/* H.264 to the panel through the head unit's hardware decoder (docs/video.md).
 *
 * The application hands over access units as they arrive (a phone's stream,
 * a camera, a file); the head unit decodes them and shows the pictures in a
 * window on the LayerManager surface the application names, without a copy
 * of a picture through the application. On the head unit the pipeline is
 * mm-renderer's (its H.264 decoder on the video accelerator and its screen
 * writer), fed through a channel of the application's own: nothing is shared
 * with iDrive's CarPlay. On the desktop the stream is checked and, with
 * NBT_VIDEO_CAPTURE=<file>, written there as it would be decoded (tests).
 *
 * Live video: each picture is shown as soon as it is decoded. The decoder
 * never queues more than a few pictures; an access unit it cannot take at
 * once is dropped, and every following one until the next IDR picture, so
 * that no damaged picture is ever shown. wants_keyframe() then says to ask
 * the source for one.
 *
 * One thread uses a decoder, and never waits on the head unit: decode()
 * copies the access unit for the decoder's own sending thread (the head
 * unit's input may hold a send for seconds when it stalls). */

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

struct VideoStream {
  int width, height; /* the coded picture size (the stream's SPS) */
  int fps;           /* its nominal rate, 1..60 */
};

/* How the picture fills its window. */
enum VideoFit {
  kVideoStretch = 0, /* the whole window; the picture's shape is lost */
  kVideoFit = 1,     /* the whole picture, its shape kept, centred, black beside it */
  /* The whole window, the picture's shape kept and what lies beyond the
   * window's right and bottom edges cut: for a source that draws its content
   * into the top left of a larger canvas (Android Auto's margins). */
  kVideoCover = 2
};

/* Where the pictures go: a window of `width` x `height` (0 x 0: the panel's
 * size) on the LayerManager surface `surface` (e.g. NBT_SURFACE), filled as
 * `fit` says (VideoFit; left out, stretched). Where the surface sits on the
 * panel is the surface's placement (the manager's for a shown application).
 *
 * `group` (left out: NULL) names the window group of a window the
 * application made itself on `surface`, `width` x `height` (both given),
 * posted before open(): the pictures join it, over it, and it shows where
 * they are not; the application keeps drawing in it and its group (an
 * overlay window over the pictures) and closes it after the decoder. NULL:
 * the decoder makes that window. Letters, digits, '-', '_' and '.', at most
 * kVideoGroupMax characters. */
enum { kVideoGroupMax = 47 };
struct VideoPlacement {
  int surface;
  int width, height;
  int fit;
  const char* group;
};

/* Where a picture_w x picture_h picture goes in a window_w x window_h window
 * for `fit`: x, y, width, height, all even (beyond the window for
 * kVideoCover). */
void video_destination(int window_w, int window_h, int picture_w, int picture_h, int fit,
                       int out[4]);

struct VideoStats {
  unsigned decoded;    /* access units the decoder took */
  unsigned skipped;    /* dropped while waiting for an IDR picture */
  unsigned busy;       /* not taken in time (each starts a wait for an IDR) */
  unsigned max_send_us, last_send_us;
  unsigned queued;     /* records waiting for the sending thread */
  unsigned stalled_ms; /* how long the send under way has waited (0: none) */
};

/* The largest stream the decoder takes (1080p, coded in 16-line rows). */
enum { kVideoMaxWidth = 1920, kVideoMaxHeight = 1088, kVideoPictures = 8 };

/* The memory a stream needs while decoded: kVideoPictures pictures of its
 * size and 16 MiB beside (1080p: about 40 MiB, 720p 27 MiB, 800x480 20 MiB). */
uint64_t video_memory_needed(const VideoStream& stream);
/* The head unit's free memory in bytes now; -1 when unknown (the desktop). */
int64_t video_free_memory();
/* Whether `stream` is at most kVideoMaxWidth x kVideoMaxHeight and the free
 * memory holds video_memory_needed() (unknown: yes). open() refuses a stream
 * that does not fit; ask first to pick a smaller size from the source (a
 * converted unit with less memory, a busy one). */
bool video_fits(const VideoStream& stream);

class VideoDecoder {
 public:
  enum Result {
    kDecoded, /* taken by the decoder */
    kSkipped, /* dropped: waiting for an IDR picture (wants_keyframe()) */
    kBusy,    /* the decoder did not take it in time: dropped, an IDR is wanted */
    kFailed   /* the pipeline is gone: close() and open() again */
  };

  VideoDecoder();
  ~VideoDecoder();

  /* Builds the pipeline for `stream`, shown at `where`. False when the
   * stream does not fit (video_fits) or the head unit's decoder is not there
   * or refuses (logged). */
  bool open(const VideoStream& stream, const VideoPlacement& where);
  bool is_open() const { return state_ != kClosed; }

  /* Sequence and picture parameter sets (Annex B, start codes) given out of
   * band, as some sources do; they are also taken from the access units that
   * carry them. Sent before the next IDR picture that lacks them. */
  bool set_parameter_sets(const uint8_t* annexb, size_t size);

  /* One access unit, Annex B. `pts_us` 0: shown as soon as decoded.
   * kDecoded: handed to the decoder (its sending thread). */
  Result decode(const uint8_t* au, size_t size, uint64_t pts_us = 0);

  /* Since open() or a drop, until an IDR picture went to the decoder. */
  bool wants_keyframe() const { return state_ == kAwaitIdr; }

  /* The source starts its stream again (a phone's new session): what comes
   * before its first IDR picture is dropped. */
  void resync() {
    if (state_ != kClosed) state_ = kAwaitIdr;
  }

  /* Kept after close(). */
  VideoStats stats() const;
  void close();

  /* How long a send may wait before the decoder's input is asked to give
   * it up; 100 ms by default. Before open(). */
  void set_send_timeout_ms(unsigned ms) { send_timeout_ms_ = ms; }

  enum { kParameterSetsMax = 512 };

 private:
  VideoDecoder(const VideoDecoder&);
  VideoDecoder& operator=(const VideoDecoder&);
  enum State { kClosed, kAwaitIdr, kRunning };
  State state_;
  void* backend_;
  uint8_t sets_[kParameterSetsMax];
  size_t sets_size_;
  bool sets_sent_;
  unsigned send_timeout_ms_;
  unsigned skipped_;
  VideoStats last_; /* the closed backend's */
};

}  // namespace app
}  // namespace nbt

#endif
