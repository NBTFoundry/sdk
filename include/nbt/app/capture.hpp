// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_CAPTURE_HPP
#define NBT_APP_CAPTURE_HPP

#include <pthread.h>

namespace nbt {
namespace app {

/* Capability `capture` (bridge 1.22, with `panel`): copies of iDrive's
 * favourites bar, and the panel's bar surface shown or hidden, by NBT
 * Manager for the application that holds the panel (its
 * docs/capture-bridge.md). */
class Capture {
 public:
  Capture();
  ~Capture();
  /* From NBT_CAPTURE_FD, or `fd` when not -1. False without the grant. */
  bool init(int fd = -1);
  bool available() const { return fd_ >= 0; }
  /* A copy of iDrive's favourites bar: a read-only descriptor of a
   * panel-sized BMP as LayerManager writes it, the bar's band (the top 64 of
   * every 540 rows, nbt_capture_band_rows) as iDrive drew it and every other
   * row zero; the caller's to read and close. -1 with errno EAGAIN (no panel,
   * or no copy now), ENOTCONN or ETIMEDOUT. */
  int copy(int timeout_ms);
  /* The panel's bar surface (NBT_PANEL's third) shown or hidden: false with
   * errno EAGAIN (no panel, or no window on the bar yet), EIO (LayerManager
   * refused), ENOTCONN or ETIMEDOUT. Any thread, one question at a time. */
  bool bar(bool visible, int timeout_ms);
  void stop();

 private:
  Capture(const Capture&);
  Capture& operator=(const Capture&);
  bool ask(unsigned kind, unsigned argument, int timeout_ms, unsigned* answer, int* passed);

  int fd_;
  pthread_mutex_t mutex_;
};

}  // namespace app
}  // namespace nbt

#endif
