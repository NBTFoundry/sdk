/* SPDX-License-Identifier: MPL-2.0 */
/* The runner's file calls with the heartbeat kept up (host_files.h). */
#include "host_files.h"

namespace {

using nbt::app::Lifecycle;

const Lifecycle* g_lifecycle;
nbt_host_v1 g_sys;

#define BEAT const Lifecycle::Beat beat(*g_lifecycle)

int32_t file_open(const char* path, int32_t flags, int32_t mode) { BEAT; return g_sys.file_open(path, flags, mode); }
int32_t file_read(int32_t slot, void* buf, uint32_t len) { BEAT; return g_sys.file_read(slot, buf, len); }
int32_t file_write(int32_t slot, const void* buf, uint32_t len) { BEAT; return g_sys.file_write(slot, buf, len); }
int64_t file_seek(int32_t slot, int64_t offset, int32_t whence) { BEAT; return g_sys.file_seek(slot, offset, whence); }
int32_t file_close(int32_t slot) { BEAT; return g_sys.file_close(slot); }
int32_t file_stat(const char* path, nbt_stat* out) { BEAT; return g_sys.file_stat(path, out); }
int32_t file_fstat(int32_t slot, nbt_stat* out) { BEAT; return g_sys.file_fstat(slot, out); }
int32_t file_unlink(const char* path) { BEAT; return g_sys.file_unlink(path); }
int32_t file_mkdir(const char* path, int32_t mode) { BEAT; return g_sys.file_mkdir(path, mode); }
int32_t file_rename(const char* from, const char* to) { BEAT; return g_sys.file_rename(from, to); }
int32_t file_sync(int32_t slot) { BEAT; return g_sys.file_sync(slot); }
int32_t dir_open(const char* path) { BEAT; return g_sys.dir_open(path); }
int32_t dir_read(int32_t slot, char* name, uint32_t len, uint32_t* mode) { BEAT; return g_sys.dir_read(slot, name, len, mode); }
int32_t dir_close(int32_t slot) { BEAT; return g_sys.dir_close(slot); }

}  // namespace

void runner_files_beat(nbt_host_v1* host, const Lifecycle& lifecycle) {
  g_lifecycle = &lifecycle;
  g_sys = *host;
  host->file_open = file_open;
  host->file_read = file_read;
  host->file_write = file_write;
  host->file_seek = file_seek;
  host->file_close = file_close;
  host->file_stat = file_stat;
  host->file_fstat = file_fstat;
  host->file_unlink = file_unlink;
  host->file_mkdir = file_mkdir;
  host->file_rename = file_rename;
  host->file_sync = file_sync;
  host->dir_open = dir_open;
  host->dir_read = dir_read;
  host->dir_close = dir_close;
}
