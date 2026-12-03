// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_AUDIO_MIX_HPP
#define NBT_APP_AUDIO_MIX_HPP

/* NBT Manager's audio mixer: one process (nbt-runner --mixer) owns the head
 * unit's audio output and plays every application's and service's sound at
 * once (NBT Manager's docs/audio-mixer.md). AudioPcm uses it by itself when
 * the host names it in NBT_AUDIO_MIXER ("127.0.0.1:<port>").
 *
 * Wire, over TCP on the loopback: the client sends "NBTMIX2\n" (or
 * "NBTMIX1\n"), the mixer answers "NBTMIX2 <rate>\n" (or "NBTMIX1 <rate>\n").
 * Then records of a 4-byte header (type, 0, length u16 LE) and `length`
 * bytes. From the client:
 *   'P'  stereo S16LE frames at <rate>, at most kMixRecordMax bytes
 *   'R'  one byte: 1 while the client wants the audio connection, 0 not
 * Version 2 (pull): the mixer asks for frames as the output plays them, so a
 * client renders them just in time:
 *   'C'  from the mixer, a u32 LE: send that many more frames
 * The mixer keeps two of its fragments queued per version 2 client (11.6 ms),
 * and one more each time that client left it empty kMixStarvesToGrow times
 * (four at most).
 * Version 1 (push, an SDK before version 2): the client sends as fast as TCP
 * takes them; the mixer reads as the output plays.
 * "NBTMIXE\n" in place of a greeting (the manager, when the audio connection
 * applications use changed): a mixer nobody plays through answers
 * "NBTMIXE 1\n" and ends at once, so that the next one starts with the new
 * connection; one somebody plays through answers "NBTMIXE 0\n" and stays.
 * "NBTMIXH\n" in place of a greeting (the manager's host, while its
 * application runs): the mixer answers "NBTMIXH 1\n" and stays as long as
 * that connection is open, so that an application that plays late still finds
 * it. A hold opens no output, wants no audio connection and does not make the
 * mixer busy for "NBTMIXE"; the holder sends nothing more.
 *
 * "NBTMIXP\n" in place of a greeting (an application's voice prompts, as a
 * navigation's): the mixer answers "NBTMIXP 1\n". Records from the client:
 *   'B'  a prompt begins: its rate (u32 LE, 8000..48000 Hz) and channels (u8, 1 or 2)
 *   'P'  its S16LE frames in that format, at most kMixRecordMax bytes
 *   'E'  the prompt's audio is all sent
 * and from the mixer, in order:
 *   'D'  one byte, kMixPrompt*: where a prompt played, once it is over
 *   'F'  one byte, kMixFocus*: the navigation focus for the prompts, at each
 *        change (asked, held, being given back, none), so that a client can
 *        tell the car's own volume steps (the focus taken, given back) from
 *        the driver's, and a level set while it is held for the navigation
 *        volume (since SDK 0.8; earlier mixers send none)
 * Clients skip records of this shape they do not know.
 * A prompt plays on the head unit's navigation prompter, its A2I input
 * "/input_mono_0" with the audio focus iDrive's own navigation asks for
 * (`audioconn -b 0x1a 0x1`), given back 0.5 s after its last sound; while it
 * plays, every other client's sound is 12 dB lower. Without the prompter,
 * when it does not open or the focus is not granted within 2 s, the prompt
 * plays in the mix instead (and so do the next 30 s of prompts).
 * NBT_PROMPT_EP names another input, "0" none.
 *
 * "NBTMIXM\n" in place of a greeting (NBT Manager's host, for an application
 * granted `mic` while it is on screen): the mixer records the car's
 * microphone, echo cancelled ("/output_mono_AirPlayUL", NBT_MIC_EP), while
 * such a connection is open, answers "NBTMIXM <rate>\n" once it records
 * (kMixMicRate) or "NBTMIXM 0\n" when it cannot, then sends
 *   'M'  mono S16LE samples at that rate, as recorded (512 bytes each)
 * skipping what a client does not take in time. Prompt and microphone
 * connections keep the mixer running, as holds do. */

#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

enum {
  kMixPort = 42863,
  kMixRate = 44100,
  kMixRecordMax = 4096,
  kMixClientsMax = 16,
  kMixFragFrames = 256, /* a version 2 client's render, and the output's fragment: 5.8 ms */
  kMixLevels = 4,
  kMixStarvesToGrow = 3,
  kMixMicRate = 16000,
};

