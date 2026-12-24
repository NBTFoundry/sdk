// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_AUDIO_ROUTE_HPP
#define NBT_APP_AUDIO_ROUTE_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* Builds and releases the head unit's audio connection for an application's
 * sound (ConnectionMaster through `audioconn`; connection 0xb8 =
 * eSRC_BROWSER -> eSNK_SPEAKERS, the source dev-libasound's input_stereo_3
 * plays into). A worker thread runs at most one audioconn at a time, with
 * LD_PRELOAD removed so the child does not load the HMI's graphics stack.
 * NBT_AUDIO_CONN overrides the connection (0 disables routing) and
 * NBT_AUDIOCONN the audioconn binary. NBT_AUDIO_ROUTE_NOTE names a file the
 * connection is noted in while it is built, for the manager.
 *
 * NBT_AUDIO_TABLE names ConnectionMaster's table as NBT Manager publishes it.
 * An entertainment connection takes the place of the one playing (the
 * driver's music: Bluetooth, USB, radio), and iDrive never builds that one
 * again by itself: the route reads which one its own displaced and, when it
 * releases its own for good, builds that one again, as iDrive does when the
 * driver picks a source. Not when another source has taken its place since. */
class AudioRoute {
 public:
  AudioRoute();
  ~AudioRoute();

  bool configure();
  void start();
  void set_wanted(bool wanted);
  /* Releases a built connection and builds it again, or tries again one that
   * was given up: after the output stood still, as when the head unit comes
   * back from standby, where it dropped the connection. Nothing while the
   * connection is not wanted. */
  void refresh();
  void stop();

  bool configured() const;
  bool built() const;
  uint32_t conn_id() const { return conn_id_; }
  const char* binary_path() const { return path_; }

  /* Exposed for unit tests. */
  static uint32_t parse_conn_env(const char* val, uint32_t fallback);
  /* At most this many rows in ConnectionMaster's table. */
  static const size_t kTableRows = 20;
  /* "NBTTABLE1[ <connection, hex>]...\n" (what follows the line is ignored):
   * the rows' count, or -1. */
  static int parse_table(const char* text, size_t size, uint16_t* rows, size_t max);
  /* The table at `path` (a regular file): the rows' count, or -1. */
  static int read_table(const char* path, uint16_t* rows, size_t max);
  /* The navigation prompter's connection (eSRC_NAV_AUTO to the speakers):
   * heard with the music, never in its place. */
  static const uint16_t kGuidanceConn = 0x58;
  /* The rows of `before` missing from `after`, `conn` aside: what building
   * `conn` took the place of. A guidance prompt that ended meanwhile is none:
   * built again, it would hold the navigation focus, and the car's volume
   * control with it, with nothing speaking. Their count, in `out`. */
  static size_t displaced(const uint16_t* before, size_t before_count, const uint16_t* after,
                          size_t after_count, uint32_t conn, uint16_t* out, size_t max);
  /* The audioconn binary into `out` (NBT_AUDIOCONN, else the head unit's):
   * false when there is none. */
  static bool find_binary(char* out, size_t size);
  /* Runs `<path> -<op> 0x<arg>...` without LD_PRELOAD and waits for it, 5 s
   * at most: its exit status, or -1 (its output in `out_buf`). Two
   * arguments ask for an audio focus, `<source> <sink>`, as the HMI does;
   * none, as `-l`, lists the connections. */
  static int run(const char* path, char op, const uint32_t* args, int count, char* out_buf,
                 size_t out_size);
  /* The connection named in <data_dir>/audio-conn (one number, e.g. 0x9a), or
   * `fallback`: selects another of the head unit's audio sources, whose
   * minimum volume may differ from the browser source's. Regular files only. */
  static uint32_t conn_file(const char* data_dir, uint32_t fallback);

 private:
  AudioRoute(const AudioRoute&);
  AudioRoute& operator=(const AudioRoute&);

  static void* worker_entry(void* arg);
  void worker_loop();
  bool sleep_ms_interruptible_locked(unsigned ms);
  int run_audioconn(const char* path, char op, uint32_t conn_id, char* out_buf, size_t out_size);
  size_t took_place_of(const char* table, const uint16_t* before, int before_count, uint32_t conn,
                       uint16_t* out);
  void build_again(const char* path, uint32_t conn, const uint16_t* rows, size_t count);
  void release(const char* path, uint32_t conn, bool for_good);

  mutable pthread_mutex_t mu_;
  pthread_cond_t cond_;
  pthread_t thread_;
  char path_[128];
  char table_[128];
  uint16_t displaced_[kTableRows];
  size_t displaced_count_;
  uint32_t conn_id_;
  bool configured_;
  bool thread_running_;
  bool stop_requested_;
  bool wanted_;
  bool refresh_;
  bool built_;
  int fail_streak_;
};

}  // namespace app
}  // namespace nbt

#endif /* NBT_APP_AUDIO_ROUTE_HPP */
