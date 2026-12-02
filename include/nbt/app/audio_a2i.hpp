// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_AUDIO_A2I_HPP
#define NBT_APP_AUDIO_A2I_HPP

#include <stdint.h>

namespace nbt {
namespace app {

/* The parameters A2I_Client_Open takes (liba2i_client, NBTevo firmware), as
 * the head unit's media player fills them for io-amp's input_stereo_0. The
 * layout is the 32-bit head unit's: a host build only talks to a test
 * double built from this same header. */
struct A2iParams {
  uint32_t magic;        /* 0x02000000 */
  uint32_t direction;    /* 0: playback, 1: capture */
  uint32_t one;          /* 1 */
  uint32_t buffers;      /* number of buffers (the media player: 8) */
  uint32_t buffer_bytes; /* a power of two, at least 32 */
  uint32_t channels;     /* 1 or 2 */
  uint32_t sample_bytes; /* 2: 16-bit */
  uint32_t rate;         /* Hz (io-amp runs at 44100) */
  uint32_t zero_20;
  const char* endpoint; /* io-amp input, e.g. "input_stereo_0" */
  uint32_t stereo;      /* 1 for two channels */
  uint32_t zero_2c;
  uint32_t format;     /* 0: 16-bit */
  uint32_t cookie;     /* 0x05555555 (kA2iCookie*) */
  uint32_t timeout_ms; /* twice the whole buffer's duration, 185 at least */
  uint32_t reserved[5];
};

enum {
  kA2iMagic = 0x02000000u,
  kA2iCookie = 0x05555555u,
  kA2iNoBuffer = 0x14, /* A2I_Client_GetBuffer: every buffer queued */
  kA2iRate = 44100,
  kA2iBufferBytes = 2048,
  kA2iBuffers = 8
};
/* The other cookies the head unit's clients open with: its own capture
 * streams 0, its CarPlay audio 0x0ABABABA for every stream. */
const uint32_t kA2iCookieCapture = 0u;
const uint32_t kA2iCookieFactory = 0x0ABABABAu;

/* A stream's format: 16-bit samples, `channels` (1 or 2) per frame. */
struct A2iFormat {
  int channels;
  int rate;
  int buffer_bytes;
  int buffers;
  uint32_t cookie;
  uint32_t timeout_ms; /* 0: twice the buffers' duration, 185 at least */
};

/* Fills `params` for 16-bit stereo playback to `endpoint`. */
void a2i_fill_params(A2iParams* params, const char* endpoint, int rate, int buffer_bytes,
                     int buffers);
/* Fills `params` for a stream of `format`, played (capture false) or
 * recorded (true). */
void a2i_fill_format(A2iParams* params, const char* endpoint, const A2iFormat& format,
                     bool capture);
/* An io-amp input or output name: 1..31 characters of [A-Za-z0-9_], after
 * one '/' or none ("/input_mono_0" as the head unit's nav prompter names it). */
bool a2i_endpoint_valid(const char* endpoint);

/* Playback straight into one of io-amp's inputs through the head unit's
 * liba2i_client (loaded at run time: NBT_A2I_LIB, else
 * /opt/mm/lib/liba2i_client.so), the way its media player and dev-libasound
 * write them. Blocking writes of 16-bit frames; one thread. */
class A2iOutput {
 public:
  A2iOutput();
  ~A2iOutput();

  /* Opens `endpoint` for stereo, fills every buffer with silence and starts
   * playback. */
  bool open(const char* endpoint, int rate, int buffer_bytes, int buffers);
  /* The same in `format` (mono, another cookie). */
  bool open(const char* endpoint, const A2iFormat& format);
  /* Queues `frames` frames of the channels opened, waiting while every
   * buffer is queued: false when none came free for half a second (the
   * input stopped, or another client took it). */
  bool write(const int16_t* pcm, int frames);
  void close();
  /* Starts the input again: another client of it (iDrive's media player)
   * stopped it, which stops every client's stream. */
  bool restart();
  /* Closes and opens again as last opened: an output that stopped taking
   * sound (the head unit's amplifier off in standby). */
  bool reopen();
  bool is_open() const { return handle_ != 0; }

 private:
  A2iOutput(const A2iOutput&);
  A2iOutput& operator=(const A2iOutput&);

  bool load();
  /* The next free buffer into cur_ (waiting when `wait`); false when none. */
  bool next_buffer(bool wait);
  bool flush_buffer();

  void* lib_;
  void* handle_;
  void* fn_[7];
  uint8_t* cur_;
  uint32_t cur_size_;
  uint32_t cur_fill_;
  uint32_t errors_;
  char endpoint_[32]; /* as last opened, for reopen() */
  A2iFormat format_;
};

/* Recording from one of io-amp's outputs through the same library, as the
 * head unit's own capture clients do (its CarPlay microphone: the echo
 * cancelled "/output_mono_AirPlayUL" at 16 kHz mono). One thread. */
class A2iInput {
 public:
  A2iInput();
  ~A2iInput();

  /* Opens `endpoint` in `format`, trying each of `cookies` in turn (the
   * format's own is not used), and starts it. */
  bool open(const char* endpoint, const A2iFormat& format, const uint32_t* cookies, int count);
  /* Waits for the next recorded buffer: its size, with its bytes in *data
   * until the next call; 0 when none came within the format's timeout, -1
   * once the stream failed. */
  int read(const uint8_t** data);
  /* Stops and closes it. */
  void close();
  bool is_open() const { return handle_ != 0; }
  uint32_t cookie() const { return cookie_; }

 private:
  A2iInput(const A2iInput&);
  A2iInput& operator=(const A2iInput&);

  void* lib_;
  void* handle_;
  void* fn_[7];
  uint32_t cookie_;
  uint32_t timeout_ms_;
  uint32_t errors_;
};

}  // namespace app
}  // namespace nbt

#endif /* NBT_APP_AUDIO_A2I_HPP */