/* Where a prompt played ('D'). */
enum { kMixPromptDropped = 0, kMixPromptPrompter = 1, kMixPromptMix = 2 };
/* The navigation focus for prompts ('F'): none, asked for, held (the car's
 * volume control sets the navigation volume), being given back. */
enum { kMixFocusNone = 0, kMixFocusAsking = 1, kMixFocusHeld = 2, kMixFocusReturning = 3 };

/* What the mixer's output queues, least first. The mixer starts at the level
 * its state file holds (0 without one) and moves to the next when the output
 * has played kMixStallsToStep gaps within kMixStallWindowMs; it writes the
 * level to the file, so it is kept until the head unit starts again.
 * `frags`: the device's fragments of kMixFragFrames (the head unit's
 * libasound queues about 2 x frags - 1 of them: 17, 29, 64 and 110 ms);
 * `a2i_buffers`: A2I's buffers of as many frames (17, 23, 46 and 93 ms). */
struct MixLevel {
  int frags;
  int a2i_buffers;
};
enum { kMixStallsToStep = 3, kMixStallWindowMs = 30000 };
/* Level `level`'s numbers (the last level's beyond it). */
MixLevel mix_level(int level);
/* The state file: NBT_MIX_STATE, else /dev/shmem/nbt-mixer-level on the head
 * unit (gone when it restarts), else none (NULL). */
const char* mix_state_path();
/* The state file's one line, "<level> <gaps> <grown>": the output's level,
 * the gaps it has played and the times a client's queue was made longer,
 * both counted on from what the file held when the mixer started. The mixer
 * writes it when it starts and whenever one of them changes, so another
 * process can tell how the sound went (NBT Manager's self test). */
struct MixState {
  int level;
  unsigned gaps, grown;
};
/* What the state file holds; zeros without one or for what it lacks. */
MixState mix_state_load();
void mix_state_save(const MixState& state);
/* The level alone. */
int mix_state_read();
void mix_state_write(int level);

/* Connects to the mixer at `address` ("a.b.c.d:port") within a second: the
 * socket, and the mixer's rate in *rate, or -1. `*pull` asks for version 2;
 * it is false on return when the mixer only speaks version 1. */
int mix_connect(const char* address, int* rate, bool* pull);
/* Sends one record; false when the mixer is gone. */
bool mix_send(int fd, char type, const void* data, uint16_t size);
/* An application's voice prompts through the mixer ("NBTMIXP"). One
 * thread. */
class MixPrompts {
 public:
  MixPrompts();
  ~MixPrompts();
  /* Connects to the mixer the host names (NBT_AUDIO_MIXER) or `address`:
   * false without one, or when it does not take prompts (an older SDK's). */
  bool open();
  bool open(const char* address);
  bool is_open() const { return fd_ >= 0; }
  /* A prompt begins, in `rate` Hz with `channels` (1 or 2). */
  bool begin(int rate, int channels);
  /* Its S16LE frames, any number of bytes. False once the mixer is gone
   * (closed then). */
  bool write(const void* pcm, size_t bytes);
  /* Its audio is all sent. */
  bool end();
  /* Prompts over since open(), by where they played (the mixer's 'D'
   * records, read without waiting). */
  unsigned played(int where);
  /* The next change of the navigation focus (kMixFocus*, the mixer's 'F'
   * records, read without waiting), oldest first; -1 when none is waiting.
   * An older mixer reports none. */
  int take_focus();
  void close();

 private:
  MixPrompts(const MixPrompts&);
  MixPrompts& operator=(const MixPrompts&);
  bool send(char type, const void* data, size_t size);
  void read_done();

  enum { kFocusQueue = 16 };
  int fd_;
  uint8_t in_[8];
  size_t have_;
  unsigned played_[3];
  uint8_t focus_[kFocusQueue];
  unsigned focus_head_, focus_count_;
};

/* The mixer itself: serves on `address` until neither a client nor a hold
 * has come for `idle_ms`. 0 when it ended idle, 3 when another mixer has the address, 1 on
 * an error. NBT_MIX_CAPTURE=<file> writes the mix there instead of playing it,
 * paced as the output would be, and the CLOCK_MONOTONIC microsecond of its
 * first frame in <file>.t0 (tests). */
int mix_serve(const char* address, unsigned idle_ms);

}  // namespace app
}  // namespace nbt

#endif
