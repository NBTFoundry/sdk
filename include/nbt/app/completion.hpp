// SPDX-License-Identifier: MPL-2.0
#ifndef NBT_APP_COMPLETION_HPP
#define NBT_APP_COMPLETION_HPP

#include <pthread.h>

namespace nbt { namespace app {

/* One-shot, persistent completion signal with monotonic bounded waits.
 * complete() may precede wait(); all waiters observe completion. No reset.
 * Keep alive until every thread accessing it has stopped, even after timeout.
 * A completed worker must still be joined before releasing its other resources.
 */
class Completion {
 public:
  enum Result { kCompleted, kTimeout, kError };

  Completion();
  ~Completion();
  bool valid() const { return valid_; }
  void complete();
  Result wait(unsigned timeout_ms);  // 0 checks without blocking

 private:
  Completion(const Completion&);
  Completion& operator=(const Completion&);
  pthread_mutex_t mutex_;
  pthread_cond_t cond_;
  bool valid_;
  bool completed_;
};

} }
#endif
