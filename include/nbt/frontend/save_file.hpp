// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_FRONTEND_SAVE_FILE_HPP
#define NBT_FRONTEND_SAVE_FILE_HPP

#include <stddef.h>

namespace nbt {
namespace frontend {

/* Writes `path` whole or not at all: "<path>.next", synced, then renamed over
 * it (a power cut leaves the previous file). Private (0600). */
bool save_file_write(const char* path, const void* data, size_t size);
/* `path`'s contents in a malloc'd buffer (free() it); NULL when it is absent,
 * not a regular file, empty or larger than `max`. Links are not followed. */
void* save_file_read(const char* path, size_t max, size_t* size);
/* Reads exactly `size` bytes of `path` into `data`; false otherwise (data is
 * then unchanged). */
bool save_file_read_into(const char* path, void* data, size_t size);

/* save_file_write on a thread of its own: the head unit's disk can take
 * seconds to commit a file, and a main loop that waits for it misses its
 * heartbeats (NBT Manager stops the application after 3 s) and stands still
 * (car, PCSX 0.1.1: the game froze as it saved to its memory card). */
class SaveWriter {
 public:
  SaveWriter();
  ~SaveWriter(); /* after what was submitted is written */

  /* Takes a copy of `data` to write to `path`; one that still waits for the
   * same path is replaced. false (nothing taken): no memory or no thread,
   * and the caller writes it itself. */
  bool submit(const char* path, const void* data, size_t size);
  /* Whether something submitted is not written yet. */
  bool busy();
  /* Waits until nothing is left, calling `idle(context)` every 20 ms (the
   * caller's heartbeat). Whether every write since the last finish() made it. */
  bool finish(void (*idle)(void* context), void* context);

 private:
  SaveWriter(const SaveWriter&);
  SaveWriter& operator=(const SaveWriter&);
  struct Impl;
  Impl* impl_;
};

}  // namespace frontend
}  // namespace nbt

#endif /* NBT_FRONTEND_SAVE_FILE_HPP */
