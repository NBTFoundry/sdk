// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_DSI_HPP
#define NBT_APP_DSI_HPP

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

namespace nbt {
namespace app {

/* Capability `dsi` (bridge 1.19): clients of iDrive's DSI services
 * (Bluetooth, the speech scenario...) held by NBT Manager, which lets out only
 * the requests and notifications the signed `bridge-dsi` policy names (its
 * docs/dsi-bridge.md). Native builds only: modules and guests have no DSI. */
class Dsi {
 public:
  /* A client's events, called on Dsi's own thread, one after another. */
  struct Handlers {
    /* The service is there: requests and notifications go out now. Again
     * after each `detached`. */
    void (*attached)(int client, void* user);
    void (*detached)(int client, void* user);
    /* What the service sent the client; `body` valid during the call. */
    void (*message)(int client, uint32_t type, uint32_t id, uint32_t sequence, const uint8_t* body,
                    size_t size, void* user);
    /* A request or notification that went nowhere: `reason` NBT_DSI_*
     * (nbt/dsi_wire.h), `id` its id. Optional. */
    void (*refused)(int client, unsigned reason, uint32_t id, void* user);
    void* user;
  };

  Dsi();
  ~Dsi();
  /* From NBT_DSI_FD, or `fd` when not -1; starts the thread. False without
   * the grant. */
  bool init(int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* A client of `name` ("<role>.<interface>"), waiting up to `timeout_ms` for
   * the manager: its number (0-7), or -1 with errno EACCES (not in the
   * policy), ENODEV (no such service here), EBUSY (open already), EMFILE
   * (8 open), ETIMEDOUT, EINVAL or ENOTCONN. `handlers` are kept; `attached`
   * may come before open() returns. */
  int open(const char* name, const Handlers& handlers, int timeout_ms);
  /* Sent to the manager (false: the channel failed); refusals come back as
   * `refused`. Any thread. */
  bool request(int client, uint32_t id, const uint8_t* body, size_t size) const;
  bool notify(int client, uint32_t id) const;
  /* Nothing more reaches the client. */
  void close(int client);
  /* Closes every client and ends the thread. */
  void stop();

 private:
  Dsi(const Dsi&);
  Dsi& operator=(const Dsi&);
  struct Client;
  static void* main(void* self);
  void loop();
  void datagram(const uint8_t* data, size_t size);
  bool put(uint8_t kind, int client, uint32_t id, const uint8_t* body, size_t size) const;

  int fd_, wake_[2];
  pthread_t thread_;
  pthread_mutex_t mutex_;
  pthread_cond_t answered_;
  bool running_, started_;
  Client* clients_;
};

}  // namespace app
}  // namespace nbt

#endif
