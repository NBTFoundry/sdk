// SPDX-License-Identifier: MPL-2.0
#include "nbt/app/completion.hpp"

#include <errno.h>
#include <time.h>

namespace nbt { namespace app {

Completion::Completion() : valid_(false), completed_(false) {
  if (pthread_mutex_init(&mutex_, NULL) != 0) return;
  pthread_condattr_t attr;
  int error = pthread_condattr_init(&attr);
  if (!error) {
    error = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!error) error = pthread_cond_init(&cond_, &attr);
    pthread_condattr_destroy(&attr);
  }
  if (error) pthread_mutex_destroy(&mutex_);
  else valid_ = true;
}

Completion::~Completion() {
  if (!valid_) return;
  pthread_cond_destroy(&cond_);
  pthread_mutex_destroy(&mutex_);
}

void Completion::complete() {
  if (!valid_) return;
  pthread_mutex_lock(&mutex_);
  completed_ = true;
  pthread_cond_broadcast(&cond_);
  pthread_mutex_unlock(&mutex_);
}

Completion::Result Completion::wait(unsigned timeout_ms) {
  if (!valid_) return kError;
  pthread_mutex_lock(&mutex_);
  Result result = kCompleted;
  if (!completed_) {
    struct timespec until;
    if (!timeout_ms) result = kTimeout;
    else if (clock_gettime(CLOCK_MONOTONIC, &until) != 0) result = kError;
    else {
      until.tv_sec += timeout_ms / 1000;
      until.tv_nsec += static_cast<long>(timeout_ms % 1000) * 1000000L;
      if (until.tv_nsec >= 1000000000L) {
        ++until.tv_sec;
        until.tv_nsec -= 1000000000L;
      }
      while (!completed_) {
        const int error = pthread_cond_timedwait(&cond_, &mutex_, &until);
        if (completed_) break;
        if (error) {
          result = error == ETIMEDOUT ? kTimeout : kError;
          break;
        }
      }
    }
  }
  pthread_mutex_unlock(&mutex_);
  return result;
}

} }
