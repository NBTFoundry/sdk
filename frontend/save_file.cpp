// SPDX-License-Identifier: MPL-2.0
#include "nbt/frontend/save_file.hpp"

#include <errno.h>
#include <fcntl.h>
#include <new>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nbt {
namespace frontend {

namespace {

int open_existing(const char* path) {
  int flags = O_RDONLY;
#ifdef O_NOFOLLOW
  flags |= O_NOFOLLOW;
#endif
  return open(path, flags);
}

bool read_all(int fd, unsigned char* out, size_t size) {
  size_t used = 0;
  while (used < size) {
    const ssize_t n = read(fd, out + used, size - used);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    used += static_cast<size_t>(n);
  }
  return true;
}

}  // namespace

bool save_file_write(const char* path, const void* data, size_t size) {
  char next[1024];
  if (!path || (!data && size) ||
      snprintf(next, sizeof(next), "%s.next", path) >= static_cast<int>(sizeof(next))) {
    return false;
  }
  unlink(next);
  const int fd = open(next, O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd < 0) return false;
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  size_t used = 0;
  while (used < size) {
    const ssize_t n = write(fd, bytes + used, size - used);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    used += static_cast<size_t>(n);
  }
  const bool written = used == size && fsync(fd) == 0;
  if (close(fd) || !written || rename(next, path)) {
    unlink(next);
    return false;
  }
  return true;
}

void* save_file_read(const char* path, size_t max, size_t* size) {
  struct stat st;
  if (size) *size = 0;
  const int fd = path ? open_existing(path) : -1;
  if (fd < 0) return NULL;
  void* data = NULL;
  if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 &&
      static_cast<uint64_t>(st.st_size) <= max) {
    const size_t total = static_cast<size_t>(st.st_size);
    data = malloc(total);
    if (data && read_all(fd, static_cast<unsigned char*>(data), total)) {
      if (size) *size = total;
    } else {
      free(data);
      data = NULL;
    }
  }
  close(fd);
  return data;
}

bool save_file_read_into(const char* path, void* data, size_t size) {
  struct stat st;
  const int fd = path && data && size ? open_existing(path) : -1;
  if (fd < 0) return false;
  bool ok = false;
  if (!fstat(fd, &st) && S_ISREG(st.st_mode) && static_cast<uint64_t>(st.st_size) == size) {
    unsigned char* copy = static_cast<unsigned char*>(malloc(size));
    if (copy && read_all(fd, copy, size)) {
      memcpy(data, copy, size);
      ok = true;
    }
    free(copy);
  }
  close(fd);
  return ok;
}

struct SaveWriter::Impl {
  pthread_mutex_t mu;
  pthread_cond_t cond;
  pthread_t thread;
  bool started, stop, writing, failed;
  char path[1024];
  void* data; /* what waits; NULL: nothing */
  size_t size;

  static void* entry(void* arg) {
    static_cast<Impl*>(arg)->run();
    return NULL;
  }

  void run() {
    pthread_mutex_lock(&mu);
    for (;;) {
      while (!data && !stop) pthread_cond_wait(&cond, &mu);
      if (!data) break; /* stopping, and nothing left */
      char to[sizeof(path)];
      memcpy(to, path, sizeof(to));
      void* bytes = data;
      const size_t length = size;
      data = NULL;
      writing = true;
      pthread_mutex_unlock(&mu);
      const bool ok = save_file_write(to, bytes, length);
      free(bytes);
      pthread_mutex_lock(&mu);
      writing = false;
      failed = failed || !ok;
      pthread_cond_broadcast(&cond);
    }
    pthread_mutex_unlock(&mu);
  }
};

SaveWriter::SaveWriter() : impl_(new (std::nothrow) Impl) {
  if (!impl_) return;
  pthread_mutex_init(&impl_->mu, NULL);
  pthread_cond_init(&impl_->cond, NULL);
  impl_->started = impl_->stop = impl_->writing = impl_->failed = false;
  impl_->data = NULL;
  impl_->size = 0;
  impl_->path[0] = '\0';
}

SaveWriter::~SaveWriter() {
  if (!impl_) return;
  pthread_mutex_lock(&impl_->mu);
  impl_->stop = true;
  pthread_cond_broadcast(&impl_->cond);
  const bool join = impl_->started;
  pthread_mutex_unlock(&impl_->mu);
  if (join) pthread_join(impl_->thread, NULL);
  free(impl_->data);
  pthread_cond_destroy(&impl_->cond);
  pthread_mutex_destroy(&impl_->mu);
  delete impl_;
}

bool SaveWriter::submit(const char* path, const void* data, size_t size) {
  if (!impl_ || !path || !data || !size || strlen(path) >= sizeof(impl_->path)) return false;
  void* copy = malloc(size);
  if (!copy) return false;
  memcpy(copy, data, size);
  pthread_mutex_lock(&impl_->mu);
  if (!impl_->started) {
    impl_->started = pthread_create(&impl_->thread, NULL, &Impl::entry, impl_) == 0;
  }
  /* Another file still waits: its turn first. */
  while (impl_->started && impl_->data && strcmp(impl_->path, path) != 0) {
    pthread_cond_wait(&impl_->cond, &impl_->mu);
  }
  const bool taken = impl_->started;
  if (taken) {
    free(impl_->data);
    impl_->data = copy;
    impl_->size = size;
    snprintf(impl_->path, sizeof(impl_->path), "%s", path);
    pthread_cond_broadcast(&impl_->cond);
  }
  pthread_mutex_unlock(&impl_->mu);
  if (!taken) free(copy);
  return taken;
}

bool SaveWriter::busy() {
  if (!impl_) return false;
  pthread_mutex_lock(&impl_->mu);
  const bool busy = impl_->data != NULL || impl_->writing;
  pthread_mutex_unlock(&impl_->mu);
  return busy;
}

bool SaveWriter::finish(void (*idle)(void* context), void* context) {
  if (!impl_) return true;
  while (busy()) {
    if (idle) idle(context);
    usleep(20000);
  }
  pthread_mutex_lock(&impl_->mu);
  const bool ok = !impl_->failed;
  impl_->failed = false;
  pthread_mutex_unlock(&impl_->mu);
  return ok;
}

}  // namespace frontend
}  // namespace nbt
