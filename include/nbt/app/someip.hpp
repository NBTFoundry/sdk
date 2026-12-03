// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_SOMEIP_HPP
#define NBT_APP_SOMEIP_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* Capability `someip` (bridge 1.18): SOME/IP connections to the car's control
 * units, opened by NBT Manager, which lets out only the requests the signed
 * `bridge-someip` policy names (its docs/someip-bridge.md). Each link is a
 * stream socket that behaves like the TCP connection to the unit: write whole
 * SOME/IP messages, read what the unit sends, end of file when the link ends
 * (the unit closed it, or the manager refused a message). Native builds only:
 * modules and guests have no SOME/IP yet. */
class Someip {
 public:
  Someip();
  ~Someip();
  /* From NBT_SOMEIP_FD, or `fd` when not -1; starts the thread that carries
   * the links. False without the grant. */
  bool init(int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* A link to `unit` ("kombi"), waiting up to `timeout_ms` (the manager gives
   * up after 3 s): a stream socket to close when done, or -1 with errno
   * EACCES (the unit is not in the policy), the connection's own error
   * (ECONNREFUSED, ETIMEDOUT...), EMFILE (7 links open already) or ENOTCONN
   * (no channel). */
  int connect(const char* unit, int timeout_ms);
  /* Async-signal-safe, for a fatal-signal handler: sends `count` whole
   * messages to `unit` on a fresh link of their own, waiting for nothing; the
   * manager delivers them even once this process has ended. False when one
   * was not sent. */
  bool send_now(const char* unit, const uint8_t* const* messages, const size_t* sizes,
                size_t count) const;
  /* Ends every link and the thread. */
  void stop();

 private:
  Someip(const Someip&);
  Someip& operator=(const Someip&);
  struct Link;
  static void* main(void* self);
  void loop();
  void datagram(const uint8_t* data, size_t size);
  void from_app(unsigned link);
  void drop(unsigned link, bool tell);
  bool put(uint8_t kind, unsigned link, const uint8_t* payload, size_t size) const;

  int fd_, wake_[2];
  pthread_t thread_;
  pthread_mutex_t mutex_;
  pthread_cond_t answered_;
  bool running_, started_;
  Link* links_;
};

}  // namespace app
}  // namespace nbt

#endif
